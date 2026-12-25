// mf2_nx (2026-12-14, mf2_early_mask): early_mask.h.
//
// The pass works on the translated pixel shader's mf2PsMain, which for these shaders is straight-line code: one
// statement a line, each writing one register (r0-r127 by component, the scalar ps, the outputs). It tracks which
// statement each component read comes from, and:
//  - copies the statements the mask needs (its backward slice) to the function's start, on renamed registers
//    (mf2m_), the mask's value kept as mf2maskN. The original mask statement then takes that value, so the rest of the
//    shader uses the very mask the skipped work was decided by; a fetch of the slice is made once (the original line
//    takes the copy's value).
//  - gate (the edge AA): the masked statements are `D = [saturate(]A * M [+ B][)]` with M the mask: where M is 0
//    they give B (or 0) whatever A is, provided A is finite. The fetches only A depends on (and nothing else the outputs use) are
//    made only where the mask is not 0 (one branch, at the first of them), else their registers are 0. The statements between those fetches and A may
//    only add, subtract, multiply, saturate, min, max, abs and dot (finite values stay finite).
//  - discard (no shader now; the light's until v16): where a mask is 0 the colour written is 0, so where the blend
//    adds a zero colour as no change and the alpha is not written (BlendSkipMode bit 4) the pixel is discarded before
//    any fetch. Not with the motion vectors on (constant 914 bit 2: their output is written by the same pixel). The
//    light's pipelines write the stencil (z-pass op ZERO), so it never applied there.
//  - zero colour (the light, 2026-12-14): proved here, not by hand: every component of oC0.xyz is 0 wherever a mask
//    is 0 (ZParser: a product with a lane that is 0 there is 0, a sum of such lanes is, saturate / abs / min / max /
//    dot of them are; anything else is taken as not 0). Where one of those masks is 0 the shader runs only what the
//    other outputs (oC0.w, the alpha test) need and writes oC0.xyz = 0: the same colour, the same alpha, the same
//    stencil and depth (no discard), without the colour's fetches and arithmetic. The one difference: where the
//    original multiplies such a 0 by an infinity or a NaN (a NaN colour) this writes 0.
// Constant 914 bit 3 (mf2_early_mask off, render/pipeline.cpp) turns the gates back into the plain shader; the
// discard needs bit 4 of constant 900, which mf2_early_mask off never sets. Anything the pass does not recognise
// leaves the shader as it was.
#include "renut_engine/gpu/nx_shaders/early_mask.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <vector>

namespace renut::nxs {

namespace {

enum class Mode { kGate, kDiscard, kZeroColour };

struct Config {
  uint64_t hash;
  std::vector<std::string> masks;  // the mask statements, as their lines read (trimmed)
  Mode mode;
};

// (v16) AC77D00D's gate taken out: r24 measured no gain (1.37 -> 1.43 ms).
const Config kConfigs[] = {
    {kEarlyMaskAaShader, {"r1.w = float(g_C(70).x > r0.w);"}, Mode::kGate},
    {kEarlyMaskLightShader, {"ps = float(r6.z >= 0.0);", "r7.z = float(g_C(26).w >= r10.w);"}, Mode::kZeroColour},
};

constexpr unsigned kBad = 16;

unsigned SwizzleMask(const std::string &sw) {
  if (sw.empty())
    return 15;
  unsigned m = 0;
  for (char c : sw)
    m |= c == 'x' ? 1u : c == 'y' ? 2u : c == 'z' ? 4u : c == 'w' ? 8u : kBad;
  return m;
}

struct Read {
  std::string reg;
  unsigned mask = 0;
  std::array<int, 4> defs{{-1, -1, -1, -1}};
};

struct Stmt {
  size_t line = 0;  // index in the shader's lines
  std::string indent, text;
  bool decl = false, fetch = false, call = false;
  std::string decl_type, decl_init;
  std::string dest, dest_sw;  // the register written and its swizzle (decl: the name)
  unsigned dest_mask = 0;
  std::string rhs;
  std::vector<Read> reads;
};

bool Tracked(const std::string &name) {
  if (name == "ps" || name == "cubeMapData")  // cubeMapData: cube() writes it, tfetchCube reads it
    return true;
  if (name.size() < 2 || name[0] != 'r')
    return false;
  for (size_t i = 1; i < name.size(); ++i)
    if (!std::isdigit(static_cast<unsigned char>(name[i])))
      return false;
  return true;
}

std::string Rename(const std::string &text) {
  static const std::regex reg(R"(\b(r\d+|ps)\b)");
  return std::regex_replace(text, reg, "mf2m_$1");
}

std::string ZeroOf(size_t n) { return n == 1 ? "0.0" : "vec" + std::to_string(n) + "(0.0)"; }

// mf2_nx (2026-12-14, zero colour): which lanes of a value are 0 wherever one mask is 0. width 0: none is (a value of
// any width: constants, opaque functions); width 1: a scalar, its lane given to every lane.
struct ZVal {
  size_t width = 0;
  std::array<bool, 4> z{{false, false, false, false}};
};

bool Lane(const ZVal &v, size_t l) { return v.width != 0 && v.z[v.width == 1 ? 0 : l]; }

// a * b (a lane 0 where either is) or a + b / a - b / min / max (0 where both are). false: the widths do not fit.
bool Combine(const ZVal &a, const ZVal &b, bool product, ZVal &out) {
  if ((a.width == 0 && b.width == 0) || (!product && (a.width == 0 || b.width == 0))) {
    out = ZVal{};
    return true;
  }
  if (a.width > 1 && b.width > 1 && a.width != b.width)
    return false;
  ZVal r;
  r.width = a.width == 0 ? b.width : b.width == 0 ? a.width : std::max(a.width, b.width);
  for (size_t l = 0; l < r.width; ++l)
    r.z[l] = product ? Lane(a, l) || Lane(b, l) : Lane(a, l) && Lane(b, l);
  out = r;
  return true;
}

size_t LaneOf(char c) { return c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : 3; }

// The right-hand sides of mf2PsMain's statements: + - * ( ), saturate / abs / dot / min / max, registers (r<n>, ps)
// with their swizzles; any other function (with its arguments) or name is a value with no 0 lane.
class ZParser {
 public:
  ZParser(const std::string &s, const std::function<bool(const std::string &, size_t)> &zof) : s_(s), zof_(zof) {}
  bool Run(ZVal &v) {
    if (!Sum(v))
      return false;
    Space();
    return p_ == s_.size();
  }

