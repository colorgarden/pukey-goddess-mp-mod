// allow: SIZE_OK — single module owns Liquid Glass HLSL shaders and DX11/DX12 backends.

#include "liquid_glass.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef _WIN32
  #include <d3dcompiler.h>
#endif

namespace pgmp {

namespace {

constexpr uint32_t maximum_glass_pairs(GlassQuality quality) noexcept {
    switch (quality) {
    case GlassQuality::Minimal:
        return 5;
    case GlassQuality::Balanced:
        return 8;
    case GlassQuality::Full:
    case GlassQuality::Auto:
        return kGlassGaussianPairCapacity;
    }
    return kGlassGaussianPairCapacity;
}

} // namespace

GlassBlurPlan make_glass_blur_plan(float physical_radius,
                                   GlassQuality quality) noexcept {
    if (!std::isfinite(physical_radius) || physical_radius <= 0.01f)
        return {};

    const float sigma = std::max(0.5f, physical_radius * 0.25f);
    const uint32_t support =
        std::max(1u, static_cast<uint32_t>(std::ceil(sigma * 3.0f)));
    GlassBlurPlan plan;
    plan.pairCount = std::min((support + 1u) / 2u, maximum_glass_pairs(quality));

    float normalization = 1.0f;
    for (uint32_t pair = 0; pair < plan.pairCount; ++pair) {
        const uint32_t firstIndex = pair * 2u + 1u;
        const uint32_t secondIndex = firstIndex + 1u;
        const float firstWeight = std::exp(
            -0.5f * static_cast<float>(firstIndex * firstIndex) / (sigma * sigma));
        const float secondWeight =
            secondIndex <= support
                ? std::exp(-0.5f * static_cast<float>(secondIndex * secondIndex) /
                           (sigma * sigma))
                : 0.0f;
        const float combinedWeight = firstWeight + secondWeight;
        plan.pairWeights[pair] = combinedWeight;
        plan.pairOffsets[pair] = (static_cast<float>(firstIndex) * firstWeight +
                                  static_cast<float>(secondIndex) * secondWeight) /
                                 combinedWeight;
        normalization += combinedWeight * 2.0f;
    }

    plan.centerWeight = 1.0f / normalization;
    for (uint32_t pair = 0; pair < plan.pairCount; ++pair)
        plan.pairWeights[pair] /= normalization;
    return plan;
}

#ifdef _WIN32

namespace {

const char* const kGlassVertexShader = R"HLSL(
cbuffer GlassCB : register(b0) {
  float4 bounds;
  float4 radii;
  float4 refraction;
  float4 filterParams;
  float4 tint;
  float4 framebuffer;
  float4 deformation;
  float4 lighting;
  float4 light;
};

struct VSOut {
  float4 pos : SV_POSITION;
  float2 pixelCoordinate : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
  const float2 corners[6] = {
    float2(0.0, 0.0), float2(1.0, 0.0), float2(1.0, 1.0),
    float2(0.0, 0.0), float2(1.0, 1.0), float2(0.0, 1.0)
  };
  float2 local = corners[vid];
  float drawExtent = max(light.z, 1.0);
  float4 drawBounds = bounds + float4(-drawExtent, -drawExtent, drawExtent, drawExtent);
  float2 position = lerp(drawBounds.xy, drawBounds.zw, local);
  float2 ndc = float2(position.x / framebuffer.x * 2.0 - 1.0,
                      1.0 - position.y / framebuffer.y * 2.0);
  VSOut output;
  output.pos = float4(ndc, 0.0, 1.0);
  output.pixelCoordinate = position;
  return output;
}
)HLSL";

const char* const kBlurShader = R"HLSL(
cbuffer BlurCB : register(b0) {
  float4 params0;
  float4 params1;
  float4 pairWeights[3];
  float4 pairOffsets[3];
};

Texture2D uSource : register(t0);
SamplerState uSampler : register(s0);

struct VSOut {
  float4 pos : SV_POSITION;
  float2 uv : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
  const float2 positions[3] = {
    float2(-1.0, 1.0), float2(3.0, 1.0), float2(-1.0, -3.0)
  };
  const float2 uvs[3] = {
    float2(0.0, 0.0), float2(2.0, 0.0), float2(0.0, 2.0)
  };
  VSOut output;
  output.pos = float4(positions[vid], 0.0, 1.0);
  output.uv = uvs[vid];
  return output;
}

float4 sampleBoxDown(float2 uv, float2 inverseSourceResolution) {
  float2 halfTexel = inverseSourceResolution * 0.5;
  float4 color = uSource.Sample(uSampler, uv + float2(-halfTexel.x, -halfTexel.y));
  color += uSource.Sample(uSampler, uv + float2(halfTexel.x, -halfTexel.y));
  color += uSource.Sample(uSampler, uv + float2(-halfTexel.x, halfTexel.y));
  color += uSource.Sample(uSampler, uv + float2(halfTexel.x, halfTexel.y));
  return color * 0.25;
}

float4 sampleGaussianPair(float4 color, float2 uv, float2 stepVector,
                          float weight, float offsetDistance) {
  float2 offset = stepVector * offsetDistance;
  color += uSource.Sample(uSampler, uv + offset) * weight;
  color += uSource.Sample(uSampler, uv - offset) * weight;
  return color;
}

float4 sampleGaussian(float2 uv, float2 inverseSourceResolution,
                      float2 direction, float centerWeight, float pairCount) {
  float4 color = uSource.Sample(uSampler, uv) * centerWeight;
  int count = int(pairCount + 0.5);
  float2 stepVector = direction * inverseSourceResolution;
  if (0 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[0].x, pairOffsets[0].x);
  if (1 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[0].y, pairOffsets[0].y);
  if (2 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[0].z, pairOffsets[0].z);
  if (3 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[0].w, pairOffsets[0].w);
  if (4 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[1].x, pairOffsets[1].x);
  if (5 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[1].y, pairOffsets[1].y);
  if (6 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[1].z, pairOffsets[1].z);
  if (7 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[1].w, pairOffsets[1].w);
  if (8 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[2].x, pairOffsets[2].x);
  if (9 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[2].y, pairOffsets[2].y);
  if (10 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[2].z, pairOffsets[2].z);
  if (11 < count) color = sampleGaussianPair(color, uv, stepVector, pairWeights[2].w, pairOffsets[2].w);
  return color;
}

float4 PS_BoxDown(VSOut input) : SV_Target {
  return sampleBoxDown(input.uv, params0.xy);
}

float4 PS_Blur(VSOut input) : SV_Target {
  return sampleGaussian(input.uv, params0.xy, params0.zw, params1.x, params1.y);
}
)HLSL";

const char* const kGlassPixelShader = R"HLSL(
cbuffer GlassCB : register(b0) {
  float4 bounds;
  float4 radii;
  float4 refraction;
  float4 filterParams;
  float4 tint;
  float4 framebuffer;
  float4 deformation;
  float4 lighting;
  float4 light;
};

Texture2D uBackdrop : register(t0);
Texture2D uRawBackdrop : register(t1);
SamplerState uSampler : register(s0);

struct PSIn {
  float4 pos : SV_POSITION;
  float2 pixelCoordinate : TEXCOORD0;
};

float radiusAt(float2 pt, float4 cornerRadii) {
  if (pt.x >= 0.0)
    return pt.y <= 0.0 ? cornerRadii.y : cornerRadii.z;
  return pt.y <= 0.0 ? cornerRadii.x : cornerRadii.w;
}

float sdRoundedRect(float2 pt, float2 halfSize, float radius) {
  float2 corner = abs(pt) - (halfSize - float2(radius, radius));
  float outside = length(max(corner, float2(0.0, 0.0))) - radius;
  float inside = min(max(corner.x, corner.y), 0.0);
  return outside + inside;
}

float sdCircle(float2 pt, float radius) {
  return length(pt) - radius;
}

float antialiasedCoverage(float signedDistance) {
  float edgeWidth = max(fwidth(signedDistance), 0.5);
  return 1.0 - smoothstep(-edgeWidth, edgeWidth, signedDistance);
}

