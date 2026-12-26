#!/usr/bin/env python3
"""mf2_nx (2026-12-15): the deko3d GLSL of SMAA 1x's passes (render/smaa.cpp), made from app/thirdparty/smaa/SMAA.hlsl.

    python tools/smaa_glsl.py

Writes app/src/renut_engine/gpu/shaders/deko3d/smaa_{edge,edge_quad,edge_quad_verify,weights,weights_high,blend}_ps.glsl: each one SMAA.hlsl's
GLSL path (SMAA_GLSL_4, its comments left out) and the pass's main. The passes are renut_nx_ultimate_base's
(app/src/renut_engine/gpu/shaders/host/smaa_*.hlsl): the edge pass writes the edges, a copy of the pixel and a depth
mask for the next two passes' early depth test (and, with dynamic resolution, leaves the undrawn part of the target
out: no edges there, its neighbours clamped to the drawn part); the weights pass is SMAA's, medium or high preset; the
blend pass is SMAA's. That base makes its GLSL with DXC and SPIRV-Cross; here SMAA's own GLSL path is used (no DXC on the PC).
Textures come from the utility push block (UtilityPush, binding 5) as bindless handles (texture slot | sampler << 20).
The vertex shader is fullscreen_vs (the same triangle and 0..1 coordinates as that base's smaa_vs).
"""
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SMAA = os.path.join(ROOT, 'app', 'thirdparty', 'smaa', 'SMAA.hlsl')
OUT = os.path.join(ROOT, 'app', 'src', 'renut_engine', 'gpu', 'shaders', 'deko3d')


def smaa_body():
    text = open(SMAA, encoding='latin-1').read()  # a few Latin-1 characters in its comments
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    text = re.sub(r'//[^\n]*', '', text)
    lines = [l.rstrip() for l in text.split('\n')]
    return '\n'.join(l for l in lines if l.strip()) + '\n'


HEAD = '''#version 460
// mf2-dk ubo=0x20 ssbo=0x0 tex=1
// mf2_nx (2026-12-15, mf2_smaa; made by tools/smaa_glsl.py, do not edit): {what}
// SMAA 1x: Jorge Jimenez, Jose I. Echevarria, Belen Masia, Fernando Navarro, Diego Gutierrez, SMAA.hlsl (MIT licence,
// app/thirdparty/smaa), its GLSL path below. The pass as renut_nx_ultimate_base's shaders/host/{hlsl}.
#extension GL_ARB_bindless_texture : require
#define dkh(t, s) uvec2(uint(t) | (uint(s) << 20u), 0u)

layout(std140, binding = 5) uniform type_ConstantBuffer_UtilityPush
{{
    vec2 scale;
    vec2 translate;
    uint textureIndex;
    uint samplerIndex;
    float param0;
    float param1;
}} g_Push;

#define SMAA_GLSL_4 1
#define SMAA_RT_METRICS vec4(g_Push.scale, g_Push.translate)
{defines}
'''

