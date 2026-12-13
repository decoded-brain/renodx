#version 450

void main()
{
    // Use Vulkan's core VertexIndex. DOOM's Vulkan 1.1 device does not enable
    // shaderDrawParameters, so SV_VertexID would add an unsupported capability.
    uint id = uint(gl_VertexIndex);
    vec2 uv = vec2(
        (id == 1u) ? 2.0 : 0.0,
        (id == 2u) ? 2.0 : 0.0);
    gl_Position = vec4(
        uv * vec2(2.0, -2.0) + vec2(-1.0, 1.0),
        0.0,
        1.0);
}
