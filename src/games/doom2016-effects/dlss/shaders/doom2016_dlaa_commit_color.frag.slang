#version 450

layout(set = 0, binding = 0) uniform sampler2D NgxOutputColor;
layout(set = 0, binding = 1) uniform sampler2D PreparedColorReference;
layout(push_constant) uniform CommitSettings
{
    vec4 values;
} commit_settings;
layout(location = 0) out vec3 NativeTemporalColor;

const vec3 kLuma = vec3(
    0.2125999927520752,
    0.7152000069618225,
    0.0722000002861023);
const float kEpsilon = 1.0e-6;
const float kMaximumTransport = 65024.0;

vec3 SanitizeColor(vec3 value)
{
    if (any(isnan(value)) || any(isinf(value)))
    {
        return vec3(0.0);
    }
    return max(value, vec3(0.0));
}

float SceneLuma(vec3 color)
{
    return dot(color, kLuma);
}

vec3 LoadNgxColor(ivec2 coordinate, ivec2 maximum_coordinate)
{
    return SanitizeColor(texelFetch(
        NgxOutputColor,
        clamp(coordinate, ivec2(0), maximum_coordinate),
        0).rgb);
}

vec3 ApplyDlaaRcas(
    ivec2 coordinate,
    vec3 center,
    float sharpening)
{
    // Game-local adaptation of the scene-linear RCAS path proven by the
    // Detroit Effects addon. DOOM uses a local HDR normalization because the
    // Effects addon deliberately has no dependency on RenoDX HDR settings.
    ivec2 maximum_coordinate = max(
        textureSize(NgxOutputColor, 0) - ivec2(1),
        ivec2(0));
    vec3 north = LoadNgxColor(
        coordinate + ivec2(0, -1), maximum_coordinate);
    vec3 west = LoadNgxColor(
        coordinate + ivec2(-1, 0), maximum_coordinate);
    vec3 east = LoadNgxColor(
        coordinate + ivec2(1, 0), maximum_coordinate);
    vec3 south = LoadNgxColor(
        coordinate + ivec2(0, 1), maximum_coordinate);

    float north_luma = SceneLuma(north);
    float west_luma = SceneLuma(west);
    float center_luma = SceneLuma(center);
    float east_luma = SceneLuma(east);
    float south_luma = SceneLuma(south);
    float normalization = max(
        max(max(north_luma, west_luma),
            max(max(center_luma, east_luma), south_luma)),
        1.0);
    float inverse_normalization = 1.0 / normalization;
    north_luma *= inverse_normalization;
    west_luma *= inverse_normalization;
    center_luma *= inverse_normalization;
    east_luma *= inverse_normalization;
    south_luma *= inverse_normalization;

    float minimum_ring_luma = min(
        min(north_luma, west_luma),
        min(east_luma, south_luma));
    float maximum_ring_luma = max(
        max(north_luma, west_luma),
        max(east_luma, south_luma));
    float limited_maximum_luma = min(maximum_ring_luma, 0.99);
    float hit_minimum = minimum_ring_luma
                        / max(4.0 * limited_maximum_luma, kEpsilon);
    float hit_maximum_denominator = 4.0 * minimum_ring_luma - 4.0;
    if (abs(hit_maximum_denominator) < kEpsilon)
    {
        hit_maximum_denominator =
            hit_maximum_denominator < 0.0 ? -kEpsilon : kEpsilon;
    }
    float hit_maximum =
        (1.0 - limited_maximum_luma) / hit_maximum_denominator;
    float lobe = max(
        -0.1875,
        min(max(-hit_minimum, hit_maximum), 0.0));
    lobe *= sharpening;

    float noise =
        0.25 * (north_luma + west_luma + east_luma + south_luma)
        - center_luma;
    float maximum_luma = max(
        max(max(north_luma, west_luma), max(center_luma, east_luma)),
        south_luma);
    float minimum_luma = min(
        min(min(north_luma, west_luma), min(center_luma, east_luma)),
        south_luma);
    noise = clamp(
        abs(noise) / max(maximum_luma - minimum_luma, kEpsilon),
        0.0,
        1.0);
    lobe *= 1.0 - 0.5 * noise;

    float reciprocal_weight = 1.0 / (4.0 * lobe + 1.0);
    float sharpened_luma =
        ((north_luma + west_luma + east_luma + south_luma) * lobe
         + center_luma)
        * reciprocal_weight;
    float luma_ratio = center_luma > kEpsilon
                           ? sharpened_luma / center_luma
                           : 1.0;
    return center * clamp(luma_ratio, 0.0, 4.0);
}

void main()
{
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    ivec2 extent = textureSize(NgxOutputColor, 0);
    if (any(lessThan(pixel, ivec2(0)))
        || any(greaterThanEqual(pixel, extent)))
    {
        NativeTemporalColor = vec3(0.0);
        return;
    }

    vec4 prepared = texelFetch(PreparedColorReference, pixel, 0);
    vec3 current = SanitizeColor(prepared.rgb);
    vec3 color = LoadNgxColor(pixel, extent - ivec2(1));
    float sharpening = commit_settings.values.x;
    if (isnan(sharpening) || isinf(sharpening))
    {
        sharpening = 0.0;
    }
    sharpening = clamp(sharpening, 0.0, 1.0);
    if (sharpening > 0.0)
    {
        color = ApplyDlaaRcas(pixel, color, sharpening);
    }

    float highlight_target = prepared.a;
    if (isnan(highlight_target) || isinf(highlight_target))
    {
        highlight_target = 0.0;
    }
    highlight_target = clamp(
        highlight_target,
        0.0,
        kMaximumTransport);

    float output_luma = dot(color, kLuma);
    float current_luma = dot(current, kLuma);
    float correction_luma = max(highlight_target - output_luma, 0.0);
    vec3 correction_direction = vec3(1.0);
    if (output_luma > kEpsilon)
    {
        correction_direction = color / output_luma;
    }
    else if (current_luma > kEpsilon)
    {
        correction_direction = current / current_luma;
    }
    color += correction_direction * correction_luma;

    // B10G11R11 is unsigned floating point. Clamp deliberately rather than
    // depending on implementation-specific conversion of negative/overflowing
    // values at the attachment write.
    NativeTemporalColor = clamp(
        color,
        vec3(0.0),
        vec3(kMaximumTransport));
}