EDGE_MAIN = '''
layout(location = 0) in vec2 in_var_TEXCOORD0;
layout(location = 0) out vec4 out_var_SV_Target0;
layout(location = 1) out vec4 out_var_SV_Target1;

void main()
{
    // textureIndex: the game's target, samplerIndex: the point clamp sampler (SMAA's point samples: texel centres,
    // the image's left and top edges clamped by the sampler); param0: the luma threshold; param1 (its bits): the size
    // drawn this frame (width | height << 16; dynamic resolution draws only the target's top-left part).
    sampler2D colorTex = sampler2D(dkh(g_Push.textureIndex, g_Push.samplerIndex));
    vec2 texcoord = in_var_TEXCOORD0;
    vec4 offset[3];
    SMAAEdgeDetectionVS(texcoord, offset);
    vec4 color = textureLod(colorTex, texcoord, 0.0);
    uint drawn_bits = floatBitsToUint(g_Push.param1);
    vec2 drawn = vec2(float(drawn_bits & 0xFFFFu), float(drawn_bits >> 16u));
    if (gl_FragCoord.x >= drawn.x || gl_FragCoord.y >= drawn.y)
    {
        // Outside the drawn part: no edges, nothing for the next passes to do.
        out_var_SV_Target0 = vec4(0.0);
        out_var_SV_Target1 = color;
        gl_FragDepth = 0.0;
        return;
    }
    // The right and bottom neighbours clamped to the drawn part (as SMAA's clamp sampler at the image's edges).
    offset[1] = min(offset[1], ((drawn - 0.5) * g_Push.scale).xyxy);

    vec2 threshold = vec2(g_Push.param0, g_Push.param0);
    const vec3 weights = vec3(0.2126, 0.7152, 0.0722);
    float L = dot(color.rgb, weights);
    float Lleft = dot(textureLod(colorTex, offset[0].xy, 0.0).rgb, weights);
    float Ltop = dot(textureLod(colorTex, offset[0].zw, 0.0).rgb, weights);
    vec4 delta;
    delta.xy = abs(L - vec2(Lleft, Ltop));
    vec2 edges = step(threshold, delta.xy);
    float Lright = dot(textureLod(colorTex, offset[1].xy, 0.0).rgb, weights);
    float Lbottom = dot(textureLod(colorTex, offset[1].zw, 0.0).rgb, weights);
    delta.zw = abs(L - vec2(Lright, Lbottom));
    // The right or bottom neighbour's left or top edge needs this luma step: the blend pass can change this pixel.
    bool neighbour = dot(step(threshold, delta.zw), vec2(1.0, 1.0)) != 0.0;

    if (dot(edges, vec2(1.0, 1.0)) != 0.0)
    {
        vec2 maxDelta = max(delta.xy, delta.zw);
        float Lleftleft = dot(textureLod(colorTex, offset[2].xy, 0.0).rgb, weights);
        float Ltoptop = dot(textureLod(colorTex, offset[2].zw, 0.0).rgb, weights);
        delta.zw = abs(vec2(Lleft, Ltop) - vec2(Lleftleft, Ltoptop));
        maxDelta = max(maxDelta.xy, delta.zw);
        float finalDelta = max(maxDelta.x, maxDelta.y);
        edges.xy *= step(finalDelta, SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta.xy);
    }
    bool edge = dot(edges, vec2(1.0, 1.0)) != 0.0;
    // SMAALumaEdgeDetectionPS's edges without its discard (0 there, as the cleared target it leaves), the pixel copied
    // (the blend pass reads the copy while it writes the target), the mask: 1 edge, 0.5 changed by the blend only.
    out_var_SV_Target0 = vec4(edges, 0.0, 0.0);
    out_var_SV_Target1 = color;
    gl_FragDepth = edge ? 1.0 : (neighbour ? 0.5 : 0.0);
}
'''

WEIGHTS_MAIN = '''
// Only the edge pixels pass the depth mask (the edge pass's): tested before the shader.
layout(early_fragment_tests) in;
layout(location = 0) in vec2 in_var_TEXCOORD0;
layout(location = 0) out vec4 out_var_SV_Target0;

void main()
{
    // textureIndex: the edges; param0 / param1 (their bits): the area and search textures; samplerIndex: the linear
    // clamp sampler.
    sampler2D edgesTex = sampler2D(dkh(g_Push.textureIndex, g_Push.samplerIndex));
    sampler2D areaTex = sampler2D(dkh(floatBitsToUint(g_Push.param0), g_Push.samplerIndex));
    sampler2D searchTex = sampler2D(dkh(floatBitsToUint(g_Push.param1), g_Push.samplerIndex));
    vec2 texcoord = in_var_TEXCOORD0;
    vec2 pixcoord;
    vec4 offset[3];
    SMAABlendingWeightCalculationVS(texcoord, pixcoord, offset);
    out_var_SV_Target0 = SMAABlendingWeightCalculationPS(texcoord, pixcoord, offset, edgesTex, areaTex, searchTex,
                                                         vec4(0.0, 0.0, 0.0, 0.0));
}
'''

BLEND_MAIN = '''
// Only the pixels it can change pass the depth mask (the edge pass's): tested before the shader.
layout(early_fragment_tests) in;
layout(location = 0) in vec2 in_var_TEXCOORD0;
layout(location = 0) out vec4 out_var_SV_Target0;

void main()
{
    // textureIndex: the copy of the target, param0 (its bits): the weights; samplerIndex: the linear clamp sampler.
    // Written into the game's target, red, green and blue (the pipeline's mask: the target keeps its alpha).
    sampler2D colorTex = sampler2D(dkh(g_Push.textureIndex, g_Push.samplerIndex));
    sampler2D blendTex = sampler2D(dkh(floatBitsToUint(g_Push.param0), g_Push.samplerIndex));
    vec2 texcoord = in_var_TEXCOORD0;
    vec4 offset;
    SMAANeighborhoodBlendingVS(texcoord, offset);
    out_var_SV_Target0 = SMAANeighborhoodBlendingPS(texcoord, offset, colorTex, blendTex);
}
'''