float pixelCoverage(float signedDistance, float2 gradient) {
  float gradientLength = length(gradient);
  if (gradientLength < 0.0001)
    return signedDistance < 0.0 ? 1.0 : 0.0;
  float2 normal = abs(gradient) / gradientLength;
  float major = max(normal.x, normal.y);
  float minor = min(normal.x, normal.y);
  float offset = -signedDistance / gradientLength;
  float extent = 0.5 * (major + minor);
  if (offset <= -extent)
    return 0.0;
  if (offset >= extent)
    return 1.0;
  if (minor < 0.0001 || abs(offset) <= 0.5 * (major - minor))
    return clamp(0.5 + offset / major, 0.0, 1.0);
  float corner = extent - abs(offset);
  float area = corner * corner / (2.0 * major * minor);
  return offset < 0.0 ? area : 1.0 - area;
}

float safeSign(float value) {
  return value < 0.0 ? -1.0 : 1.0;
}

float2 safeNormalize(float2 value, float2 fallback) {
  float valueLength = length(value);
  return valueLength > 0.001 ? value / valueLength : fallback;
}

float2 jellyHalfSize(float2 halfSize, float2 deformation) {
  float2 inset = min(abs(deformation) * 0.46, float2(0.18, 0.18));
  return max(halfSize * (1.0 - inset), float2(1.0, 1.0));
}

float2 jellyCoordinate(float2 pt, float2 halfSize, float2 deformation) {
  float2 normalized = clamp(pt / max(halfSize, float2(1.0, 1.0)),
                            float2(-1.0, -1.0), float2(1.0, 1.0));
  float2 profile = float2(1.0 - normalized.y * normalized.y,
                          1.0 - normalized.x * normalized.x);
  return pt - deformation * halfSize * profile * 0.72;
}

float2 gradSdRoundedRect(float2 pt, float2 halfSize, float radius) {
  float2 corner = abs(pt) - (halfSize - float2(radius, radius));
  if (corner.x >= 0.0 || corner.y >= 0.0) {
    float2 outside = max(corner, float2(0.0, 0.0));
    float outsideLength = length(outside);
    if (outsideLength > 0.001)
      return sign(pt) * (outside / outsideLength);
    float useX = step(corner.y, corner.x);
    return float2(useX * safeSign(pt.x), (1.0 - useX) * safeSign(pt.y));
  }
  float useX = step(corner.y, corner.x);
  return sign(pt) * float2(useX, 1.0 - useX);
}

float2 gradSdCircle(float2 pt) {
  return safeNormalize(pt, float2(1.0, 0.0));
}

float circleMap(float value) {
  float mapped = clamp(value, -1.0, 1.0);
  return 1.0 - sqrt(max(0.0, 1.0 - mapped * mapped));
}

float3 toLinearSrgb(float3 color) {
  float3 low = color / 12.92;
  float3 high = pow(max((color + 0.055) / 1.055, float3(0.0, 0.0, 0.0)),
                    float3(2.4, 2.4, 2.4));
  float3 mask = step(color, float3(0.04045, 0.04045, 0.04045));
  return lerp(high, low, mask);
}

float3 fromLinearSrgb(float3 color) {
  float3 low = color * 12.92;
  float3 high = 1.055 * pow(max(color, float3(0.0, 0.0, 0.0)),
                            float3(0.41666667, 0.41666667, 0.41666667)) - 0.055;
  float3 mask = step(color, float3(0.0031308, 0.0031308, 0.0031308));
  return lerp(high, low, mask);
}

float4 filterLiquidGlassColor(float4 color, float contrast, float whitePoint,
                              float chromaMultiplier, float4 tintColor) {
  const float3 rgbToY = float3(0.2126, 0.7152, 0.0722);
  float3 linearColor = toLinearSrgb(color.rgb);
  float luminance = dot(linearColor, rgbToY);
  color.rgb = fromLinearSrgb(
      lerp(float3(luminance, luminance, luminance), linearColor, chromaMultiplier));
  float3 target = whitePoint > 0.0 ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
  color.rgb = lerp(color.rgb, target, abs(whitePoint));
  color.rgb = (color.rgb - 0.5) * (1.0 + contrast) + 0.5;
  color.rgb = lerp(color.rgb, tintColor.rgb, tintColor.a);
  return color;
}

float2 glassLightDirection(float4 lightParams) {
  return safeNormalize(lightParams.xy, float2(-0.7071, -0.7071));
}

float rimIntegral(float t, float h) {
  float u = 1.0 - sqrt(clamp(t / h, 0.0, 1.0));
  float u6 = u * u * u * u * u * u;
  return 2.0 * h * u6 * (u / 7.0 - 1.0 / 6.0);
}

float filteredRim(float signedDistance, float edgeWidth,
                  float2 distanceGradient) {
  float h = max(edgeWidth, 0.001);
  float halfPixelWidth =
      0.5 * max(abs(distanceGradient.x) + abs(distanceGradient.y), 0.0001);
  float t0 = max(-signedDistance - halfPixelWidth, 0.0);
  float t1 = max(-signedDistance + halfPixelWidth, 0.0);
  if (t1 <= 0.0)
    return 0.0;
  if (t1 - t0 < 0.0001) {
    float u = 1.0 - sqrt(clamp(t0 / h, 0.0, 1.0));
    return u * u * u * u * u;
  }
  return (rimIntegral(t1, h) - rimIntegral(t0, h)) / (t1 - t0);
}

float3 applyGlassLighting(float3 color, float signedDistance, float2 normal,
                          float edgeWidth, float2 distanceGradient,
                          float4 lightingParams, float4 lightParams) {
  float rim = filteredRim(signedDistance, edgeWidth, distanceGradient);
  float2 lightDirection = glassLightDirection(lightParams);

  float shadowFacing = max(dot(normal, -lightDirection), 0.0);
  color *= 1.0 - lightingParams.x * rim * shadowFacing;
  color += lightingParams.y * rim * (float3(1.0, 1.0, 1.0) - color);

  float specular = pow(max(dot(normal, lightDirection), 0.0),
                       max(lightParams.w, 1.0));
  color += lightingParams.z * rim * specular * (float3(1.0, 1.0, 1.0) - color);
  return color;
}

float glassOuterShadow(float signedDistance, float2 normal, float4 lightingParams,
                       float4 lightParams) {
  float extent = max(lightParams.z, 0.001);
  float falloff = 1.0 - smoothstep(0.0, extent, signedDistance);
  float direction = max(dot(normal, -glassLightDirection(lightParams)), 0.0);
  return lightingParams.w * falloff * lerp(0.35, 1.0, direction);
}

float4 sampleContent(float2 pixelCoordinate) {
  uint blurWidth = 1;
  uint blurHeight = 1;
  uBackdrop.GetDimensions(blurWidth, blurHeight);
  float2 halfTexel = 0.5 / float2((float)blurWidth, (float)blurHeight);
  float2 uv = clamp(pixelCoordinate / framebuffer.xy, halfTexel,
                    float2(1.0, 1.0) - halfTexel);
  float blurMix = clamp(deformation.z, 0.0, 1.0);
  float4 color;
  if (blurMix >= 0.999)
    color = uBackdrop.Sample(uSampler, uv);
  else if (blurMix <= 0.001)
    color = uRawBackdrop.Sample(uSampler, uv);
  else
    color = lerp(uRawBackdrop.Sample(uSampler, uv),
                 uBackdrop.Sample(uSampler, uv), blurMix);
  if (framebuffer.z > 0.5)
    color.rgb = fromLinearSrgb(color.rgb);
  return color;
}