 private:
  const std::string &s_;
  const std::function<bool(const std::string &, size_t)> &zof_;
  size_t p_ = 0;

  void Space() {
    while (p_ < s_.size() && s_[p_] == ' ')
      ++p_;
  }
  bool Eat(char c) {
    Space();
    if (p_ < s_.size() && s_[p_] == c) {
      ++p_;
      return true;
    }
    return false;
  }
  bool Sum(ZVal &v) {
    if (!Term(v))
      return false;
    for (;;) {
      Space();
      if (p_ >= s_.size() || (s_[p_] != '+' && s_[p_] != '-'))
        return true;
      ++p_;
      ZVal r;
      if (!Term(r) || !Combine(v, r, false, v))
        return false;
    }
  }
  bool Term(ZVal &v) {
    if (!Unary(v))
      return false;
    for (;;) {
      Space();
      if (p_ >= s_.size() || s_[p_] != '*')
        return true;
      ++p_;
      ZVal r;
      if (!Unary(r) || !Combine(v, r, true, v))
        return false;
    }
  }
  bool Unary(ZVal &v) { return Eat('-') ? Unary(v) : Primary(v); }
  std::string Swz() {
    std::string sw;
    if (p_ < s_.size() && s_[p_] == '.') {
      ++p_;
      while (p_ < s_.size() && std::strchr("xyzw", s_[p_]) && s_[p_] != '\0')
        sw += s_[p_++];
    }
    return sw;
  }
  bool Swizzle(ZVal &v) {
    const std::string sw = Swz();
    if (sw.size() > 4)
      return false;
    if (sw.empty() || v.width == 0)
      return true;
    ZVal o;
    o.width = sw.size();
    for (size_t l = 0; l < sw.size(); ++l) {
      const size_t c = LaneOf(sw[l]);
      if (v.width > 1 && c >= v.width)
        return false;
      o.z[l] = Lane(v, c);
    }
    v = o;
    return true;
  }
  bool SkipArgs() {  // at '(': past its ')'
    int depth = 0;
    for (; p_ < s_.size(); ++p_)
      if (s_[p_] == '(')
        ++depth;
      else if (s_[p_] == ')' && --depth == 0) {
        ++p_;
        return true;
      }
    return false;
  }
  bool Primary(ZVal &v) {
    Space();
    if (p_ >= s_.size())
      return false;
    const char c = s_[p_];
    if (c == '(') {
      ++p_;
      return Sum(v) && Eat(')') && Swizzle(v);
    }
    if (std::isdigit(static_cast<unsigned char>(c)) || c == '.') {
      while (p_ < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[p_])) || s_[p_] == '.'))
        ++p_;
      v = ZVal{};
      return true;
    }
    if (!std::isalpha(static_cast<unsigned char>(c)) && c != '_')
      return false;
    const size_t b = p_;
    while (p_ < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[p_])) || s_[p_] == '_'))
      ++p_;
    const std::string id = s_.substr(b, p_ - b);
    if (p_ < s_.size() && s_[p_] == '(') {
      if (id == "saturate" || id == "abs") {
        ++p_;
        return Sum(v) && Eat(')') && Swizzle(v);
      }
      if (id == "dot" || id == "min" || id == "max") {
        ++p_;
        ZVal a, d;
        if (!Sum(a) || !Eat(',') || !Sum(d) || !Eat(')'))
          return false;
        if (id != "dot") {
          if (!Combine(a, d, false, v))
            return false;
        } else {
          ZVal prod;
          if (!Combine(a, d, true, prod))
            return false;
          v = ZVal{};
          if (prod.width > 1) {  // 0 where every product is
            v.width = 1;
            v.z[0] = true;
            for (size_t l = 0; l < prod.width; ++l)
              v.z[0] = v.z[0] && prod.z[l];
          }
        }
        return Swizzle(v);
      }
      if (!SkipArgs())
        return false;
      v = ZVal{};
      return Swizzle(v);
    }
    bool reg = id == "ps" || (id.size() > 1 && id[0] == 'r');
    for (size_t i = 1; reg && id != "ps" && i < id.size(); ++i)
      reg = std::isdigit(static_cast<unsigned char>(id[i])) != 0;
    if (!reg) {
      v = ZVal{};
      return Swizzle(v);
    }
    std::string sw = Swz();
    if (id == "ps") {
      if (!sw.empty())
        return false;
      sw = "x";
    } else if (sw.empty()) {
      sw = "xyzw";
    }
    if (sw.size() > 4)
      return false;
    v.width = sw.size();
    for (size_t l = 0; l < sw.size(); ++l)
      v.z[l] = zof_(id, LaneOf(sw[l]));
    return true;
  }
};
std::string TypeOf(size_t n) { return n == 1 ? "float" : "vec" + std::to_string(n); }

}  // namespace

