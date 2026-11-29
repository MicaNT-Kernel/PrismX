// ============================================================================
// PrismX: Zero-STL Freestanding RT Standalone Verification Binary
//
// Includes ONLY "prismx/prismx_rt.hpp" (zero STL headers, zero heap).
// Validates that prismx_rt.hpp compiles and executes cleanly without any
// hosted standard library headers on MSVC, GCC, and Clang.
// ============================================================================

#include "prismx/prismx_rt.hpp"

namespace {

int verifyFreestandingRuntime() noexcept {
    namespace rt = prismx::rt;

    // 1. Porter-Duff alpha blend check
    const std::uint32_t bg = rt::packRGBA(0u, 0u, 255u, 255u);
    const std::uint32_t fg = rt::packRGBA(255u, 0u, 0u, 128u);
    const std::uint32_t mix = rt::blendSrcOverStraight(bg, fg);
    if (rt::unpackR(mix) != 128u || rt::unpackB(mix) != 127u || rt::unpackA(mix) != 255u) {
        return 1;
    }

    // 2. Stack-owned Surface32 + rounded rect + Mica blur + blit (zero heap)
    constexpr std::uint32_t kW = 32u;
    constexpr std::uint32_t kH = 32u;
    std::uint32_t pixels[kW * kH]{};
    std::uint32_t scratch[kW]{};
    rt::Surface32 surface{ pixels, kW, kH, kW };
    surface.clear(rt::packRGBA(20u, 30u, 40u, 255u));

    rt::drawRoundedRect(
        surface, 4, 4, 24, 24, 6.0f,
        rt::packRGBA(60u, 140u, 240u, 255u),
        rt::packRGBA(255u, 255u, 255u, 255u),
        2.0f);

    if (surface.getPixel(16, 16) != rt::packRGBA(60u, 140u, 240u, 255u)) {
        return 2;
    }
    if (surface.getPixel(4, 4) != rt::packRGBA(20u, 30u, 40u, 255u)) {
        return 3;
    }

    rt::MicaBackdropParams mica{};
    mica.blurRadius = 2u;
    mica.blurPasses = 1u;
    mica.tintBGRA = rt::packRGBA(32u, 32u, 48u, 96u);
    rt::applyMicaBackdropBlur(surface, surface.bounds(), mica, scratch, kW);

    // 3. Stack-owned 3D rasterizer + Z-buffer + near-plane clipping (zero heap)
    float depth[kW * kH]{};
    surface.clear(rt::packRGBA(0u, 0u, 0u, 255u));
    rt::clearDepthBuffer(depth, kW, kH);

    const rt::Vertex3D verts[3] = {
        { {  0.0f,  1.0f, -0.5f }, { 0.0f, 0.0f, -1.0f }, { 0.5f, 0.0f }, { 1.0f, 0.4f, 0.2f } },
        { {  1.5f, -1.0f,  3.0f }, { 0.0f, 0.0f, -1.0f }, { 1.0f, 1.0f }, { 0.2f, 1.0f, 0.4f } },
        { { -1.5f, -1.0f,  3.0f }, { 0.0f, 0.0f, -1.0f }, { 0.0f, 1.0f }, { 0.2f, 0.4f, 1.0f } }
    };
    const std::uint32_t indices[3] = { 0u, 1u, 2u };

    rt::RenderState3D state{};
    state.view = rt::Mat4f::lookAt({ 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f });
    state.projection = rt::Mat4f::perspective(rt::math::kHalfPi, 1.0f, 0.5f, 20.0f);
    state.light.enabled = true;

    const rt::RasterStats stats = rt::drawMeshIndexed(surface, depth, verts, 3u, indices, 3u, state);
    if (stats.trianglesClipped != 1u || stats.trianglesRasterized == 0u || stats.pixelsShaded == 0u) {
        return 4;
    }

    for (std::uint32_t i = 0u; i < kW * kH; ++i) {
        if (!rt::math::isFinite(depth[i]) || depth[i] < 0.0f || depth[i] > 1.0f) {
            return 5;
        }
    }

    return 0;
}

} // namespace

int main() {
    return verifyFreestandingRuntime();
}