float4 PS_LiquidGlass(PSIn input) : SV_Target {
  float2 pixelCoordinate = input.pixelCoordinate;
  float2 size = max(bounds.zw - bounds.xy, float2(1.0, 1.0));
  float2 halfSize = size * 0.5;
  float2 centeredCoordinate = pixelCoordinate - (bounds.xy + halfSize);
  bool isCircle = framebuffer.w > 0.5;
  float2 shapeHalfSize = jellyHalfSize(halfSize, deformation.xy);
  float2 shapeCoordinate =
      jellyCoordinate(centeredCoordinate, halfSize, deformation.xy);
  float radius = min(radiusAt(shapeCoordinate, radii),
                     min(shapeHalfSize.x, shapeHalfSize.y));
  float signedDistance = isCircle
      ? sdCircle(shapeCoordinate, min(shapeHalfSize.x, shapeHalfSize.y))
      : sdRoundedRect(shapeCoordinate, shapeHalfSize, radius);
  float smoothRadius = min(max(radius * 1.5, 30.0),
                           min(shapeHalfSize.x, shapeHalfSize.y));
  float2 shapeGradient = isCircle
      ? gradSdCircle(shapeCoordinate)
      : gradSdRoundedRect(shapeCoordinate, shapeHalfSize, smoothRadius);

  float2 distanceGradient = float2(ddx(signedDistance), ddy(signedDistance));
  float coverage = min(size.x, size.y) <= 128.0
                       ? pixelCoverage(signedDistance, distanceGradient)
                       : antialiasedCoverage(signedDistance);
  float shadow = (lighting.w > 0.0 && signedDistance < light.z)
                     ? glassOuterShadow(max(signedDistance, 0.0),
                                        shapeGradient, lighting, light)
                     : 0.0;
  if (coverage <= 0.0) {
    if (shadow <= 0.001)
      discard;
    return float4(0.0, 0.0, 0.0, shadow * filterParams.w);
  }

  float shadeDistance = min(signedDistance, -0.001);
  float refractionHeight = max(refraction.x, 0.001);
  float4 color;
  if (-shadeDistance >= refractionHeight) {
    color = sampleContent(pixelCoordinate);
  } else {
    float depth = 1.0 - (-shadeDistance / refractionHeight);
    float displacement = circleMap(depth) * refraction.y;
    float2 depthGradient = safeNormalize(shapeCoordinate, shapeGradient);
    float2 gradient = safeNormalize(
        shapeGradient + refraction.z * depthGradient, shapeGradient);
    float2 refractedCoordinate = pixelCoordinate + displacement * gradient;
    float dispersionIntensity =
        refraction.w *
        ((shapeCoordinate.x * shapeCoordinate.y) /
         max(shapeHalfSize.x * shapeHalfSize.y, 0.001));
    float2 dispersedCoordinate =
        displacement * gradient * dispersionIntensity;

    color = float4(0.0, 0.0, 0.0, 0.0);
    float4 red = sampleContent(refractedCoordinate + dispersedCoordinate);
    color.r += red.r / 3.5;
    color.a += red.a / 7.0;
    float4 orange = sampleContent(
        refractedCoordinate + dispersedCoordinate * (2.0 / 3.0));
    color.r += orange.r / 3.5;
    color.g += orange.g / 7.0;
    color.a += orange.a / 7.0;
    float4 yellow = sampleContent(
        refractedCoordinate + dispersedCoordinate * (1.0 / 3.0));
    color.r += yellow.r / 3.5;
    color.g += yellow.g / 3.5;
    color.a += yellow.a / 7.0;
    float4 green = sampleContent(refractedCoordinate);
    color.g += green.g / 3.5;
    color.a += green.a / 7.0;
    float4 cyan = sampleContent(
        refractedCoordinate - dispersedCoordinate * (1.0 / 3.0));
    color.g += cyan.g / 3.5;
    color.b += cyan.b / 3.0;
    color.a += cyan.a / 7.0;
    float4 blue = sampleContent(
        refractedCoordinate - dispersedCoordinate * (2.0 / 3.0));
    color.b += blue.b / 3.0;
    color.a += blue.a / 7.0;
    float4 purple = sampleContent(refractedCoordinate - dispersedCoordinate);
    color.r += purple.r / 7.0;
    color.b += purple.b / 3.0;
    color.a += purple.a / 7.0;
  }

  color = filterLiquidGlassColor(color, filterParams.x, filterParams.y,
                                 filterParams.z, tint);
  color.rgb = applyGlassLighting(color.rgb, signedDistance, shapeGradient,
                                 refractionHeight, distanceGradient,
                                 lighting, light);
  if (framebuffer.z > 0.5)
    color.rgb = toLinearSrgb(color.rgb);
  color.a = filterParams.w;
  float glassAlpha = color.a * coverage;
  float alpha = glassAlpha + shadow * filterParams.w * (1.0 - coverage);
  return float4(color.rgb * (glassAlpha / max(alpha, 0.000001)), alpha);
}
)HLSL";

struct BlurConstants {
    float invWidth;
    float invHeight;
    float dirX;
    float dirY;
    float centerWeight;
    float pairCount;
    float passKind;
    float pad;
    float pairWeights[kGlassGaussianPairCapacity];
    float pairOffsets[kGlassGaussianPairCapacity];
};

struct GlassConstants {
    float bounds[4];
    float radii[4];
    float refraction[4];
    float filterParams[4];
    float tint[4];
    float framebuffer[4];
    float deformation[4];
    float lighting[4];
    float light[4];
};

float clamp_finite(float value, float minimum, float maximum,
                   float fallback) noexcept {
    if (!std::isfinite(value)) return fallback;
    return std::min(std::max(value, minimum), maximum);
}

bool has_visible_rect(const std::vector<LiquidGlassRect>& rects) noexcept {
    for (const LiquidGlassRect& rect : rects) {
        if (rect.opacity > 0.0f && rect.x1 > rect.x0 && rect.y1 > rect.y0)
            return true;
    }
    return false;
}

BlurConstants make_blur_constants(uint32_t source_width, uint32_t source_height,
                                  float direction_x, float direction_y,
                                  float pass_kind,
                                  const GlassBlurPlan* plan) noexcept {
    BlurConstants c{};
    c.invWidth = 1.0f / static_cast<float>(source_width);
    c.invHeight = 1.0f / static_cast<float>(source_height);
    c.dirX = direction_x;
    c.dirY = direction_y;
    c.centerWeight = plan ? plan->centerWeight : 1.0f;
    c.pairCount = plan ? static_cast<float>(plan->pairCount) : 0.0f;
    c.passKind = pass_kind;
    if (plan) {
        for (uint32_t i = 0; i < kGlassGaussianPairCapacity; ++i) {
            c.pairWeights[i] = plan->pairWeights[i];
            c.pairOffsets[i] = plan->pairOffsets[i];
        }
    }
    return c;
}

GlassConstants make_glass_constants(const LiquidGlassRect& rect,
                                    uint32_t fb_width, uint32_t fb_height,
                                    float srgb_flag) noexcept {
    const float width = rect.x1 - rect.x0;
    const float height = rect.y1 - rect.y0;
    const float density = 1.0f;
    const GlassLighting& lighting = rect.style.lighting;
    const float shadowExtent = lighting.outerShadow > 0.0f
        ? clamp_finite(lighting.shadowExtent * density, 0.0f, 32.0f * density,
                       5.0f * density)
        : 0.0f;
    GlassConstants c{};
    c.bounds[0] = rect.x0;
    c.bounds[1] = rect.y0;
    c.bounds[2] = rect.x1;
    c.bounds[3] = rect.y1;
    const float maximumRadius = std::min(width, height) * 0.5f;
    c.radii[0] = clamp_finite(rect.radii.topLeft * density, 0.0f, maximumRadius, 0.0f);
    c.radii[1] = clamp_finite(rect.radii.topRight * density, 0.0f, maximumRadius, 0.0f);
    c.radii[2] = clamp_finite(rect.radii.bottomRight * density, 0.0f, maximumRadius, 0.0f);
    c.radii[3] = clamp_finite(rect.radii.bottomLeft * density, 0.0f, maximumRadius, 0.0f);
    c.refraction[0] = clamp_finite(rect.style.refractionHeight * density, 0.001f,
                                   std::max(0.001f, maximumRadius), 20.0f * density);
    c.refraction[1] = clamp_finite(rect.style.refractionAmount * density, -960.0f,
                                   960.0f, -70.0f * density);
    c.refraction[2] = clamp_finite(rect.style.depthEffect, -2.0f, 2.0f, 0.3f);
    c.refraction[3] = clamp_finite(rect.style.chromaticAberration, 0.0f, 1.0f, 0.5f);
    c.filterParams[0] = clamp_finite(rect.style.contrast, -1.0f, 1.0f, 0.0f);
    c.filterParams[1] = clamp_finite(rect.style.whitePoint, -1.0f, 1.0f, 0.0f);
    c.filterParams[2] = clamp_finite(rect.style.chromaMultiplier, 0.0f, 2.0f, 1.0f);
    c.filterParams[3] = clamp_finite(rect.opacity, 0.0f, 1.0f, 1.0f);
    c.tint[0] = clamp_finite(rect.style.tint.x, 0.0f, 1.0f, 1.0f);
    c.tint[1] = clamp_finite(rect.style.tint.y, 0.0f, 1.0f, 1.0f);
    c.tint[2] = clamp_finite(rect.style.tint.z, 0.0f, 1.0f, 1.0f);
    c.tint[3] = clamp_finite(rect.style.tint.w, 0.0f, 1.0f, 0.0f);
    c.framebuffer[0] = static_cast<float>(fb_width);
    c.framebuffer[1] = static_cast<float>(fb_height);
    c.framebuffer[2] = srgb_flag;
    c.framebuffer[3] = rect.is_circle ? 1.0f : 0.0f;
    c.deformation[0] = 0.0f;
    c.deformation[1] = 0.0f;
    c.deformation[2] = clamp_finite(rect.blur_mix, 0.0f, 1.0f, 1.0f);
    c.deformation[3] = 0.0f;
    c.lighting[0] = clamp_finite(lighting.innerShadow, 0.0f, 1.0f, 0.12f);
    c.lighting[1] = clamp_finite(lighting.rimGlow, 0.0f, 1.0f, 0.20f);
    c.lighting[2] = clamp_finite(lighting.specular, 0.0f, 2.0f, 0.35f);
    c.lighting[3] = clamp_finite(lighting.outerShadow, 0.0f, 1.0f, 0.14f);
    c.light[0] = clamp_finite(lighting.lightDirection.x, -1.0f, 1.0f, -0.7071f);
    c.light[1] = clamp_finite(lighting.lightDirection.y, -1.0f, 1.0f, -0.7071f);
    c.light[2] = shadowExtent;
    c.light[3] = clamp_finite(lighting.specularPower, 1.0f, 128.0f, 28.0f);
    return c;
}