std::string EarlyMaskPass(const std::string &glsl, bool pixel, uint64_t hash) {
  if (!pixel)
    return glsl;
  const Config *cfg = nullptr;
  for (const Config &c : kConfigs)
    if (c.hash == hash)
      cfg = &c;
  // (v16-v17) Every other pixel shader: the zero colour with the masks found below (each float(compare) of one
  // component), where the pass proves them and the branch skips enough (at least one fetch or 24 statements).
  // Off since v18: the same build with mf2_early_mask on and off (r27 / r28b, Carcyclopedia) found the 6 other light
  // variants it took no faster (2F840A2B 0.167 -> 0.213 ms, B24F5CC5 0.339 -> 0.403, the other four within
  // +-0.01): their masks are rarely 0 there, and the branch costs. The light 46F3CD99 stays (by its config).
  constexpr bool kAutomaticZeroColour = false;
  static const Config kAuto{0, {}, Mode::kZeroColour};
  const bool automatic = cfg == nullptr && kAutomaticZeroColour;
  if (automatic)
    cfg = &kAuto;
  if (!cfg)
    return glsl;

  std::vector<std::string> lines;
  for (size_t at = 0; at < glsl.size();) {
    const size_t nl = glsl.find('\n', at);
    lines.push_back(glsl.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
    if (nl == std::string::npos)
      break;
    at = nl + 1;
  }
  size_t begin = lines.size(), end = lines.size();
  for (size_t i = 0; i + 1 < lines.size(); ++i)
    if (lines[i] == "void mf2PsMain()" && lines[i + 1] == "{") {
      begin = i + 2;
      break;
    }
  for (size_t i = begin; i < lines.size(); ++i)
    if (lines[i] == "}") {
      end = i;
      break;
    }
  if (begin >= lines.size() || end >= lines.size())
    return glsl;

  static const std::regex decl_re(R"(^(float4|float|int|bool|uint|CubeMapData) (\w+) = (.+);$)");
  static const std::regex stmt_re(R"(^(r\d+|ps|oC\d|oDepth)(?:\.([xyzw]+))? = (.+);$)");
  static const std::regex call_re(R"(^(alphaTest|mf2BlendSkip)\((.*)\);$)");
  static const std::regex read_re(R"(\b(r\d+|ps|oC\d|oDepth|cubeMapData)\b(?:\.([xyzw]+))?)");
  static const std::regex other_re(R"(\b(a0|aL|p0|lod)\b)");

  std::vector<Stmt> st;
  std::map<std::string, std::array<int, 4>> last;
  std::map<std::string, int> decl_of;
  bool returned = false;
  for (size_t i = begin; i < end; ++i) {
    const std::string &l = lines[i];
    size_t p = 0;
    while (p < l.size() && (l[p] == '\t' || l[p] == ' '))
      ++p;
    std::string text = l.substr(p);
    if (text.empty() || text.rfind("//", 0) == 0)
      continue;
    // A trailing comment (shader_recompiler.cpp's "// mf2pf" on the fetches, for GatherPass) is not part of the
    // statement: parsed (and copied) without it.
    if (const size_t cut = text.find("; //"); cut != std::string::npos)
      text.resize(cut + 1);
    if (returned)
      return glsl;  // code after the return
    if (text == "return;") {
      returned = true;
      continue;
    }
    Stmt s;
    s.line = i;
    s.indent = l.substr(0, p);
    s.text = text;
    std::smatch m;
    if (std::regex_match(text, m, decl_re)) {
      s.decl = true;
      s.decl_type = m[1];
      s.dest = m[2];
      s.decl_init = m[3];
      s.rhs = m[3];
      s.dest_mask = s.dest == "ps" || s.dest == "cubeMapData" ? 1u : 15u;
    } else if (std::regex_match(text, m, stmt_re)) {
      s.dest = m[1];
      s.dest_sw = m[2];
      s.rhs = m[3];
      s.dest_mask = s.dest == "ps" ? 1u : SwizzleMask(s.dest_sw);
      if (s.dest_mask & kBad)
        return glsl;
    } else if (std::regex_match(text, m, call_re)) {
      s.call = true;
      s.rhs = m[2];
    } else {
      return glsl;  // control flow or anything else
    }
    if (!s.decl && std::regex_search(s.rhs, other_re))
      return glsl;
    s.fetch = s.rhs.find("tfetch") != std::string::npos;
    if (s.fetch && s.rhs.find("tfetch2D(") != 0 && s.rhs.find("tfetchCube(") != 0)
      return glsl;  // only a whole-statement 2D or cube fetch
    if (!s.decl) {
      for (auto it = std::sregex_iterator(s.rhs.begin(), s.rhs.end(), read_re); it != std::sregex_iterator(); ++it) {
        Read r;
        r.reg = (*it)[1];
        r.mask = r.reg == "ps" || r.reg == "cubeMapData" ? 1u : SwizzleMask((*it)[2]);
        if (r.mask & kBad)
          return glsl;
        if (Tracked(r.reg)) {
          auto found = last.find(r.reg);
          if (found == last.end())
            return glsl;
          for (int c = 0; c < 4; ++c)
            if (r.mask & (1u << c)) {
              if (found->second[c] < 0)
                return glsl;
              r.defs[c] = found->second[c];
            }
        }
        s.reads.push_back(r);
      }
    }
    const int index = static_cast<int>(st.size());
    if (s.decl && Tracked(s.dest)) {
      const bool scalar = s.dest == "ps" || s.dest == "cubeMapData";
      last[s.dest] = {index, scalar ? -1 : index, scalar ? -1 : index, scalar ? -1 : index};
      decl_of[s.dest] = index;
    } else if (!s.decl && !s.call && Tracked(s.dest)) {
      auto found = last.find(s.dest);
      if (found == last.end())
        return glsl;
      for (int c = 0; c < 4; ++c)
        if (s.dest_mask & (1u << c))
          found->second[c] = index;
      if (s.rhs.find("cube(") != std::string::npos) {  // cube(v, cubeMapData) also writes cubeMapData
        auto cube = last.find("cubeMapData");
        if (cube == last.end())
          return glsl;
        cube->second[0] = index;
      }
    }
    st.push_back(std::move(s));
  }
  if (!returned)
    return glsl;

  // The mask statements: once each, one component of a 0 / 1 value.
  std::vector<int> masks;
  if (automatic) {
    static const std::regex compare_re(R"(^float\(.*(?:>=|>|<=|<).*\)$)");
    for (int i = 0; i < static_cast<int>(st.size()); ++i) {
      const unsigned dm = st[i].dest_mask;
      if (!st[i].decl && !st[i].call && (dm == 1 || dm == 2 || dm == 4 || dm == 8) && Tracked(st[i].dest) &&
          st[i].dest != "cubeMapData" && std::regex_match(st[i].rhs, compare_re))
        masks.push_back(i);
    }
    if (masks.empty())
      return glsl;
  }
  for (const std::string &anchor : cfg->masks) {
    int at = -1;
    for (int i = 0; i < static_cast<int>(st.size()); ++i)
      if (st[i].text == anchor) {
        if (at >= 0)
          return glsl;
        at = i;
      }
    if (at < 0 || st[at].rhs.rfind("float(", 0) != 0)
      return glsl;
    const unsigned dm = st[at].dest_mask;
    if (dm != 1 && dm != 2 && dm != 4 && dm != 8)
      return glsl;
    masks.push_back(at);
  }

  // Backward slices (the reads to leave out: statement and read index).
  auto slice = [&](const std::vector<int> &roots, const std::set<std::pair<int, size_t>> &skip) {
    std::set<int> in;
    std::vector<int> work(roots.begin(), roots.end());
    while (!work.empty()) {
      const int s = work.back();
      work.pop_back();
      if (!in.insert(s).second)
        continue;
      for (size_t k = 0; k < st[s].reads.size(); ++k) {
        if (skip.count({s, k}))
          continue;
        for (int d : st[s].reads[k].defs)
          if (d >= 0)
            work.push_back(d);
      }
    }
    return in;
  };
  std::set<int> in_mask = slice(masks, {});

  std::set<int> gated;
  // gate (2026-12-16): the masked uses' A reads (statement, read 0) and what the gated fetches' values reach
  std::set<std::pair<int, size_t>> gate_skip;
  std::set<int> gate_reached;
  // zero colour: the tail (the first call on), the branch's first statement, the masks it is taken for, what it keeps
  int tail = -1, region = -1;
  std::vector<size_t> zero_masks;
  std::set<int> keep;
  if (cfg->mode == Mode::kGate) {
    // Every use of the mask: D = [saturate(]A * M + B[)], M the mask's component throughout.
    const int mk = masks[0];
    const std::string mreg = st[mk].dest;
    const char mcomp = st[mk].dest_sw.empty() ? 'x' : st[mk].dest_sw[0];
    // Also D = [saturate(]A * M[)]: 0 where M is 0 (a zero whose sign may differ, the same value).
    static const std::regex use_re(
        R"(^(saturate\()?(r\d+)\.([xyzw]+) \* (r\d+)\.([xyzw]+)(?: \+ (r\d+)\.([xyzw]+))?(\))?$)");
    std::set<std::pair<int, size_t>> skip;
    for (int i = mk + 1; i < static_cast<int>(st.size()); ++i) {
      bool uses = false;
      for (const Read &r : st[i].reads)
        for (int d : r.defs)
          uses |= d == mk;
      if (!uses)
        continue;
      std::smatch m;
      if (!std::regex_match(st[i].rhs, m, use_re))
        return glsl;
      if (m[1].matched != m[8].matched || m[4] != mreg ||
          (m[2] == mreg && std::string(m[3]).find(mcomp) != std::string::npos) ||
          std::string(m[5]).find_first_not_of(mcomp) != std::string::npos)
        return glsl;
      // A is the statement's first read.
      if (st[i].reads.empty() || st[i].reads[0].reg != m[2])
        return glsl;
      skip.insert({i, size_t(0)});
    }
    if (skip.empty())
      return glsl;
    std::vector<int> roots;
    for (int i = 0; i < static_cast<int>(st.size()); ++i)
      if (st[i].call || st[i].dest.rfind("oC", 0) == 0 || st[i].dest == "oDepth")
        roots.push_back(i);
    const std::set<int> full = slice(roots, {}), base = slice(roots, skip);
    static const std::regex plain_re(
        R"(^(?:\s|r\d+(?:\.[xyzw]+)?|ps|c\d+\.[xyzw]+|g_C\(\d+\)\.[xyzw]+|-?\d+(?:\.\d+)?|saturate|min|max|abs|dot|[-+*(),])*$)");
    for (int i : full)
      if (!base.count(i) && st[i].fetch)
        gated.insert(i);
    if (gated.empty())
      return glsl;
    // What a gated fetch's value reaches (only A, by the slices) must stay finite from zeros: plain arithmetic.
    // What only computes a gated fetch's coordinates may be anything: unused when the fetch is not made.
    std::set<int> reached(gated.begin(), gated.end());
    for (int i : full) {
      if (base.count(i) || reached.count(i))
        continue;
      bool from_gated = false;
      for (const Read &r : st[i].reads)
        for (int d : r.defs)
          from_gated |= d >= 0 && reached.count(d);
      if (!from_gated)
        continue;
      if (!std::regex_match(st[i].rhs, plain_re))
        return glsl;
      reached.insert(i);
    }
    for (int i : in_mask)
      if (gated.count(i))
        return glsl;
    gate_skip = skip;
    gate_reached = reached;
  } else if (cfg->mode == Mode::kDiscard) {
    for (int i : in_mask)
      if (st[i].fetch)
        return glsl;
  } else {
    // The tail: alphaTest / mf2BlendSkip and `oC0 = mf2Trim(oC0, ...)`, from the first call on. The statements between
    // the declarations and the tail become the branch.
    for (int i = 0; i < static_cast<int>(st.size()) && tail < 0; ++i)
      if (st[i].call)
        tail = i;
    if (tail < 0)
      return glsl;
    for (int i = tail; i < static_cast<int>(st.size()); ++i)
      if (!st[i].call && !(st[i].dest == "oC0" && st[i].dest_sw.empty() && st[i].rhs.rfind("mf2Trim(", 0) == 0))
        return glsl;
    for (int i = 0; i < tail && region < 0; ++i)
      if (!st[i].decl)
        region = i;
    if (region < 0)
      return glsl;
    for (int i = region; i < tail; ++i) {
      if (st[i].decl)
        return glsl;  // a declaration would end up inside the branch
      for (const Read &r : st[i].reads)
        if (r.reg.rfind("oC", 0) == 0 || r.reg == "oDepth")
          return glsl;  // an output read back: the slices do not follow it
    }
    const std::array<int, 4> none{{-1, -1, -1, -1}};
    std::map<std::string, std::array<int, 4>> out_last;  // each output's last writer per component, before the tail
    for (int i = region; i < tail; ++i)
      if (st[i].dest.rfind("oC", 0) == 0 || st[i].dest == "oDepth") {
        auto &w = out_last.emplace(st[i].dest, none).first->second;
        for (int c = 0; c < 4; ++c)
          if (st[i].dest_mask & (1u << c))
            w[c] = i;
      }
    const auto colour = out_last.find("oC0");
    if (colour == out_last.end())
      return glsl;
    for (size_t k = 0; k < masks.size(); ++k) {
      // z[i][c]: statement i's component c is 0 wherever mask k is 0 (a forward pass: every read's writer is before).
      std::vector<std::array<bool, 4>> z(st.size(), std::array<bool, 4>{{false, false, false, false}});
      for (int i = 0; i < tail; ++i) {
        const Stmt &s = st[i];
        if (s.decl || s.call)
          continue;
        if (i == masks[k]) {
          z[i] = {{true, true, true, true}};  // the mask (one component)
          continue;
        }
        std::map<std::string, std::array<int, 4>> rdefs;  // the writer of each read component (one per statement)
        for (const Read &r : s.reads) {
          auto &d = rdefs.emplace(r.reg, none).first->second;
          for (int c = 0; c < 4; ++c)
            if (r.defs[c] >= 0)
              d[c] = r.defs[c];
        }
        const std::function<bool(const std::string &, size_t)> zof = [&](const std::string &reg, size_t c) {
          const auto f = rdefs.find(reg);
          return f != rdefs.end() && f->second[c] >= 0 && z[f->second[c]][c];
        };
        ZVal v;
        ZParser parser(s.rhs, zof);
        if (!parser.Run(v))
          continue;  // not understood: no component is 0
        const std::string lanes = s.dest == "ps" ? std::string("x") : s.dest_sw.empty() ? std::string("xyzw") : s.dest_sw;
        if (v.width != 1 && v.width != lanes.size())
          continue;
        for (size_t l = 0; l < lanes.size(); ++l)
          z[i][LaneOf(lanes[l])] = Lane(v, l);
      }
      bool zero = true;
      for (int c = 0; c < 3; ++c)
        zero = zero && colour->second[c] >= 0 && z[colour->second[c]][c];
      if (zero)
        zero_masks.push_back(k);
    }
    if (zero_masks.empty())
      return glsl;
    // Only the masks proved stay (their slice copied to the start; mf2mask0.. in this order).
    std::vector<int> proved;
    for (size_t k : zero_masks)
      proved.push_back(masks[k]);
    masks = proved;
    zero_masks.clear();
    for (size_t k = 0; k < masks.size(); ++k)
      zero_masks.push_back(k);
    in_mask = slice(masks, {});
    // What the branch keeps: everything the other outputs (oC0.w, any other target, oDepth) need.
    std::vector<int> roots;
    for (const auto &[name, w] : out_last)
      for (int c = 0; c < 4; ++c)
        if (w[c] >= 0 && !(name == "oC0" && c < 3))
          roots.push_back(w[c]);
    keep = slice(roots, {});
    if (automatic) {
      int skipped = 0, skipped_fetches = 0;
      for (int i = region; i < tail; ++i)
        if (!keep.count(i)) {
          ++skipped;
          skipped_fetches += st[i].fetch ? 1 : 0;
        }
      if (skipped_fetches == 0 && skipped < 24)
        return glsl;
    }
  }

  // The copy of the mask's slice, at the first statement.
  std::set<std::string> names;
  for (int i : in_mask) {
    if (st[i].dest == "cubeMapData" || st[i].rhs.find("cubeMapData") != std::string::npos)
      return glsl;  // not renamed: the mask may not need it
    if (Tracked(st[i].dest))
      names.insert(st[i].dest);
    for (const Read &r : st[i].reads)
      if (Tracked(r.reg))
        names.insert(r.reg);
  }
  std::string block = "\t// mf2_early_mask (early_mask.cpp): the mask first\n";
  for (const std::string &n : names) {
    auto d = decl_of.find(n);
    if (d == decl_of.end())
      return glsl;
    const Stmt &ds = st[d->second];
    block += "\t" + ds.decl_type + " mf2m_" + n + " = " + Rename(ds.decl_init) + ";\n";
  }
  std::map<size_t, std::string> replace;  // line index -> new line
  int fetches = 0;
  for (int i : in_mask) {
    const Stmt &s = st[i];
    if (s.decl)
      continue;
    block += "\t" + Rename(s.text) + "\n";
    const std::string target = s.dest + (s.dest_sw.empty() ? "" : "." + s.dest_sw);
    for (size_t k = 0; k < masks.size(); ++k)
      if (masks[k] == i) {
        block += "\tfloat mf2mask" + std::to_string(k) + " = mf2m_" + target + ";\n";
        replace[s.line] = s.indent + target + " = mf2mask" + std::to_string(k) + ";";
      }
    if (s.fetch) {
      const size_t n = s.dest == "ps" ? 1 : (s.dest_sw.empty() ? 4 : s.dest_sw.size());
      const std::string v = "mf2f" + std::to_string(fetches++);
      block += "\t" + TypeOf(n) + " " + v + " = mf2m_" + target + ";\n";
      replace[s.line] = s.indent + target + " = " + v + ";";
    }
  }
  if (cfg->mode == Mode::kDiscard) {
    std::string any;
    for (size_t k = 0; k < masks.size(); ++k)
      any += (k ? " || mf2mask" : "mf2mask") + std::to_string(k) + " == 0.0";
    block += "\tif ((g_mf2BlendSkip & 4u) != 0u && (g_renutWordFx & 4u) == 0u && (" + any + "))\n\t\tdiscard;\n";
  } else if (cfg->mode == Mode::kZeroColour) {
    // if (a mask is 0) { what the other outputs need; oC0.xyz = 0 } else { all of it }, the lines as they were (the
    // mask statements and the slice's fetches as replaced above).
    const std::string ind = st[region].indent;
    auto line_of = [&](int i) {
      const auto r = replace.find(st[i].line);
      return r != replace.end() ? r->second : lines[st[i].line];
    };
    std::string cond;
    for (size_t k : zero_masks)
      cond += (cond.empty() ? "mf2mask" : " || mf2mask") + std::to_string(k) + " == 0.0";
    std::string text = ind + "if ((g_renutWordFx & 8u) == 0u && (" + cond + "))\n" + ind + "{\n";
    for (int i = region; i < tail; ++i)
      if (keep.count(i))
        text += "\t" + line_of(i) + "\n";
    text += ind + "\toC0.xyz = vec3(0.0);\n" + ind + "}\n" + ind + "else\n" + ind + "{\n";
    for (int i = region; i < tail; ++i)
      text += "\t" + line_of(i) + "\n";
    text += ind + "}";
    for (size_t l = st[region].line; l < st[tail].line; ++l)
      replace[l] = std::string(1, '\0');  // dropped
    replace[st[region].line] = text;
  } else {
    // One branch for all of them, at the first: each later one moves up to it when its coordinates are written
    // before that point and no statement in between reads or writes its destination.
    const int at = *gated.begin();
    for (int g : gated) {
      if (g == at)
        continue;
      for (const Read &r : st[g].reads)
        for (int d : r.defs)
          if (d >= at)
            return glsl;
      for (int k = at; k < g; ++k) {
        if (st[k].dest == st[g].dest && (st[k].dest_mask & st[g].dest_mask))
          return glsl;
        for (const Read &r : st[k].reads)
          if (r.reg == st[g].dest && (r.mask & st[g].dest_mask))
            return glsl;
      }
    }
    const std::string ind = st[at].indent;
    // mf2_nx (2026-12-16): the masked term's arithmetic into the branch too. The reached statements that are not
    // fetches compute only A (the slices: nothing else reads them); each moves into the branch on a fresh variable
    // (mf2aN), which is 0 outside it, where A is multiplied by a mask of 0 (B either way: A is finite there, as the
    // gate already requires). A value one of them reads that is written after the branch point by a statement that
    // does not move (the edge AA's centre colour) is that statement hoisted before the branch on a fresh variable
    // (mf2hN; its line then takes that value), when its own reads are all written before that point. The masked uses
    // read A from the fresh variables. Anything else: only the fetches move, as before (edge AA F9D459B5: its 3x3 sum
    // no longer runs where the mask is 0, run ga4: 2.15 -> 1.87 ms).
    std::string pre, inside;
    std::map<size_t, std::string> extra;  // line -> new text, applied when the whole extension holds
    {
      std::set<int> moved;
      for (int i : gate_reached)
        if (!gated.count(i))
          moved.insert(i);
      bool ok = !moved.empty();
      // Every reader of a moved value is moved, or a masked use reading it as its A (read 0).
      for (int i = 0; ok && i < static_cast<int>(st.size()); ++i)
        for (size_t k = 0; ok && k < st[i].reads.size(); ++k)
          for (int d : st[i].reads[k].defs)
            if (d >= 0 && moved.count(d) && !moved.count(i) && !gate_skip.count({i, k}))
              ok = false;
      auto width = [&](int i) { return st[i].dest == "ps" ? size_t(1) : (st[i].dest_sw.empty() ? size_t(4) : st[i].dest_sw.size()); };
      std::map<int, std::string> var;  // moved / hoisted statement -> its variable
      int fresh = 0, hoists = 0;
      for (int i : moved)
        var[i] = "mf2a" + std::to_string(fresh++);
      // A read component written after the branch point by a statement that neither moves nor is gated: hoisted.
      for (int i : moved)
        for (const Read &r : st[i].reads)
          for (int d : r.defs) {
            if (!ok || d < at || moved.count(d) || gated.count(d) || var.count(d))
              continue;
            const Stmt &h = st[d];
            if (h.decl || h.call || replace.count(h.line) || !Tracked(h.dest) || h.dest == "cubeMapData")
              ok = false;
            for (const Read &hr : h.reads)
              for (int hd : hr.defs)
                if (hd >= at)
                  ok = false;
            if (ok)
              var[d] = "mf2h" + std::to_string(hoists++);
          }
      // The text of a statement's rhs with the reads given (by index) taken from the variables.
      auto rewrite = [&](int i, const std::function<bool(size_t)> &which) {
        const std::string &rhs = st[i].rhs;
        std::string out;
        size_t from = 0, k = 0;
        for (auto it = std::sregex_iterator(rhs.begin(), rhs.end(), read_re); it != std::sregex_iterator(); ++it, ++k) {
          const Read &r = st[i].reads[k];
          bool any = false;
          for (int d : r.defs)
            any |= d >= 0 && var.count(d);
          if (!which(k) || !any)
            continue;
          const std::string reg = (*it)[1];
          std::string sw = (*it)[2];
          if (reg == "ps")
            sw = "x";
          else if (sw.empty())
            sw = "xyzw";
          std::vector<std::string> parts;
          std::string single;
          bool same = true;
          for (size_t l = 0; l < sw.size(); ++l) {
            const int d = r.defs[LaneOf(sw[l])];
            std::string part;
            if (d >= 0 && var.count(d)) {
              const Stmt &w = st[d];
              if (width(d) == 1) {
                part = var[d];
              } else {
                const size_t pos = w.dest_sw.empty() ? LaneOf(sw[l]) : w.dest_sw.find(sw[l]);
                part = var[d] + "." + std::string(1, "xyzw"[pos]);
              }
              if (single.empty())
                single = var[d];
              same = same && single == var[d] && width(d) != 1;
            } else {
              if (d >= at)
                return std::string();  // a value the branch point does not have (not hoisted): give up
              part = reg == "ps" ? std::string("ps") : reg + "." + std::string(1, sw[l]);
              same = false;
            }
            parts.push_back(part);
          }
          std::string expr;
          if (same && sw.size() > 1) {
            expr = single + ".";
            for (const std::string &p : parts)
              expr += p.substr(p.size() - 1);
          } else if (parts.size() == 1) {
            expr = parts[0];
          } else {
            expr = TypeOf(parts.size()) + "(";
            for (size_t l = 0; l < parts.size(); ++l)
              expr += (l ? ", " : "") + parts[l];
            expr += ")";
          }
          out += rhs.substr(from, it->position(0) - from) + expr;
          from = it->position(0) + it->length(0);
        }
        return out + rhs.substr(from);
      };
      auto all = [](size_t) { return true; };
      for (auto &[d, v] : var) {
        if (!ok || moved.count(d))
          continue;
        const Stmt &h = st[d];
        const std::string target = h.dest + (h.dest_sw.empty() ? "" : "." + h.dest_sw);
        pre += ind + TypeOf(width(d)) + " " + v + " = " + h.rhs + ";\n";
        extra[h.line] = h.indent + target + " = " + v + ";";
      }
      for (int i : moved) {
        if (!ok)
          break;
        pre += ind + TypeOf(width(i)) + " " + var[i] + " = " + ZeroOf(width(i)) + ";\n";
        const std::string rhs = rewrite(i, all);
        if (rhs.empty() || replace.count(st[i].line))
          ok = false;
        inside += ind + "\t" + var[i] + " = " + rhs + ";\n";
        extra[st[i].line] = std::string(1, '\0');  // dropped
      }
      // The masked uses: A (read 0) from the variables.
      for (const auto &[i, k] : gate_skip) {
        if (!ok)
          break;
        const int si = i;
        const std::string rhs = rewrite(si, [&, k = k](size_t j) { return j == k; });
        if (rhs.empty() || replace.count(st[si].line))
          ok = false;
        const std::string target = st[si].dest + (st[si].dest_sw.empty() ? "" : "." + st[si].dest_sw);
        extra[st[si].line] = st[si].indent + target + " = " + rhs + ";";
      }
      if (!ok) {
        pre.clear();
        inside.clear();
        extra.clear();
      }
      for (auto &[line, text] : extra)
        replace[line] = text;
    }
    std::string taken = ind + "if (mf2mask0 != 0.0 || (g_renutWordFx & 8u) != 0u)\n" + ind + "{\n";
    std::string zero = ind + "else\n" + ind + "{\n";
    for (int g : gated) {
      const Stmt &s = st[g];
      const size_t n = s.dest == "ps" ? 1 : (s.dest_sw.empty() ? 4 : s.dest_sw.size());
      const std::string target = s.dest + (s.dest_sw.empty() ? "" : "." + s.dest_sw);
      taken += ind + "\t" + s.text + "\n";
      zero += ind + "\t" + target + " = " + ZeroOf(n) + ";\n";
      replace[s.line] = std::string(1, '\0');  // dropped
    }
    replace[st[at].line] = pre + taken + inside + ind + "}\n" + zero + ind + "}";
  }
  size_t first = end;
  for (const Stmt &s : st)
    if (!s.decl) {
      first = s.line;
      break;
    }

  std::string out;
  out.reserve(glsl.size() + block.size() + 1024);
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i == first)
      out += block;
    auto r = replace.find(i);
    if (r != replace.end() && r->second == std::string(1, '\0'))
      continue;  // a fetch moved into the branch
    out += r != replace.end() ? r->second : lines[i];
    if (i + 1 < lines.size() || (!glsl.empty() && glsl.back() == '\n'))
      out += '\n';
  }
  return out;
}

}  // namespace renut::nxs
