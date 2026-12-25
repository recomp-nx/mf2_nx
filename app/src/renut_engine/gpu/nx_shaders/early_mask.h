// mf2_nx (2026-12-14, mf2_early_mask): two of Mafia II's costliest pixel shaders compute a 0 / 1 mask from values that
// need none of their colour work, and their result does not depend on that work where the mask is 0. The pass
// (early_mask.cpp) computes the mask first, so that work is skipped there. The same picture: see early_mask.cpp.
#pragma once

#include <cstdint>
#include <string>

namespace renut::nxs {

// Edge AA and colour grade (one full-screen draw): its 8 neighbour colour fetches only where the edge mask is set.
constexpr uint64_t kEarlyMaskAaShader = 0xF9D459B5477D98AFull;
// A light added over the objects it reaches (one draw an object a light): pixels out of the light's range or behind
// a spot light add 0 to the colour (proved by the pass: the zero colour mode); there only the alpha's fetch and
// arithmetic run, the colour written is 0 (v16; the pixel is still drawn: its stencil write stays).
constexpr uint64_t kEarlyMaskLightShader = 0x46F3CD999FBD5071ull;
// (v16: AC77D00D's cube-fetch gate taken out, no gain measured in r24.)

// The translation of the shader with this container hash, changed as above for those two (else as given).
std::string EarlyMaskPass(const std::string &glsl, bool pixel, uint64_t hash);

}  // namespace renut::nxs