bool is_srgb_format(DXGI_FORMAT format) noexcept {
    return format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

DXGI_FORMAT concrete_view_format(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return DXGI_FORMAT_R10G10B10A2_UNORM;
    default:
        return format;
    }
}

bool compile_shader(const char* source, const char* entry, const char* profile,
                    ID3DBlob** out_blob) noexcept {
    ID3DBlob* blob = nullptr;
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(source, std::strlen(source), nullptr, nullptr,
                                  nullptr, entry, profile, 0, 0, &blob, &errors);
    if (errors) errors->Release();
    if (FAILED(hr) || !blob) {
        if (blob) blob->Release();
        return false;
    }
    *out_blob = blob;
    return true;
}

// ---------------------------------------------------------------------------
// Direct3D 11 backend
// ---------------------------------------------------------------------------

} // namespace

struct LiquidGlassDX11::Impl {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;

    ID3D11VertexShader* vs_blur = nullptr;
    ID3D11PixelShader* ps_box = nullptr;
    ID3D11PixelShader* ps_blur = nullptr;
    ID3D11VertexShader* vs_glass = nullptr;
    ID3D11PixelShader* ps_glass = nullptr;
    ID3D11Buffer* cb_blur = nullptr;
    ID3D11Buffer* cb_glass = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11BlendState* blend_glass = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11DepthStencilState* depth_disabled = nullptr;

    ID3D11Texture2D* raw_backdrop = nullptr;
    ID3D11ShaderResourceView* raw_srv = nullptr;
    ID3D11Texture2D* blur_a = nullptr;
    ID3D11RenderTargetView* blur_a_rtv = nullptr;
    ID3D11ShaderResourceView* blur_a_srv = nullptr;
    ID3D11Texture2D* blur_b = nullptr;
    ID3D11RenderTargetView* blur_b_rtv = nullptr;
    ID3D11ShaderResourceView* blur_b_srv = nullptr;

    UINT width = 0;
    UINT height = 0;
    UINT blur_width = 0;
    UINT blur_height = 0;
    DXGI_FORMAT raw_format = DXGI_FORMAT_UNKNOWN;
    float srgb_flag = 0.0f;
    bool targets_valid = false;

    void release_targets() noexcept {
        if (raw_srv) { raw_srv->Release(); raw_srv = nullptr; }
        if (raw_backdrop) { raw_backdrop->Release(); raw_backdrop = nullptr; }
        if (blur_a_srv) { blur_a_srv->Release(); blur_a_srv = nullptr; }
        if (blur_a_rtv) { blur_a_rtv->Release(); blur_a_rtv = nullptr; }
        if (blur_a) { blur_a->Release(); blur_a = nullptr; }
        if (blur_b_srv) { blur_b_srv->Release(); blur_b_srv = nullptr; }
        if (blur_b_rtv) { blur_b_rtv->Release(); blur_b_rtv = nullptr; }
        if (blur_b) { blur_b->Release(); blur_b = nullptr; }
        targets_valid = false;
    }

    void release_all() noexcept {
        release_targets();
        if (vs_blur) { vs_blur->Release(); vs_blur = nullptr; }
        if (ps_box) { ps_box->Release(); ps_box = nullptr; }
        if (ps_blur) { ps_blur->Release(); ps_blur = nullptr; }
        if (vs_glass) { vs_glass->Release(); vs_glass = nullptr; }
        if (ps_glass) { ps_glass->Release(); ps_glass = nullptr; }
        if (cb_blur) { cb_blur->Release(); cb_blur = nullptr; }
        if (cb_glass) { cb_glass->Release(); cb_glass = nullptr; }
        if (sampler) { sampler->Release(); sampler = nullptr; }
        if (blend_glass) { blend_glass->Release(); blend_glass = nullptr; }
        if (rasterizer) { rasterizer->Release(); rasterizer = nullptr; }
        if (depth_disabled) { depth_disabled->Release(); depth_disabled = nullptr; }
    }

    bool create_blur_target(UINT w, UINT h, ID3D11Texture2D** out_tex,
                            ID3D11RenderTargetView** out_rtv,
                            ID3D11ShaderResourceView** out_srv) noexcept {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        td.SampleDesc.Count = 1;
        td.SampleDesc.Quality = 0;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&td, nullptr, out_tex)) || !*out_tex)
            return false;
        if (FAILED(device->CreateRenderTargetView(*out_tex, nullptr, out_rtv)) ||
            !*out_rtv)
            return false;
        if (FAILED(device->CreateShaderResourceView(*out_tex, nullptr, out_srv)) ||
            !*out_srv)
            return false;
        return true;
    }

    bool ensure_targets(UINT w, UINT h, DXGI_FORMAT format) noexcept {
        if (targets_valid && width == w && height == h && raw_format == format)
            return true;
        release_targets();
        if (w < 2 || h < 2) return false;
        width = w;
        height = h;
        raw_format = format;
        blur_width = std::max(1u, (w + 1u) / 2u);
        blur_height = std::max(1u, (h + 1u) / 2u);
        srgb_flag = is_srgb_format(format) ? 1.0f : 0.0f;

        D3D11_TEXTURE2D_DESC rd{};
        rd.Width = w;
        rd.Height = h;
        rd.MipLevels = 1;
        rd.ArraySize = 1;
        rd.Format = format;
        rd.SampleDesc.Count = 1;
        rd.SampleDesc.Quality = 0;
        rd.Usage = D3D11_USAGE_DEFAULT;
        rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&rd, nullptr, &raw_backdrop)) ||
            !raw_backdrop) {
            release_targets();
            return false;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format = concrete_view_format(format);
        srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(raw_backdrop, &srv, &raw_srv)) ||
            !raw_srv) {
            release_targets();
            return false;
        }
        if (!create_blur_target(blur_width, blur_height, &blur_a, &blur_a_rtv,
                                &blur_a_srv) ||
            !create_blur_target(blur_width, blur_height, &blur_b, &blur_b_rtv,
                                &blur_b_srv)) {
            release_targets();
            return false;
        }
        targets_valid = true;
        return true;
    }

    void update_cb(ID3D11Buffer* buffer, const void* data, size_t size) noexcept {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return;
        std::memcpy(mapped.pData, data, size);
        context->Unmap(buffer, 0);
    }
};

LiquidGlassDX11::LiquidGlassDX11() = default;
LiquidGlassDX11::~LiquidGlassDX11() { shutdown(); }