EDGE_QUAD_MAIN = '''
layout(location = 0) in vec2 in_var_TEXCOORD0;
layout(location = 0) out vec4 out_var_SV_Target0;
layout(location = 1) out vec4 out_var_SV_Target1;

void main()
{
    // smaa_edge_ps with four texels a pixel instead of five (renut_nx_ultimate_base's smaa_edge_quad_ps.hlsl): in a
    // 2x2 quad each pixel's horizontal neighbour in its own quad gives its luma step through the fine derivative
    // (odd column minus even column: the same single-precision subtraction SMAA does, so |dFdxFine(L)| is that step
    // bit for bit; that base checked it on the console), and only the horizontal neighbour outside the quad is fetched
    // (left for an even column, right for an odd one). Not the vertical step (uam's dFdy reads 0 without that base's
    // uam patch 17): top and bottom are fetched. The same edges, copy and mask (mf2_diag_smaa_quad_verify checks it).
    sampler2D colorTex = sampler2D(dkh(g_Push.textureIndex, g_Push.samplerIndex));
    vec2 texcoord = in_var_TEXCOORD0;
    vec4 offset[3];
    SMAAEdgeDetectionVS(texcoord, offset);
    vec4 color = textureLod(colorTex, texcoord, 0.0);
    const vec3 weights = vec3(0.2126, 0.7152, 0.0722);
    float L = dot(color.rgb, weights);
    // The in-quad step, in every lane of the quad: before any branch.
    float stepX = dFdxFine(L);
    uint drawn_bits = floatBitsToUint(g_Push.param1);
    vec2 drawn = vec2(float(drawn_bits & 0xFFFFu), float(drawn_bits >> 16u));
    if (gl_FragCoord.x >= drawn.x || gl_FragCoord.y >= drawn.y)
    {
        // Outside the drawn part: no edges, nothing for the next passes to do.
        out_var_SV_Target0 = vec4(0.0);
        out_var_SV_Target1 = color;
        gl_FragDepth = 0.0;
        return;
    }
    // The right and bottom neighbours clamped to the drawn part (as SMAA's clamp sampler at the image's edges).
    offset[1] = min(offset[1], ((drawn - 0.5) * g_Push.scale).xyxy);

    vec2 threshold = vec2(g_Push.param0, g_Push.param0);
    bool oddX = (uint(gl_FragCoord.x) & 1u) != 0u;
    // The horizontal neighbour outside the quad: left for an even column, right for an odd one; top and bottom.
    float Lx = dot(textureLod(colorTex, oddX ? offset[1].xy : offset[0].xy, 0.0).rgb, weights);
    float Ltop = dot(textureLod(colorTex, offset[0].zw, 0.0).rgb, weights);
    float Lbottom = dot(textureLod(colorTex, offset[1].zw, 0.0).rgb, weights);
    float outX = abs(L - Lx);
    // An even column whose quad neighbour is past the drawn part (an odd drawn width): its right neighbour is itself
    // (clamped), the step 0.
    float inX = (oddX || gl_FragCoord.x + 1.0 < drawn.x) ? abs(stepX) : 0.0;
    vec4 delta;  // left, top, right, bottom: SMAA's delta.xy and its delta.zw
    delta.x = oddX ? inX : outX;
    delta.z = oddX ? outX : inX;
    delta.y = abs(L - Ltop);
    delta.w = abs(L - Lbottom);
    vec2 edges = step(threshold, delta.xy);
    bool neighbour = dot(step(threshold, delta.zw), vec2(1.0, 1.0)) != 0.0;

    if (dot(edges, vec2(1.0, 1.0)) != 0.0)
    {
        vec2 maxDelta = max(delta.xy, delta.zw);
        // The left luma itself: fetched already for an even column, else (in the quad) here.
        float Lleft = oddX ? dot(textureLod(colorTex, offset[0].xy, 0.0).rgb, weights) : Lx;
        float Lleftleft = dot(textureLod(colorTex, offset[2].xy, 0.0).rgb, weights);
        float Ltoptop = dot(textureLod(colorTex, offset[2].zw, 0.0).rgb, weights);
        delta.zw = abs(vec2(Lleft, Ltop) - vec2(Lleftleft, Ltoptop));
        maxDelta = max(maxDelta.xy, delta.zw);
        float finalDelta = max(maxDelta.x, maxDelta.y);
        edges.xy *= step(finalDelta, SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta.xy);
    }
    bool edge = dot(edges, vec2(1.0, 1.0)) != 0.0;
    out_var_SV_Target0 = vec4(edges, 0.0, 0.0);
    out_var_SV_Target1 = color;
    gl_FragDepth = edge ? 1.0 : (neighbour ? 0.5 : 0.0);
}
'''

