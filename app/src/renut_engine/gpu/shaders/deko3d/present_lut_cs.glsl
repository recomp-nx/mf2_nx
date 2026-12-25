#version 460
// mf2-dk ubo=0x0 ssbo=0x0 tex=0
// mf2_nx (2026-12-16, backend/present.cpp PresentComputeLocked, mf2_present_compute): the scan-out of a frame shown at
// its own size with the game's gamma ramp, as present_ps.glsl draws it there: texel (x, y) of the frame, each colour
// channel through the ramp's 8-bit entry for roundEven(value x 255), alpha 1; stored as unorm values (byte / 255, which
// the store converts back to the byte; it puts R G B A in the back buffer's B G R A order itself; size.z 1 exchanges
// red and blue, a test). The ramp (256 words, bytes R G B 255 as the ramp texture's texels) is read once a group
// into shared memory: one texture fetch a pixel where present_ps makes four.
layout(local_size_x = 32, local_size_y = 8, local_size_z = 1) in;
layout(binding = 0, std140) uniform PresentLut
{
    uvec4 size;  // xy: the frame's (and the output's) size; z: 1 red and blue exchanged (mf2_present_compute_swap)
} g_P;
layout(binding = 0) uniform sampler2D g_Frame;
layout(binding = 0, std430) readonly buffer PresentRamp
{
    uint entry[];
} g_Ramp;
layout(binding = 0, rgba8) uniform writeonly image2D g_Back;
shared uint s_ramp[256];
void main()
{
    s_ramp[gl_LocalInvocationIndex] = g_Ramp.entry[gl_LocalInvocationIndex];
    barrier();
    uvec2 p = gl_GlobalInvocationID.xy;
    if (p.x >= g_P.size.x || p.y >= g_P.size.y)
        return;
    vec3 c = texelFetch(g_Frame, ivec2(p), 0).xyz;
    uvec3 i = uvec3(roundEven(clamp(c, vec3(0.0), vec3(1.0)) * 255.0));
    uint r = s_ramp[i.x] & 0xFFu;
    uint g = (s_ramp[i.y] >> 8u) & 0xFFu;
    uint b = (s_ramp[i.z] >> 16u) & 0xFFu;
    vec3 o = vec3(uvec3(r, g, b)) * (1.0 / 255.0);
    imageStore(g_Back, ivec2(p), vec4(g_P.size.z != 0u ? o.zyx : o, 1.0));
}