bool LiquidGlassDX11::init(ID3D11Device* device, ID3D11DeviceContext* context) {
    shutdown();
    if (!device || !context) return false;
    impl_ = std::make_unique<Impl>();
    Impl& d = *impl_;
    d.device = device;
    d.context = context;

    ID3DBlob* vs_blur_blob = nullptr;
    ID3DBlob* ps_box_blob = nullptr;
    ID3DBlob* ps_blur_blob = nullptr;
    ID3DBlob* vs_glass_blob = nullptr;
    ID3DBlob* ps_glass_blob = nullptr;
    bool ok = compile_shader(kBlurShader, "VSMain", "vs_5_0", &vs_blur_blob) &&
              compile_shader(kBlurShader, "PS_BoxDown", "ps_5_0", &ps_box_blob) &&
              compile_shader(kBlurShader, "PS_Blur", "ps_5_0", &ps_blur_blob) &&
              compile_shader(kGlassVertexShader, "VSMain", "vs_5_0", &vs_glass_blob) &&
              compile_shader(kGlassPixelShader, "PS_LiquidGlass", "ps_5_0", &ps_glass_blob);

    if (ok) {
        ok = SUCCEEDED(d.device->CreateVertexShader(vs_blur_blob->GetBufferPointer(),
                                                    vs_blur_blob->GetBufferSize(),
                                                    nullptr, &d.vs_blur));
    }
    if (ok) {
        ok = SUCCEEDED(d.device->CreatePixelShader(ps_box_blob->GetBufferPointer(),
                                                   ps_box_blob->GetBufferSize(),
                                                   nullptr, &d.ps_box));
    }
    if (ok) {
        ok = SUCCEEDED(d.device->CreatePixelShader(ps_blur_blob->GetBufferPointer(),
                                                   ps_blur_blob->GetBufferSize(),
                                                   nullptr, &d.ps_blur));
    }
    if (ok) {
        ok = SUCCEEDED(d.device->CreateVertexShader(vs_glass_blob->GetBufferPointer(),
                                                    vs_glass_blob->GetBufferSize(),
                                                    nullptr, &d.vs_glass));
    }
    if (ok) {
        ok = SUCCEEDED(d.device->CreatePixelShader(ps_glass_blob->GetBufferPointer(),
                                                   ps_glass_blob->GetBufferSize(),
                                                   nullptr, &d.ps_glass));
    }
    if (vs_blur_blob) vs_blur_blob->Release();
    if (ps_box_blob) ps_box_blob->Release();
    if (ps_blur_blob) ps_blur_blob->Release();
    if (vs_glass_blob) vs_glass_blob->Release();
    if (ps_glass_blob) ps_glass_blob->Release();

    if (ok) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = 256;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ok = SUCCEEDED(d.device->CreateBuffer(&bd, nullptr, &d.cb_blur)) &&
             SUCCEEDED(d.device->CreateBuffer(&bd, nullptr, &d.cb_glass));
    }
    if (ok) {
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.ComparisonFunc = D3D11_COMPARISON_NEVER;
        sd.MinLOD = 0.0f;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(d.device->CreateSamplerState(&sd, &d.sampler));
    }
    if (ok) {
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ok = SUCCEEDED(d.device->CreateBlendState(&bd, &d.blend_glass));
    }
    if (ok) {
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.FrontCounterClockwise = FALSE;
        rd.DepthClipEnable = FALSE;
        rd.ScissorEnable = FALSE;
        rd.MultisampleEnable = FALSE;
        rd.AntialiasedLineEnable = FALSE;
        ok = SUCCEEDED(d.device->CreateRasterizerState(&rd, &d.rasterizer));
    }
    if (ok) {
        D3D11_DEPTH_STENCIL_DESC dd{};
        dd.DepthEnable = FALSE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        dd.StencilEnable = FALSE;
        ok = SUCCEEDED(d.device->CreateDepthStencilState(&dd, &d.depth_disabled));
    }

    if (!ok) {
        d.release_all();
        impl_.reset();
        return false;
    }
    return true;
}

void LiquidGlassDX11::shutdown() {
    if (!impl_) return;
    impl_->release_all();
    impl_->device = nullptr;
    impl_->context = nullptr;
    impl_.reset();
}

void LiquidGlassDX11::on_resize() {
    if (impl_) impl_->release_targets();
}

bool LiquidGlassDX11::render(ID3D11Texture2D* backbuffer,
                             ID3D11RenderTargetView* target_rtv,
                             const std::vector<LiquidGlassRect>& rects,
                             const GlassBackdropStyle& backdrop) {
    if (!impl_ || !impl_->device || !impl_->context || !backbuffer ||
        !target_rtv || !has_visible_rect(rects))
        return false;
    Impl& d = *impl_;
    ID3D11DeviceContext* ctx = d.context;
    D3D11_TEXTURE2D_DESC bb{};
    backbuffer->GetDesc(&bb);
    if (!d.ensure_targets(bb.Width, bb.Height, bb.Format)) return false;

    const GlassBlurPlan plan = make_glass_blur_plan(
        clamp_finite(backdrop.blurRadius, 0.0f, 160.0f, 14.0f),
        backdrop.quality);

    // Save all pipeline state we are about to touch.
    ID3D11VertexShader* old_vs = nullptr;
    ID3D11PixelShader* old_ps = nullptr;
    UINT old_vs_inst_count = 16;
    ID3D11ClassInstance* old_vs_inst[16]{};
    UINT old_ps_inst_count = 16;
    ID3D11ClassInstance* old_ps_inst[16]{};
    ctx->VSGetShader(&old_vs, old_vs_inst, &old_vs_inst_count);
    ctx->PSGetShader(&old_ps, old_ps_inst, &old_ps_inst_count);

    ID3D11Buffer* old_vs_cb = nullptr;
    ID3D11Buffer* old_ps_cb = nullptr;
    ctx->VSGetConstantBuffers(0, 1, &old_vs_cb);
    ctx->PSGetConstantBuffers(0, 1, &old_ps_cb);
    ID3D11ShaderResourceView* old_srvs[2]{nullptr, nullptr};
    ctx->PSGetShaderResources(0, 2, old_srvs);
    ID3D11SamplerState* old_sampler = nullptr;
    ctx->PSGetSamplers(0, 1, &old_sampler);

    ID3D11BlendState* old_blend = nullptr;
    FLOAT old_blend_factor[4]{};
    UINT old_sample_mask = 0;
    ctx->OMGetBlendState(&old_blend, old_blend_factor, &old_sample_mask);
    ID3D11DepthStencilState* old_ds = nullptr;
    UINT old_stencil_ref = 0;
    ctx->OMGetDepthStencilState(&old_ds, &old_stencil_ref);
    ID3D11RenderTargetView* old_rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ID3D11DepthStencilView* old_dsv = nullptr;
    ctx->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtvs,
                            &old_dsv);

    ID3D11RasterizerState* old_rs = nullptr;
    ctx->RSGetState(&old_rs);
    UINT old_vp_count = 16;
    D3D11_VIEWPORT old_viewports[16]{};
    ctx->RSGetViewports(&old_vp_count, old_viewports);
    ID3D11InputLayout* old_layout = nullptr;
    ctx->IAGetInputLayout(&old_layout);
    D3D11_PRIMITIVE_TOPOLOGY old_topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ctx->IAGetPrimitiveTopology(&old_topology);

    // Capture the current game frame as raw backdrop.
    if (bb.SampleDesc.Count > 1) {
        ctx->ResolveSubresource(d.raw_backdrop, 0, backbuffer, 0,
                                concrete_view_format(bb.Format));
    } else {
        ctx->CopyResource(d.raw_backdrop, backbuffer);
    }

    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->RSSetState(d.rasterizer);
    ctx->OMSetDepthStencilState(d.depth_disabled, 0);
    ctx->PSSetSamplers(0, 1, &d.sampler);
    ctx->VSSetShader(d.vs_blur, nullptr, 0);

    D3D11_VIEWPORT blur_vp{};
    blur_vp.TopLeftX = 0.0f;
    blur_vp.TopLeftY = 0.0f;
    blur_vp.Width = static_cast<float>(d.blur_width);
    blur_vp.Height = static_cast<float>(d.blur_height);
    blur_vp.MinDepth = 0.0f;
    blur_vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &blur_vp);

    ID3D11Buffer* blur_cb = d.cb_blur;
    ctx->PSSetConstantBuffers(0, 1, &blur_cb);

    // Pass 1: box downsample raw -> blur_a.
    {
        const BlurConstants c = make_blur_constants(d.width, d.height, 0.0f, 0.0f,
                                                    0.0f, nullptr);
        d.update_cb(d.cb_blur, &c, sizeof(c));
        ID3D11RenderTargetView* rtv = d.blur_a_rtv;
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
        ID3D11ShaderResourceView* srv = d.raw_srv;
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->PSSetShader(d.ps_box, nullptr, 0);
        ctx->Draw(3, 0);
    }
    // Pass 2: horizontal Gaussian blur_a -> blur_b.
    {
        const BlurConstants c = make_blur_constants(d.blur_width, d.blur_height,
                                                    1.0f, 0.0f, 1.0f, &plan);
        d.update_cb(d.cb_blur, &c, sizeof(c));
        ID3D11RenderTargetView* rtv = d.blur_b_rtv;
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ID3D11ShaderResourceView* srv = d.blur_a_srv;
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->PSSetShader(d.ps_blur, nullptr, 0);
        ctx->Draw(3, 0);
    }
    // Pass 3: vertical Gaussian blur_b -> blur_a.
    {
        const BlurConstants c = make_blur_constants(d.blur_width, d.blur_height,
                                                    0.0f, 1.0f, 1.0f, &plan);
        d.update_cb(d.cb_blur, &c, sizeof(c));
        ID3D11RenderTargetView* rtv = d.blur_a_rtv;
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ID3D11ShaderResourceView* srv = d.blur_b_srv;
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->PSSetShader(d.ps_blur, nullptr, 0);
        ctx->Draw(3, 0);
    }

    // Composite queued glass rectangles onto the backbuffer.
    D3D11_VIEWPORT glass_vp{};
    glass_vp.TopLeftX = 0.0f;
    glass_vp.TopLeftY = 0.0f;
    glass_vp.Width = static_cast<float>(d.width);
    glass_vp.Height = static_cast<float>(d.height);
    glass_vp.MinDepth = 0.0f;
    glass_vp.MaxDepth = 1.0f;
    ctx->RSSetViewports(1, &glass_vp);

    ID3D11RenderTargetView* target = target_rtv;
    ctx->OMSetRenderTargets(1, &target, nullptr);
    const FLOAT blend_factor[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    ctx->OMSetBlendState(d.blend_glass, blend_factor, 0xFFFFFFFFu);
    ctx->VSSetShader(d.vs_glass, nullptr, 0);
    ctx->PSSetShader(d.ps_glass, nullptr, 0);
    ID3D11Buffer* glass_cb = d.cb_glass;
    ctx->VSSetConstantBuffers(0, 1, &glass_cb);
    ctx->PSSetConstantBuffers(0, 1, &glass_cb);
    ID3D11ShaderResourceView* glass_srvs[2] = {d.blur_a_srv, d.raw_srv};
    ctx->PSSetShaderResources(0, 2, glass_srvs);
    for (const LiquidGlassRect& rect : rects) {
        if (rect.opacity <= 0.0f || rect.x1 <= rect.x0 || rect.y1 <= rect.y0)
            continue;
        const GlassConstants c = make_glass_constants(rect, d.width, d.height,
                                                      d.srgb_flag);
        d.update_cb(d.cb_glass, &c, sizeof(c));
        ctx->Draw(6, 0);
    }

    // Restore everything.
    if (old_vp_count > 0) ctx->RSSetViewports(old_vp_count, old_viewports);
    ctx->RSSetState(old_rs);
    ctx->IASetInputLayout(old_layout);
    ctx->IASetPrimitiveTopology(old_topology);
    ctx->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, old_rtvs,
                            old_dsv);
    ctx->OMSetBlendState(old_blend, old_blend_factor, old_sample_mask);
    ctx->OMSetDepthStencilState(old_ds, old_stencil_ref);
    ID3D11Buffer* old_cbs_vs[1] = {old_vs_cb};
    ID3D11Buffer* old_cbs_ps[1] = {old_ps_cb};
    ctx->VSSetConstantBuffers(0, 1, old_cbs_vs);
    ctx->PSSetConstantBuffers(0, 1, old_cbs_ps);
    ctx->PSSetShaderResources(0, 2, old_srvs);
    ctx->PSSetSamplers(0, 1, &old_sampler);
    ctx->VSSetShader(old_vs, old_vs_inst, old_vs_inst_count);
    ctx->PSSetShader(old_ps, old_ps_inst, old_ps_inst_count);

    if (old_vs) old_vs->Release();
    if (old_ps) old_ps->Release();
    for (UINT i = 0; i < 16; ++i) {
        if (old_vs_inst[i]) old_vs_inst[i]->Release();
        if (old_ps_inst[i]) old_ps_inst[i]->Release();
    }
    if (old_vs_cb) old_vs_cb->Release();
    if (old_ps_cb) old_ps_cb->Release();
    if (old_srvs[0]) old_srvs[0]->Release();
    if (old_srvs[1]) old_srvs[1]->Release();
    if (old_sampler) old_sampler->Release();
    if (old_blend) old_blend->Release();
    if (old_ds) old_ds->Release();
    if (old_rs) old_rs->Release();
    if (old_layout) old_layout->Release();
    for (UINT i = 0; i < D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT; ++i) {
        if (old_rtvs[i]) old_rtvs[i]->Release();
    }
    if (old_dsv) old_dsv->Release();
    return true;
}

