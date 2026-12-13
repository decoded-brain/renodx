#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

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
layout(set = 0, binding = 5, rgba16f) uniform writeonly image2D OutputColor;
layout(set = 0, binding = 6, rg16f) uniform writeonly image2D OutputMotion;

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
    ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(pixel, imageSize(OutputColor)))
        || any(greaterThanEqual(pixel, imageSize(OutputMotion))))
    {
        return;
    }

    vec3 color = texelFetch(CurrentColorTexture, pixel, 0).rgb;
    if (any(isnan(color)) || any(isinf(color)))
    {
        color = vec3(0.0);
    }
    imageStore(OutputColor, pixel, vec4(color, 1.0));
    imageStore(OutputMotion, pixel, vec4(ReconstructMotion(pixel), 0.0, 0.0));
}
