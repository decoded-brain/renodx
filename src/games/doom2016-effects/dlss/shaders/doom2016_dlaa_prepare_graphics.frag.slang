#version 450

layout(set = 0, binding = 0, std140) uniform HighFrequencyConstants_ubo
{
    vec4 texsize;
    vec4 prevviewprojectionmatrixw;
    vec4 prevviewprojectionmatrixx;
    vec4 prevviewprojectionmatrixy;
    vec4 renderpositiontoviewtexture;
    vec4 downsampletype;
    vec4 filterweights0;
    vec4 filterweights1;
    vec4 filterweights3;
    vec4 filterweights4;
    vec4 filterweights2;
    vec4 filterweights5;
    vec4 prevtexsize;
    vec4 motionblurparms;
} high_frequency;

layout(set = 0, binding = 1, std140) uniform LowFrequencyConstants_ubo
{
    vec4 projectionmatrixz;
    vec4 frustumvectl;
    vec4 frustumvectr;
    vec4 resolutionscale;
    vec4 frustumvecbl;
    vec4 frustumvecbr;
    vec4 globalvieworigin;
} low_frequency;

layout(set = 0, binding = 2) uniform sampler2D DepthTexture;
layout(set = 0, binding = 3) uniform sampler2D ObjectMotionTexture;
layout(set = 0, binding = 4) uniform sampler2D CurrentColorTexture;
layout(set = 0, binding = 5) uniform sampler2D NativeTemporalColorTexture;

layout(location = 0) out vec4 PreparedColor;
layout(location = 1) out vec2 PreparedMotion;

const vec3 kLuma = vec3(
    0.2125999927520752,
    0.7152000069618225,
    0.0722000002861023);
const float kEpsilon = 1.0e-6;
const float kHighlightStart = 0.18;
const float kHighlightFull = 1.0;
const float kMaximumTransport = 65024.0;

vec3 SanitizeNonNegative(vec3 value)
{
    if (any(isnan(value)) || any(isinf(value)))
    {
        return vec3(0.0);
    }
    return max(value, vec3(0.0));
}

float Luminance(vec3 value)
{
    return dot(value, kLuma);
}

vec2 ScreenPositionToTexture(vec2 position, vec4 bias_scale)
{
    return position * bias_scale.zw + bias_scale.xy;
}

float GetLinearDepth(float ndc_depth)
{
    float linear_depth = low_frequency.projectionmatrixz.w
                         / (ndc_depth + low_frequency.projectionmatrixz.z);
    if (linear_depth < 1.0)
    {
        linear_depth *= 10.0;
    }
    return linear_depth;
}

vec2 ReconstructMotion(ivec2 pixel)
{
    vec2 current_uv = ScreenPositionToTexture(
        vec2(pixel) + vec2(0.5),
        high_frequency.renderpositiontoviewtexture);
    vec4 depths = textureGatherOffsets(
        DepthTexture,
        current_uv,
        ivec2[](
            ivec2(-1, -1),
            ivec2(1, -1),
            ivec2(-1, 1),
            ivec2(1, 1)));
    vec3 nearest = vec3(-1.0, -1.0, depths.x);
    if (depths.y < nearest.z)
    {
        nearest = vec3(1.0, -1.0, depths.y);
    }
    if (depths.z < nearest.z)
    {
        nearest = vec3(-1.0, 1.0, depths.z);
    }
    if (depths.w < nearest.z)
    {
        nearest = vec3(1.0, 1.0, depths.w);
    }
    current_uv += nearest.xy * high_frequency.texsize.zw;
    float linear_depth = GetLinearDepth(nearest.z);
    vec2 object_motion = textureLod(
        ObjectMotionTexture,
        current_uv,
        0.0).xy;

    vec3 frustum_top = mix(
        low_frequency.frustumvectl.xyz,
        low_frequency.frustumvectr.xyz,
        current_uv.x * low_frequency.resolutionscale.z);
    vec3 frustum_bottom = mix(
        low_frequency.frustumvecbl.xyz,
        low_frequency.frustumvecbr.xyz,
        current_uv.x * low_frequency.resolutionscale.z);
    vec3 frustum = mix(
        frustum_bottom,
        frustum_top,
        1.0 - current_uv.y * low_frequency.resolutionscale.w);
    vec3 world_position = low_frequency.globalvieworigin.xyz
                          + frustum * linear_depth;

    float previous_w = dot(
        vec4(world_position, 1.0),
        high_frequency.prevviewprojectionmatrixw);
    vec2 previous_uv = vec2(
        dot(vec4(world_position, 1.0), high_frequency.prevviewprojectionmatrixx),
        dot(vec4(world_position, 1.0), high_frequency.prevviewprojectionmatrixy))
        / previous_w;
    vec2 motion = object_motion.x < 1.0
                      ? object_motion
                      : current_uv
                            - previous_uv * low_frequency.resolutionscale.xy;
    return any(isnan(motion)) || any(isinf(motion)) ? vec2(0.0) : motion;
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 maximum_pixel = textureSize(CurrentColorTexture, 0) - ivec2(1);
    vec3 color = SanitizeNonNegative(
        texelFetch(CurrentColorTexture, pixel, 0).rgb);
    float current_luma = Luminance(color);
    float local_max_luma = current_luma;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            ivec2 sample_pixel = clamp(
                pixel + ivec2(x, y),
                ivec2(0),
                maximum_pixel);
            local_max_luma = max(
                local_max_luma,
                Luminance(SanitizeNonNegative(
                    texelFetch(CurrentColorTexture, sample_pixel, 0).rgb)));
        }
    }

    float native_luma = Luminance(SanitizeNonNegative(
        texelFetch(NativeTemporalColorTexture, pixel, 0).rgb));
    float supported_native_luma = min(native_luma, local_max_luma);
    float center_support = smoothstep(
        0.25,
        0.75,
        current_luma / max(local_max_luma, kEpsilon));
    float highlight_gate = smoothstep(
        kHighlightStart,
        kHighlightFull,
        local_max_luma);

    // Alpha is ignored by NGX because AlphaUpscaling is disabled. Carry only
    // a current-frame-supported highlight target for the private commit pass.
    // It can never exceed the local 3x3 energy, so native temporal history
    // cannot keep a disappeared light alive or spread it across a dark edge.
    float highlight_target = max(current_luma, supported_native_luma)
                             * center_support
                             * highlight_gate;
    PreparedColor = vec4(
        color,
        clamp(highlight_target, 0.0, kMaximumTransport));
    PreparedMotion = ReconstructMotion(pixel);
}