// ---------------------------------------------------------------------------
// Direct3D 12 backend
// ---------------------------------------------------------------------------

namespace {

constexpr UINT kDx12DescriptorCount = 8;
constexpr UINT kDx12BlurATable = 0;
constexpr UINT kDx12RawTable = 1;
constexpr UINT kDx12BlurBTable = 2;
constexpr UINT kDx12MaxGlassRects = 16;
constexpr UINT kDx12CbSlotBytes = 256;
constexpr UINT kDx12CbSlots = 3 + kDx12MaxGlassRects;

bool create_graphics_pso(ID3D12Device* device, ID3D12RootSignature* root,
                         ID3DBlob* vs, ID3DBlob* ps, DXGI_FORMAT rtv_format,
                         bool alpha_blend, ID3D12PipelineState** out) noexcept {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root;
    pd.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pd.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    pd.BlendState.AlphaToCoverageEnable = FALSE;
    pd.BlendState.IndependentBlendEnable = FALSE;
    pd.BlendState.RenderTarget[0].BlendEnable = alpha_blend ? TRUE : FALSE;
    pd.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
    pd.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    pd.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    pd.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    pd.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    pd.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.FrontCounterClockwise = FALSE;
    pd.RasterizerState.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
    pd.RasterizerState.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
    pd.RasterizerState.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.RasterizerState.MultisampleEnable = FALSE;
    pd.RasterizerState.AntialiasedLineEnable = FALSE;
    pd.RasterizerState.ForcedSampleCount = 0;
    pd.RasterizerState.ConservativeRaster = D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
    pd.DepthStencilState.DepthEnable = FALSE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    pd.DepthStencilState.StencilEnable = FALSE;
    pd.InputLayout = {nullptr, 0};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = rtv_format;
    pd.DSVFormat = DXGI_FORMAT_UNKNOWN;
    pd.SampleDesc.Count = 1;
    pd.SampleDesc.Quality = 0;
    pd.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;
    return SUCCEEDED(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(out)));
}

void emit_transition(ID3D12GraphicsCommandList* cmd, ID3D12Resource* resource,
                     D3D12_RESOURCE_STATES& state,
                     D3D12_RESOURCE_STATES after) noexcept {
    if (!resource || state == after) {
        state = after;
        return;
    }
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = state;
    barrier.Transition.StateAfter = after;
    cmd->ResourceBarrier(1, &barrier);
    state = after;
}

} // namespace

struct LiquidGlassDX12::Impl {
    ID3D12Device* device = nullptr;
    ID3D12RootSignature* root_signature = nullptr;
    ID3D12PipelineState* pso_box = nullptr;
    ID3D12PipelineState* pso_blur = nullptr;
    ID3D12PipelineState* pso_glass = nullptr;
    ID3D12DescriptorHeap* srv_heap = nullptr;
    ID3D12DescriptorHeap* rtv_heap = nullptr;
    UINT srv_inc = 0;
    UINT rtv_inc = 0;
    ID3D12Resource* cb_upload = nullptr;
    uint8_t* cb_mapped = nullptr;
    UINT cb_slot_count = 0;

    ID3DBlob* vs_blur_blob = nullptr;
    ID3DBlob* ps_box_blob = nullptr;
    ID3DBlob* ps_blur_blob = nullptr;
    ID3DBlob* vs_glass_blob = nullptr;
    ID3DBlob* ps_glass_blob = nullptr;

    ID3D12Resource* raw_backdrop = nullptr;
    ID3D12Resource* blur_a = nullptr;
    ID3D12Resource* blur_b = nullptr;
    D3D12_RESOURCE_STATES raw_state = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_STATES blur_a_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    D3D12_RESOURCE_STATES blur_b_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

