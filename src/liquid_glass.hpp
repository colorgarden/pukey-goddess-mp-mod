#pragma once

#include "imgui.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <d3d11.h>
  #include <d3d12.h>
#endif

namespace pgmp {

enum class GlassQuality : uint8_t {
    Auto,
    Full,
    Balanced,
    Minimal,
};

enum class GlassShapeKind : uint8_t {
    RoundedRect,
    Capsule,
    Circle,
};

struct CornerRadii {
    float topLeft = 28.0f;
    float topRight = 28.0f;
    float bottomRight = 28.0f;
    float bottomLeft = 28.0f;

    static constexpr CornerRadii all(float radius) noexcept {
        return CornerRadii{radius, radius, radius, radius};
    }
};

struct GlassLighting {
    float innerShadow = 0.12f;
    float rimGlow = 0.20f;
    float specular = 0.35f;
    float outerShadow = 0.14f;
    float shadowExtent = 5.0f;
    float specularPower = 28.0f;
    ImVec2 lightDirection = ImVec2(-0.7071f, -0.7071f);
};

struct GlassStyle {
    float refractionHeight = 20.0f;
    float refractionAmount = -70.0f;
    float depthEffect = 0.3f;
    float chromaticAberration = 0.5f;
    float contrast = 0.0f;
    float whitePoint = 0.0f;
    float chromaMultiplier = 1.0f;
    ImVec4 tint = ImVec4(1.0f, 1.0f, 1.0f, 0.0f);
    GlassLighting lighting{};
};

struct GlassBackdropStyle {
    float blurRadius = 0.01f;
    GlassQuality quality = GlassQuality::Auto;
};

inline constexpr uint32_t kGlassGaussianPairCapacity = 12;

struct GlassBlurPlan {
    uint32_t pairCount = 0;
    float centerWeight = 1.0f;
    std::array<float, kGlassGaussianPairCapacity> pairWeights{};
    std::array<float, kGlassGaussianPairCapacity> pairOffsets{};
};

GlassBlurPlan make_glass_blur_plan(float physical_radius,
                                   GlassQuality quality) noexcept;

struct LiquidGlassRect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    CornerRadii radii{};
    GlassStyle style{};
    bool is_circle = false;
    float blur_mix = 1.0f;
    float opacity = 1.0f;
};

#ifdef _WIN32

class LiquidGlassDX11 {
public:
    LiquidGlassDX11();
    ~LiquidGlassDX11();
    LiquidGlassDX11(const LiquidGlassDX11&) = delete;
    LiquidGlassDX11& operator=(const LiquidGlassDX11&) = delete;

    bool init(ID3D11Device* device, ID3D11DeviceContext* context);
    void shutdown();
    void on_resize();
    bool render(ID3D11Texture2D* backbuffer,
                ID3D11RenderTargetView* target_rtv,
                const std::vector<LiquidGlassRect>& rects,
                const GlassBackdropStyle& backdrop);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class LiquidGlassDX12 {
public:
    LiquidGlassDX12();
    ~LiquidGlassDX12();
    LiquidGlassDX12(const LiquidGlassDX12&) = delete;
    LiquidGlassDX12& operator=(const LiquidGlassDX12&) = delete;

    bool init(ID3D12Device* device);
    void shutdown();
    void on_resize();
    bool render(ID3D12GraphicsCommandList* command_list,
                ID3D12Resource* backbuffer,
                D3D12_CPU_DESCRIPTOR_HANDLE backbuffer_rtv,
                const std::vector<LiquidGlassRect>& rects,
                const GlassBackdropStyle& backdrop);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

#endif

} // namespace pgmp
