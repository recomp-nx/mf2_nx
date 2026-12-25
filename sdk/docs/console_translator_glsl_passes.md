# The old deko3d GLSL optimisations in the console translator

Done 2026-10-23 (mf2 v133).

Since 2026-10-21 the console translates the game shaders itself (XenosRecomp's GLSL mode, `nx_shaders/xenos_glsl.cpp`).
The old pipeline's GLSL passes (`tools/deko3d_glsl_opt.py`) and its bound textures (`tools/deko3d_glsl.py`) worked on
SPIRV-Cross output and no longer ran. The renderer and plume_deko3d still supplied every constant (903-913, the
texture size buffer, bound-texture handles), but no shader declared them any more.

## What was ported

| Old pass | Where now | What it does |
|---|---|---|
| scale1 | `shader_common_glsl.h` | Texture scale is always 1x on deko3d. The seven-way select, division and rounding before each offset sample are gone. |
| fragscale | header | `g_ResolutionScale` is 1.0. |
| alpha (903) | header | The alpha function comes from the pipeline. Draws without an alpha test have no compare and no `discard`, so the GPU keeps early depth. |
| alphamask | header | With 903 at 0 (function read at run time), the seven-way chain becomes a bit test. |
| tess (904) | header | The patch kind is 0 for non-tessellated draws, so the patch-grid code folds away. |
| sext | header | Signed vertex fields use one BFE. |
| bonerow | translator (`g_C`) + header (257 registers) | Relative constant reads past the range read the zero register 256 instead of selecting zero. |
| vsout (905) | `xenos_glsl.cpp` StageInterfacePasses | The VS writes only the outputs the pipeline's PS reads. Main runs into plain variables, which are copied to the outputs at the end. |
| vszero | same | Adds a `// mf2-vszero=0x...` line for outputs only ever written as zero. |
| pszero (906) | same | The PS declares only the inputs it reads (the translator declared all 24). An input its VS writes as zero is zero. |
| earlyz (909) | same | A discarding PS without depth output tests depth first where the draw writes neither depth nor stencil. |
| bound textures (deko3d_glsl.py) | `xenos_glsl.cpp` BoundTexturePass + header overloads | 2D and cube fetches use bound samplers (`texb=` in the mf2-dk line). uam writes TEXS with no handle arithmetic. |
| txq (908) | same | A 2D binding's size comes from the texture size buffer (UBO 3, `txq=`) in pixel shaders. |

Also fixed: plume read the `mf2-vszero` mask at a fixed offset that the 2026-10-22 rename had broken, so every mask
read as 0.

## Not ported

- **SPIRV-Cross-specific passes.** sel, ifmerge, dowhile, deadcomp, selsame, guardsel, pred, predmul, bool01 and bonesel
  rewrite forms that SPIRV-Cross writes; the console GLSL does not have them.
- **earlyhoist (907).** Needs Renut's early alpha test, which the console translator does not emit. The early alpha test
  itself (`tools/renut_early_alpha.py`) is a lost feature of its own and is not ported here.
- **Off-by-default A/B experiments.** gpr32 (910), lightbranch (911), nullps (912), skinonce (913) and aw4.
- **txq verify mode (908 = 2).** It now behaves like 1 (the buffer is used); nothing is painted magenta.

## Measured (host uam, the game's 18,912 shaders translated on the PC with the console translator)

Sample of 1,342 shaders (all 151 VS), variant 903 = 8 (no alpha test) and 904 = 1:

| | Before | After |
|---|---|---|
| Vertex shaders | 133,666 instructions | 111,459 (-16.6%) |
| Pixel shaders | 675,860 instructions | 583,908 (-13.6%), 1 GPR fewer on average |
| KIL instructions in pixel shaders (a KIL costs early depth) | 1,249: every one of the 1,191 has one | 58: only those with a real kill |
| Texture queries (TXQ) | 677 | 0 |
| TEX / TEXS | 11,492 TEX | 11,492 TEXS |

- Depth-only vertex shaders (905 = 0, the shadow maps) shrink by 69%.
- Against the old pipeline's optimised output, on the shaders both have: vertex shaders are at parity and pixel
  shaders about 3% larger.
- All 18,912 shaders compile with uam, both as the default variant and with 903/904/905/906/909 set.

Harness: `/home/claude/xlt` (build.sh, `xlt <containers> <out>`, measure.py, cmp.py).

## Notes

- `kTranslatorVersion` is 4. The console therefore rebuilds the shader store and the DKSH cache at the first start (the
  pre-pass).
- More variants: the alpha function and the VS output mask are part of a variant's text, as in the old pipeline.