    UINT width = 0;
    UINT height = 0;
    UINT blur_width = 0;
    UINT blur_height = 0;
    DXGI_FORMAT raw_format = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT glass_pso_format = DXGI_FORMAT_UNKNOWN;
    float srgb_flag = 0.0f;
    bool targets_valid = false;

    D3D12_CPU_DESCRIPTOR_HANDLE srv_cpu(UINT index) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srv_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(index) * srv_inc;
        return h;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu(UINT index) const noexcept {
        D3D12_GPU_DESCRIPTOR_HANDLE h = srv_heap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<UINT64>(index) * srv_inc;
        return h;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtv_cpu(UINT index) const noexcept {
        D3D12_CPU_DESCRIPTOR_HANDLE h = rtv_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(index) * rtv_inc;
        return h;
    }

    void release_targets() noexcept {
        if (raw_backdrop) { raw_backdrop->Release(); raw_backdrop = nullptr; }
        if (blur_a) { blur_a->Release(); blur_a = nullptr; }
        if (blur_b) { blur_b->Release(); blur_b = nullptr; }
        raw_state = D3D12_RESOURCE_STATE_COMMON;
        blur_a_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        blur_b_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        targets_valid = false;
    }

    void release_all() noexcept {
        release_targets();
        if (cb_upload) {
            if (cb_mapped) cb_upload->Unmap(0, nullptr);
            cb_upload->Release();
            cb_upload = nullptr;
            cb_mapped = nullptr;
        }
        if (srv_heap) { srv_heap->Release(); srv_heap = nullptr; }
        if (rtv_heap) { rtv_heap->Release(); rtv_heap = nullptr; }
        if (pso_box) { pso_box->Release(); pso_box = nullptr; }
        if (pso_blur) { pso_blur->Release(); pso_blur = nullptr; }
        if (pso_glass) { pso_glass->Release(); pso_glass = nullptr; }
        if (root_signature) { root_signature->Release(); root_signature = nullptr; }
        if (vs_blur_blob) { vs_blur_blob->Release(); vs_blur_blob = nullptr; }
        if (ps_box_blob) { ps_box_blob->Release(); ps_box_blob = nullptr; }
        if (ps_blur_blob) { ps_blur_blob->Release(); ps_blur_blob = nullptr; }
        if (vs_glass_blob) { vs_glass_blob->Release(); vs_glass_blob = nullptr; }
        if (ps_glass_blob) { ps_glass_blob->Release(); ps_glass_blob = nullptr; }
        glass_pso_format = DXGI_FORMAT_UNKNOWN;
    }

    bool create_texture(UINT w, UINT h, DXGI_FORMAT format,
                        D3D12_RESOURCE_FLAGS flags,
                        D3D12_RESOURCE_STATES initial,
                        ID3D12Resource** out) noexcept {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        hp.CreationNodeMask = 0;
        hp.VisibleNodeMask = 0;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Alignment = 0;
        rd.Width = w;
        rd.Height = h;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = format;
        rd.SampleDesc.Count = 1;
        rd.SampleDesc.Quality = 0;
        rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        rd.Flags = flags;
        return SUCCEEDED(device->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &rd, initial, nullptr,
            IID_PPV_ARGS(out)));
    }

    bool ensure_targets(UINT w, UINT h, DXGI_FORMAT format) noexcept {
        if (targets_valid && width == w && height == h && raw_format == format &&
            pso_glass && glass_pso_format == format)
            return true;
        if (targets_valid &&
            (width != w || height != h || raw_format != format)) {
            release_targets();
        }
        if (!pso_glass || glass_pso_format != format) {
            if (pso_glass) { pso_glass->Release(); pso_glass = nullptr; }
            if (!create_graphics_pso(device, root_signature, vs_glass_blob,
                                     ps_glass_blob, format, true, &pso_glass)) {
                glass_pso_format = DXGI_FORMAT_UNKNOWN;
                return false;
            }
            glass_pso_format = format;
        }
        if (targets_valid) return true;
        if (w < 2 || h < 2) return false;
        width = w;
        height = h;
        raw_format = format;
        blur_width = std::max(1u, (w + 1u) / 2u);
        blur_height = std::max(1u, (h + 1u) / 2u);
        srgb_flag = is_srgb_format(format) ? 1.0f : 0.0f;

        if (!create_texture(w, h, format, D3D12_RESOURCE_FLAG_NONE,
                            D3D12_RESOURCE_STATE_COPY_DEST, &raw_backdrop)) {
            release_targets();
            return false;
        }
        raw_state = D3D12_RESOURCE_STATE_COPY_DEST;
        if (!create_texture(blur_width, blur_height,
                            DXGI_FORMAT_R16G16B16A16_FLOAT,
                            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &blur_a) ||
            !create_texture(blur_width, blur_height,
                            DXGI_FORMAT_R16G16B16A16_FLOAT,
                            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &blur_b)) {
            release_targets();
            return false;
        }
        blur_a_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        blur_b_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        D3D12_RENDER_TARGET_VIEW_DESC rtv{};
        rtv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        device->CreateRenderTargetView(blur_a, &rtv, rtv_cpu(0));
        device->CreateRenderTargetView(blur_b, &rtv, rtv_cpu(1));

        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = 1;
        srv.Texture2D.PlaneSlice = 0;
        srv.Texture2D.ResourceMinLODClamp = 0.0f;
        srv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        device->CreateShaderResourceView(blur_a, &srv, srv_cpu(kDx12BlurATable));
        srv.Format = concrete_view_format(format);
        device->CreateShaderResourceView(raw_backdrop, &srv, srv_cpu(kDx12RawTable));
        srv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        device->CreateShaderResourceView(blur_b, &srv, srv_cpu(kDx12BlurBTable));
        device->CreateShaderResourceView(blur_a, &srv, srv_cpu(kDx12BlurBTable + 1));

        targets_valid = true;
        return true;
    }

    D3D12_GPU_VIRTUAL_ADDRESS write_cb(UINT slot, const void* data,
                                       size_t size) noexcept {
        if (!cb_mapped || slot >= cb_slot_count || size > kDx12CbSlotBytes)
            return 0;
        uint8_t* dst = cb_mapped + static_cast<size_t>(slot) * kDx12CbSlotBytes;
        std::memcpy(dst, data, size);
        return cb_upload->GetGPUVirtualAddress() +
               static_cast<UINT64>(slot) * kDx12CbSlotBytes;
    }
};

LiquidGlassDX12::LiquidGlassDX12() = default;
LiquidGlassDX12::~LiquidGlassDX12() { shutdown(); }

bool LiquidGlassDX12::init(ID3D12Device* device) {
    shutdown();
    if (!device) return false;
    impl_ = std::make_unique<Impl>();
    Impl& d = *impl_;
    d.device = device;

    bool ok = compile_shader(kBlurShader, "VSMain", "vs_5_0", &d.vs_blur_blob) &&
              compile_shader(kBlurShader, "PS_BoxDown", "ps_5_0", &d.ps_box_blob) &&
              compile_shader(kBlurShader, "PS_Blur", "ps_5_0", &d.ps_blur_blob) &&
              compile_shader(kGlassVertexShader, "VSMain", "vs_5_0", &d.vs_glass_blob) &&
              compile_shader(kGlassPixelShader, "PS_LiquidGlass", "ps_5_0", &d.ps_glass_blob);

    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 2;
    range.BaseShaderRegister = 0;
    range.RegisterSpace = 0;
    range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[0].Descriptor.RegisterSpace = 0;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MipLODBias = 0.0f;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    sampler.MinLOD = 0.0f;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderRegister = 0;
    sampler.RegisterSpace = 0;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC root_desc{};
    root_desc.NumParameters = 2;
    root_desc.pParameters = params;
    root_desc.NumStaticSamplers = 1;
    root_desc.pStaticSamplers = &sampler;
    root_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    if (ok) {
        ID3DBlob* signature_blob = nullptr;
        ID3DBlob* error_blob = nullptr;
        const HRESULT hr = D3D12SerializeRootSignature(
            &root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature_blob, &error_blob);
        if (error_blob) error_blob->Release();
        if (SUCCEEDED(hr) && signature_blob) {
            ok = SUCCEEDED(d.device->CreateRootSignature(
                0, signature_blob->GetBufferPointer(),
                signature_blob->GetBufferSize(),
                IID_PPV_ARGS(&d.root_signature)));
        } else {
            ok = false;
        }
        if (signature_blob) signature_blob->Release();
    }
    if (ok) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = kDx12DescriptorCount;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hd.NodeMask = 0;
        ok = SUCCEEDED(d.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&d.srv_heap)));
        if (ok) {
            d.srv_inc = d.device->GetDescriptorHandleIncrementSize(
                D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }
    }
    if (ok) {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 2;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        hd.NodeMask = 0;
        ok = SUCCEEDED(d.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&d.rtv_heap)));
        if (ok) {
            d.rtv_inc = d.device->GetDescriptorHandleIncrementSize(
                D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        }
    }
    if (ok) {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        hp.CreationNodeMask = 0;
        hp.VisibleNodeMask = 0;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Alignment = 0;
        rd.Width = static_cast<UINT64>(kDx12CbSlots) * kDx12CbSlotBytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.SampleDesc.Quality = 0;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        rd.Flags = D3D12_RESOURCE_FLAG_NONE;
        ok = SUCCEEDED(d.device->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ,
            nullptr, IID_PPV_ARGS(&d.cb_upload)));
        if (ok) {
            D3D12_RANGE read_range{0, 0};
            void* mapped = nullptr;
            ok = SUCCEEDED(d.cb_upload->Map(0, &read_range, &mapped)) && mapped;
            if (ok) {
                d.cb_mapped = static_cast<uint8_t*>(mapped);
                d.cb_slot_count = kDx12CbSlots;
            }
        }
    }
    if (ok) {
        ok = create_graphics_pso(d.device, d.root_signature, d.vs_blur_blob,
                                 d.ps_box_blob, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                 false, &d.pso_box) &&
             create_graphics_pso(d.device, d.root_signature, d.vs_blur_blob,
                                 d.ps_blur_blob, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                 false, &d.pso_blur);
    }
    if (!ok) {
        d.release_all();
        impl_.reset();
        return false;
    }
    return true;
}