# The diagnostic (mf2_diag_smaa_quad_verify): smaa_edge_ps's five texels, and a pixel whose in-quad step from the
# fine derivative differs from the fetched one drawn magenta (renut_nx_ultimate_base's smaa_edge_quad_verify_ps.hlsl,
# the horizontal step only: the one smaa_edge_quad_ps takes from the derivative).
EDGE_VERIFY_MAIN = EDGE_MAIN.replace(
    '''    vec4 color = textureLod(colorTex, texcoord, 0.0);
    uint drawn_bits''', '''    vec4 color = textureLod(colorTex, texcoord, 0.0);
    float stepX = dFdxFine(dot(color.rgb, vec3(0.2126, 0.7152, 0.0722)));  // before any branch
    uint drawn_bits''').replace(
    '''    bool edge = dot(edges, vec2(1.0, 1.0)) != 0.0;''', '''    bool edge = dot(edges, vec2(1.0, 1.0)) != 0.0;
    bool oddX = (uint(gl_FragCoord.x) & 1u) != 0u;
    bool quad_inside = oddX || gl_FragCoord.x + 1.0 < drawn.x;
    bool badX = quad_inside && abs(stepX) != abs(L - (oddX ? Lleft : Lright));''').replace(
    '''    gl_FragDepth = edge ? 1.0 : (neighbour ? 0.5 : 0.0);
}''', '''    gl_FragDepth = edge ? 1.0 : (neighbour ? 0.5 : 0.0);
    // A marked pixel is drawn by the blend pass (mask 1; its weights are 0 without an edge, so it writes the copy).
    if (badX)
    {
        out_var_SV_Target1 = vec4(1.0, 0.0, 1.0, 1.0);
        gl_FragDepth = 1.0;
    }
}''')
assert EDGE_VERIFY_MAIN.count('badX') == 2 and 'stepX = dFdxFine' in EDGE_VERIFY_MAIN

PASSES = [
    ('smaa_edge_ps', 'smaa_edge_ps.hlsl',
     'SMAA pass 1, luma edges (R8G8), a copy of the pixel, the depth mask.',
     '#define SMAA_PRESET_MEDIUM 1\n', EDGE_MAIN),
    ('smaa_edge_quad_ps', 'smaa_edge_quad_ps.hlsl',
     'SMAA pass 1 with four texels a pixel (the in-quad horizontal step from the fine derivative).',
     '#define SMAA_PRESET_MEDIUM 1\n', EDGE_QUAD_MAIN),
    ('smaa_edge_quad_verify_ps', 'smaa_edge_quad_verify_ps.hlsl',
     'diagnostic: SMAA pass 1 (five texels), a pixel whose fine-derivative step differs drawn magenta.',
     '#define SMAA_PRESET_MEDIUM 1\n', EDGE_VERIFY_MAIN),
    ('smaa_weights_ps', 'smaa_weights_ps.hlsl',
     'SMAA pass 2, blending weights, SMAA\'s medium preset (8 search steps, no diagonal or corner detection).',
     '#define SMAA_PRESET_MEDIUM 1\n', WEIGHTS_MAIN),
    ('smaa_weights_high_ps', 'smaa_weights_high_ps.hlsl',
     'SMAA pass 2, blending weights, SMAA\'s high preset (16 search steps, diagonals 8, corner rounding 25).',
     '#define SMAA_PRESET_HIGH 1\n', WEIGHTS_MAIN),
    ('smaa_blend_ps', 'smaa_blend_ps.hlsl',
     'SMAA pass 3, neighbourhood blending of the copy with the weights into the game\'s target.',
     '#define SMAA_PRESET_MEDIUM 1\n', BLEND_MAIN),
]


def main():
    body = smaa_body()
    for stem, hlsl, what, defines, main_text in PASSES:
        text = HEAD.format(what=what, hlsl=hlsl, defines=defines.rstrip('\n')) + '\n' + body + main_text
        path = os.path.join(OUT, stem + '.glsl')
        with open(path, 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        print(f'{path}: {len(text)} bytes')


if __name__ == '__main__':
    main()