void LiquidGlassDX12::shutdown() {
    if (!impl_) return;
    impl_->release_all();
    impl_->device = nullptr;
    impl_.reset();
}

void LiquidGlassDX12::on_resize() {
    if (impl_) impl_->release_targets();
}

bool LiquidGlassDX12::render(ID3D12GraphicsCommandList* command_list,
                             ID3D12Resource* backbuffer,
                             D3D12_CPU_DESCRIPTOR_HANDLE backbuffer_rtv,
                             const std::vector<LiquidGlassRect>& rects,
                             const GlassBackdropStyle& backdrop) {
    if (!impl_ || !impl_->device || !command_list || !backbuffer ||
        !has_visible_rect(rects))
        return false;
    Impl& d = *impl_;
    const D3D12_RESOURCE_DESC bd = backbuffer->GetDesc();
    if (bd.SampleDesc.Count != 1) return false;
    if (!d.ensure_targets(static_cast<UINT>(bd.Width),
                          static_cast<UINT>(bd.Height), bd.Format))
        return false;

    const GlassBlurPlan plan = make_glass_blur_plan(
        clamp_finite(backdrop.blurRadius, 0.0f, 160.0f, 14.0f),
        backdrop.quality);

    // Capture the game's backbuffer into raw_backdrop.
    D3D12_RESOURCE_STATES bb_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
    emit_transition(command_list, backbuffer, bb_state,
                    D3D12_RESOURCE_STATE_COPY_SOURCE);
    emit_transition(command_list, d.raw_backdrop, d.raw_state,
                    D3D12_RESOURCE_STATE_COPY_DEST);
    command_list->CopyResource(d.raw_backdrop, backbuffer);
    emit_transition(command_list, backbuffer, bb_state,
                    D3D12_RESOURCE_STATE_RENDER_TARGET);
    emit_transition(command_list, d.raw_backdrop, d.raw_state,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

    command_list->SetGraphicsRootSignature(d.root_signature);
    ID3D12DescriptorHeap* heaps[1] = {d.srv_heap};
    command_list->SetDescriptorHeaps(1, heaps);
    command_list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    D3D12_VIEWPORT blur_vp{};
    blur_vp.TopLeftX = 0.0f;
    blur_vp.TopLeftY = 0.0f;
    blur_vp.Width = static_cast<float>(d.blur_width);
    blur_vp.Height = static_cast<float>(d.blur_height);
    blur_vp.MinDepth = 0.0f;
    blur_vp.MaxDepth = 1.0f;
    D3D12_RECT blur_scissor{0, 0, static_cast<LONG>(d.blur_width),
                            static_cast<LONG>(d.blur_height)};
    command_list->RSSetViewports(1, &blur_vp);
    command_list->RSSetScissorRects(1, &blur_scissor);

    // Pass 1: box downsample raw -> blur_a.
    {
        emit_transition(command_list, d.blur_a, d.blur_a_state,
                        D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = d.rtv_cpu(0);
        command_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        command_list->SetPipelineState(d.pso_box);
        const BlurConstants c = make_blur_constants(d.width, d.height, 0.0f,
                                                    0.0f, 0.0f, nullptr);
        command_list->SetGraphicsRootConstantBufferView(0, d.write_cb(0, &c, sizeof(c)));
        command_list->SetGraphicsRootDescriptorTable(1, d.srv_gpu(kDx12RawTable));
        command_list->DrawInstanced(3, 1, 0, 0);
        emit_transition(command_list, d.blur_a, d.blur_a_state,
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    // Pass 2: horizontal Gaussian blur_a -> blur_b.
    {
        emit_transition(command_list, d.blur_b, d.blur_b_state,
                        D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = d.rtv_cpu(1);
        command_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        command_list->SetPipelineState(d.pso_blur);
        const BlurConstants c = make_blur_constants(d.blur_width, d.blur_height,
                                                    1.0f, 0.0f, 1.0f, &plan);
        command_list->SetGraphicsRootConstantBufferView(0, d.write_cb(1, &c, sizeof(c)));
        command_list->SetGraphicsRootDescriptorTable(1, d.srv_gpu(kDx12BlurATable));
        command_list->DrawInstanced(3, 1, 0, 0);
        emit_transition(command_list, d.blur_b, d.blur_b_state,
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }
    // Pass 3: vertical Gaussian blur_b -> blur_a.
    {
        emit_transition(command_list, d.blur_a, d.blur_a_state,
                        D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = d.rtv_cpu(0);
        command_list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        command_list->SetPipelineState(d.pso_blur);
        const BlurConstants c = make_blur_constants(d.blur_width, d.blur_height,
                                                    0.0f, 1.0f, 1.0f, &plan);
        command_list->SetGraphicsRootConstantBufferView(0, d.write_cb(2, &c, sizeof(c)));
        command_list->SetGraphicsRootDescriptorTable(1, d.srv_gpu(kDx12BlurBTable));
        command_list->DrawInstanced(3, 1, 0, 0);
        emit_transition(command_list, d.blur_a, d.blur_a_state,
                        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    // Composite glass rects onto the backbuffer.
    D3D12_VIEWPORT glass_vp{};
    glass_vp.TopLeftX = 0.0f;
    glass_vp.TopLeftY = 0.0f;
    glass_vp.Width = static_cast<float>(d.width);
    glass_vp.Height = static_cast<float>(d.height);
    glass_vp.MinDepth = 0.0f;
    glass_vp.MaxDepth = 1.0f;
    D3D12_RECT glass_scissor{0, 0, static_cast<LONG>(d.width),
                             static_cast<LONG>(d.height)};
    command_list->RSSetViewports(1, &glass_vp);
    command_list->RSSetScissorRects(1, &glass_scissor);
    command_list->OMSetRenderTargets(1, &backbuffer_rtv, FALSE, nullptr);
    command_list->SetPipelineState(d.pso_glass);
    command_list->SetGraphicsRootDescriptorTable(1, d.srv_gpu(kDx12BlurATable));
    UINT slot = 3;
    for (const LiquidGlassRect& rect : rects) {
        if (rect.opacity <= 0.0f || rect.x1 <= rect.x0 || rect.y1 <= rect.y0)
            continue;
        if (slot >= kDx12CbSlots) break;
        const GlassConstants c = make_glass_constants(rect, d.width, d.height,
                                                      d.srgb_flag);
        command_list->SetGraphicsRootConstantBufferView(
            0, d.write_cb(slot++, &c, sizeof(c)));
        command_list->DrawInstanced(6, 1, 0, 0);
    }
    return true;
}

#endif // _WIN32

} // namespace pgmp
