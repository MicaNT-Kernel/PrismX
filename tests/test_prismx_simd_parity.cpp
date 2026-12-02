// ============================================================================
// PrismX: Bit-Exact SSE2 SIMD vs Scalar Parity Verification Suite
//
// Validates 100% bit-for-bit pixel equality & IEEE 802.3 CRC32 parity between
// guarded SSE2 fast-paths (PRISMX_RT_HAS_SSE2 == 1) and scalar fallback
// (PRISMX_RT_NO_SIMD / detail::scalar) across:
//   - Surface32::clear & Surface32::fillRect (aligned, unaligned, clipped, padded)
//   - clearDepthBuffer (special floats including -0.0f, non-multiple-of-4 widths)
//   - fillRectAlpha (Straight & Premultiplied across ALL alphas 0..255, opaque,
//     transparent, semi-transparent, mixed-alpha rows, saturating premul RGB,
//     non-multiple-of-4 widths, unaligned X offsets, clipped edges)
//   - applyMicaBackdropBlur (applyLuma == false && applyTint == true fast path,
//     applyLuma == true && applyTint == true, Straight & Premultiplied, clipped)
//
// Zero-STL freestanding-compatible (only <cstdint>, <cstddef> + prismx_rt.hpp).
// ============================================================================

#include "prismx/prismx_rt.hpp"

#if defined(PRISMX_RT_NO_SIMD)
static_assert(PRISMX_RT_HAS_SSE2 == 0, "PRISMX_RT_NO_SIMD must force scalar fallback");
#elif defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#  if defined(__has_include) && __has_include(<emmintrin.h>)
static_assert(PRISMX_RT_HAS_SSE2 == 1, "x86_64/SSE2 builds must enable SSE2 fast-paths");
#  endif
#endif

namespace {

namespace rt = prismx::rt;

// Verify Surface32::clear and Surface32::fillRect remain constexpr even with SSE2 enabled.
constexpr std::uint32_t verifyConstexprFill() noexcept {
    std::uint32_t buf[16]{};
    rt::Surface32 s{ buf, 4u, 4u, 4u };
    s.clear(0xFF112233u);
    s.fillRect(1, 1, 2, 2, 0xFF445566u);
    return buf[0] ^ buf[5] ^ buf[10] ^ buf[15];
}
static_assert(verifyConstexprFill() == 0u, "Surface32::clear/fillRect must remain constexpr");

[[nodiscard]] std::uint32_t crc32Update(std::uint32_t crc, const void* data, std::size_t bytes) noexcept {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0u; i < bytes; ++i) {
        crc ^= static_cast<std::uint32_t>(p[i]);
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc;
}

[[nodiscard]] std::uint32_t crc32Finish(std::uint32_t crc) noexcept {
    return ~crc;
}

[[nodiscard]] std::uint32_t crc32Buffer(const void* data, std::size_t bytes) noexcept {
    return crc32Finish(crc32Update(0xFFFFFFFFu, data, bytes));
}

[[nodiscard]] bool buffersEqualU32(const std::uint32_t* a, const std::uint32_t* b, std::size_t count) noexcept {
    for (std::size_t i = 0u; i < count; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool buffersEqualF32Bits(const float* a, const float* b, std::size_t count) noexcept {
    for (std::size_t i = 0u; i < count; ++i) {
        if (rt::math::bitCastU32(a[i]) != rt::math::bitCastU32(b[i])) {
            return false;
        }
    }
    return true;
}

// Exact scalar reference helpers (mirroring PRISMX_RT_NO_SIMD code paths directly)
void clearScalarRef(const rt::Surface32& s, std::uint32_t bgra) noexcept {
    if (!s.isValid()) return;
    for (std::uint32_t y = 0u; y < s.height; ++y) {
        rt::detail::scalar::fillRowU32(s.rowPtr(y), s.width, bgra);
    }
}

void fillRectScalarRef(
    const rt::Surface32& s,
    std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h,
    std::uint32_t bgra, const rt::RectI* clip = nullptr) noexcept {
    if (!s.isValid() || w <= 0 || h <= 0) return;
    rt::RectI r = rt::RectI{ x, y, w, h }.intersect(s.bounds());
    if (clip != nullptr) r = r.intersect(*clip);
    if (r.isEmpty()) return;
    const std::uint32_t x0 = static_cast<std::uint32_t>(r.x);
    const std::uint32_t y0 = static_cast<std::uint32_t>(r.y);
    const std::uint32_t rw = static_cast<std::uint32_t>(r.w);
    const std::uint32_t y1 = y0 + static_cast<std::uint32_t>(r.h);
    for (std::uint32_t py = y0; py < y1; ++py) {
        rt::detail::scalar::fillRowU32(s.rowPtr(py) + x0, rw, bgra);
    }
}

void clearDepthScalarRef(
    float* depthBuf, std::uint32_t width, std::uint32_t height,
    std::uint32_t pitchPixels, float clearValue) noexcept {
    if (depthBuf == nullptr || width == 0u || height == 0u) return;
    const std::uint32_t stride = (pitchPixels >= width) ? pitchPixels : width;
    for (std::uint32_t y = 0u; y < height; ++y) {
        rt::detail::scalar::fillRowF32(depthBuf + static_cast<std::size_t>(y) * stride, width, clearValue);
    }
}

void fillRectAlphaScalarRef(
    const rt::Surface32& dst,
    std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h,
    std::uint32_t srcBGRA, rt::AlphaMode mode, const rt::RectI* clip = nullptr) noexcept {
    if (!dst.isValid() || w <= 0 || h <= 0) return;
    const std::uint32_t sa = rt::unpackA(srcBGRA);
    if (sa == 0u && (mode == rt::AlphaMode::Straight || (srcBGRA & 0x00FFFFFFu) == 0u)) return;
    rt::RectI r = rt::RectI{ x, y, w, h }.intersect(dst.bounds());
    if (clip != nullptr) r = r.intersect(*clip);
    if (r.isEmpty()) return;
    if (sa == 255u) {
        fillRectScalarRef(dst, r.x, r.y, r.w, r.h, srcBGRA);
        return;
    }
    const std::uint32_t x0 = static_cast<std::uint32_t>(r.x);
    const std::uint32_t y0 = static_cast<std::uint32_t>(r.y);
    const std::uint32_t rw = static_cast<std::uint32_t>(r.w);
    const std::uint32_t y1 = y0 + static_cast<std::uint32_t>(r.h);
    if (mode == rt::AlphaMode::Premultiplied) {
        for (std::uint32_t py = y0; py < y1; ++py) {
            rt::detail::scalar::blendRowPremul(dst.rowPtr(py) + x0, rw, srcBGRA);
        }
    } else {
        for (std::uint32_t py = y0; py < y1; ++py) {
            rt::detail::scalar::blendRowStraight(dst.rowPtr(py) + x0, rw, srcBGRA);
        }
    }
}

void applyMicaBackdropBlurScalarRef(
    const rt::Surface32& surface,
    const rt::RectI& region,
    const rt::MicaBackdropParams& params,
    std::uint32_t* scratchLine,
    std::size_t scratchCapacity) noexcept {
    // First apply blur-only pass (no tint/luma), then scalar luma + tint pass
    rt::MicaBackdropParams blurOnly = params;
    blurOnly.tintBGRA = 0u;
    blurOnly.luminosityOpacity = 0u;
    blurOnly.tintMode = rt::AlphaMode::Straight;
    rt::applyMicaBackdropBlur(surface, region, blurOnly, scratchLine, scratchCapacity);

    const rt::RectI r = region.intersect(surface.bounds());
    if (r.isEmpty()) return;

    const std::uint32_t tintA = rt::unpackA(params.tintBGRA);
    const bool applyLuma = params.luminosityOpacity > 0u;
    const bool applyTint = (tintA > 0u) || (params.tintMode == rt::AlphaMode::Premultiplied && params.tintBGRA != 0u);
    if (!applyLuma && !applyTint) return;

    const std::uint32_t x0 = static_cast<std::uint32_t>(r.x);
    const std::uint32_t y0 = static_cast<std::uint32_t>(r.y);
    const std::uint32_t rw = static_cast<std::uint32_t>(r.w);
    const std::uint32_t rh = static_cast<std::uint32_t>(r.h);

    const std::uint32_t tintLuma =
        (77u * rt::unpackR(params.tintBGRA) + 150u * rt::unpackG(params.tintBGRA) + 29u * rt::unpackB(params.tintBGRA)) >> 8;
    const std::uint32_t lumaOp = params.luminosityOpacity;
    const std::uint32_t invLumaOp = 255u - lumaOp;

    for (std::uint32_t y = 0u; y < rh; ++y) {
        std::uint32_t* row = surface.rowPtr(y0 + y) + x0;
        for (std::uint32_t x = 0u; x < rw; ++x) {
            std::uint32_t px = row[x];
            if (applyLuma) {
                const std::uint32_t b = rt::div255(static_cast<std::uint32_t>(rt::unpackB(px)) * invLumaOp + tintLuma * lumaOp);
                const std::uint32_t g = rt::div255(static_cast<std::uint32_t>(rt::unpackG(px)) * invLumaOp + tintLuma * lumaOp);
                const std::uint32_t rCh = rt::div255(static_cast<std::uint32_t>(rt::unpackR(px)) * invLumaOp + tintLuma * lumaOp);
                px = rt::packBGRA(static_cast<std::uint8_t>(b),
                                  static_cast<std::uint8_t>(g),
                                  static_cast<std::uint8_t>(rCh),
                                  rt::unpackA(px));
            }
            if (applyTint) {
                px = rt::blendSrcOver(px, params.tintBGRA, params.tintMode);
            }
            row[x] = px;
        }
    }
}

void seedPatternSurface(std::uint32_t* buf, std::uint32_t w, std::uint32_t h, std::uint32_t pitch, int mode) noexcept {
    constexpr std::uint32_t kGuard = 0xDEADBEEFu;
    for (std::uint32_t y = 0u; y < h; ++y) {
        std::uint32_t* row = buf + static_cast<std::size_t>(y) * pitch;
        for (std::uint32_t x = 0u; x < w; ++x) {
            const std::uint8_t r = static_cast<std::uint8_t>((x * 37u + y * 17u) & 0xFFu);
            const std::uint8_t g = static_cast<std::uint8_t>((x * 13u + y * 53u + 7u) & 0xFFu);
            const std::uint8_t b = static_cast<std::uint8_t>((x * 71u + y * 29u + 19u) & 0xFFu);
            std::uint8_t a = 255u;
            if (mode == 1) {
                a = 0u; // Fully transparent destination
            } else if (mode == 2) {
                constexpr std::uint8_t kSemiAlphas[6] = { 1u, 63u, 127u, 128u, 191u, 254u };
                a = kSemiAlphas[(x + y * 3u) % 6u];
            } else if (mode == 3) {
                // Mixed 4-pixel-straddling alpha pattern exercising all 3 SSE2 straight branches
                constexpr std::uint8_t kMixAlphas[16] = {
                    255u, 255u, 255u, 255u, // full opaque quad
                      0u,   0u,   0u,   0u, // full transparent quad
                    255u, 255u, 255u, 254u, // 3 opaque + 1 semi-transparent
                      0u, 128u, 255u,   1u  // mixed quad
                };
                a = kMixAlphas[(x + y) & 15u];
            }
            row[x] = rt::packBGRA(b, g, r, a);
        }
        for (std::uint32_t x = w; x < pitch; ++x) {
            row[x] = kGuard;
        }
    }
}

int runParitySuite() noexcept {
    constexpr std::uint32_t kMaxH = 35u;
    constexpr std::uint32_t kMaxPitch = 73u;
    constexpr std::size_t kBufElems = static_cast<std::size_t>(kMaxH) * kMaxPitch;

    static std::uint32_t simdBuf[kBufElems];
    static std::uint32_t scalarBuf[kBufElems];
    static float simdDepth[kBufElems];
    static float scalarDepth[kBufElems];
    static std::uint32_t scratchA[kMaxPitch];
    static std::uint32_t scratchB[kMaxPitch];

    std::uint32_t masterCrc = 0xFFFFFFFFu;

    // ------------------------------------------------------------------------
    // 1. Surface32::clear parity across non-multiple-of-4 widths & padded pitch
    // ------------------------------------------------------------------------
    constexpr std::uint32_t kWidths[] = { 1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 13u, 15u, 16u, 17u, 31u, 33u, 63u, 65u };
    for (std::uint32_t w : kWidths) {
        const std::uint32_t h = 5u;
        const std::uint32_t pitch = w + 7u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        for (std::size_t i = 0u; i < elems; ++i) {
            simdBuf[i] = 0xCAFEBABEu;
            scalarBuf[i] = 0xCAFEBABEu;
        }
        rt::Surface32 sSimd{ simdBuf, w, h, pitch };
        rt::Surface32 sScalar{ scalarBuf, w, h, pitch };
        const std::uint32_t col = rt::packBGRA(0x33u, 0x77u, 0xBBu, 0xEEu);
        sSimd.clear(col);
        clearScalarRef(sScalar, col);

        const std::uint32_t cSimd = crc32Buffer(simdBuf, elems * sizeof(std::uint32_t));
        const std::uint32_t cScalar = crc32Buffer(scalarBuf, elems * sizeof(std::uint32_t));
        if (cSimd != cScalar || !buffersEqualU32(simdBuf, scalarBuf, elems)) {
            return 10;
        }
        masterCrc = crc32Update(masterCrc, &cSimd, sizeof(cSimd));
    }

    // ------------------------------------------------------------------------
    // 2. Surface32::fillRect parity (unaligned X, odd widths, clipped edges)
    // ------------------------------------------------------------------------
    {
        const std::uint32_t w = 37u, h = 19u, pitch = 43u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        seedPatternSurface(simdBuf, w, h, pitch, 0);
        seedPatternSurface(scalarBuf, w, h, pitch, 0);
        rt::Surface32 sSimd{ simdBuf, w, h, pitch };
        rt::Surface32 sScalar{ scalarBuf, w, h, pitch };

        const rt::RectI clipRect{ 3, 2, 29, 14 };
        struct Case { std::int32_t x, y, rw, rh; std::uint32_t c; bool useClip; };
        const Case cases[] = {
            {  0,  0,  1,  3, 0xFF112233u, false },
            {  1,  1,  7,  4, 0xFF445566u, false },
            {  2,  3, 13,  5, 0xFF778899u, false },
            {  3,  5, 19,  6, 0xFFAABBCCu, true  },
            { -5, -3, 22, 11, 0xFF123456u, false },
            { 25, 10, 30, 20, 0xFF654321u, true  },
            { 35, 17, 10, 10, 0xFFABCDEFu, false }
        };
        for (const auto& tc : cases) {
            const rt::RectI* clip = tc.useClip ? &clipRect : nullptr;
            sSimd.fillRect(tc.x, tc.y, tc.rw, tc.rh, tc.c, clip);
            fillRectScalarRef(sScalar, tc.x, tc.y, tc.rw, tc.rh, tc.c, clip);
            const std::uint32_t cSimd = crc32Buffer(simdBuf, elems * sizeof(std::uint32_t));
            const std::uint32_t cScalar = crc32Buffer(scalarBuf, elems * sizeof(std::uint32_t));
            if (cSimd != cScalar || !buffersEqualU32(simdBuf, scalarBuf, elems)) {
                return 20;
            }
            masterCrc = crc32Update(masterCrc, &cSimd, sizeof(cSimd));
        }
    }

    // ------------------------------------------------------------------------
    // 3. clearDepthBuffer parity (non-multiple-of-4 widths, padded pitch, -0.0f)
    // ------------------------------------------------------------------------
    {
        const float vals[] = { 0.0f, -0.0f, 0.5f, 1.0f, 0.1234567f, 1e-30f };
        for (std::uint32_t w : kWidths) {
            const std::uint32_t h = 4u;
            const std::uint32_t pitch = w + 5u;
            const std::size_t elems = static_cast<std::size_t>(h) * pitch;
            for (float v : vals) {
                for (std::size_t i = 0u; i < elems; ++i) {
                    simdDepth[i] = -999.0f;
                    scalarDepth[i] = -999.0f;
                }
                rt::clearDepthBuffer(simdDepth, w, h, pitch, v);
                clearDepthScalarRef(scalarDepth, w, h, pitch, v);
                const std::uint32_t cSimd = crc32Buffer(simdDepth, elems * sizeof(float));
                const std::uint32_t cScalar = crc32Buffer(scalarDepth, elems * sizeof(float));
                if (cSimd != cScalar || !buffersEqualF32Bits(simdDepth, scalarDepth, elems)) {
                    return 30;
                }
                masterCrc = crc32Update(masterCrc, &cSimd, sizeof(cSimd));
            }
        }
    }

    // ------------------------------------------------------------------------
    // 4. fillRectAlpha parity: Exhaustive alpha 0..255 (Straight & Premul)
    //    across opaque, transparent, semi-transparent, and mixed destinations,
    //    unaligned X offsets, non-multiple-of-4 widths, and clipped edges!
    // ------------------------------------------------------------------------
    {
        const std::uint32_t w = 29u, h = 7u, pitch = 35u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        rt::Surface32 sSimd{ simdBuf, w, h, pitch };
        rt::Surface32 sScalar{ scalarBuf, w, h, pitch };
        const rt::RectI clipRect{ 2, 1, 23, 5 };

        for (int dstMode = 0; dstMode < 4; ++dstMode) {
            for (std::uint32_t alpha = 0u; alpha <= 255u; ++alpha) {
                const std::uint8_t a8 = static_cast<std::uint8_t>(alpha);
                const std::uint8_t sR = static_cast<std::uint8_t>((alpha * 5u + 17u) & 0xFFu);
                const std::uint8_t sG = static_cast<std::uint8_t>((alpha * 11u + 91u) & 0xFFu);
                const std::uint8_t sB = static_cast<std::uint8_t>((alpha * 23u + 203u) & 0xFFu);
                const std::uint32_t srcStraight = rt::packBGRA(sB, sG, sR, a8);
                // Include saturating super-bright premultiplied values (RGB can exceed A)
                const std::uint32_t srcPremul = (alpha % 7u == 0u)
                    ? rt::packBGRA(250u, 200u, 180u, a8)
                    : rt::premultiplyBGRA(srcStraight);

                const std::int32_t ox = static_cast<std::int32_t>((alpha % 5u) - 1u); // -1, 0, 1, 2, 3
                const std::int32_t rw = static_cast<std::int32_t>(1u + (alpha % 29u)); // widths 1..29
                const rt::RectI* clip = ((alpha & 3u) == 3u) ? &clipRect : nullptr;

                // Straight mode
                seedPatternSurface(simdBuf, w, h, pitch, dstMode);
                seedPatternSurface(scalarBuf, w, h, pitch, dstMode);
                rt::fillRectAlpha(sSimd, ox, 0, rw, static_cast<std::int32_t>(h), srcStraight, rt::AlphaMode::Straight, clip);
                fillRectAlphaScalarRef(sScalar, ox, 0, rw, static_cast<std::int32_t>(h), srcStraight, rt::AlphaMode::Straight, clip);
                const std::uint32_t csSimd = crc32Buffer(simdBuf, elems * sizeof(std::uint32_t));
                const std::uint32_t csScalar = crc32Buffer(scalarBuf, elems * sizeof(std::uint32_t));
                if (csSimd != csScalar || !buffersEqualU32(simdBuf, scalarBuf, elems)) {
                    return 40;
                }
                masterCrc = crc32Update(masterCrc, &csSimd, sizeof(csSimd));

                // Premultiplied mode
                seedPatternSurface(simdBuf, w, h, pitch, dstMode);
                seedPatternSurface(scalarBuf, w, h, pitch, dstMode);
                rt::fillRectAlpha(sSimd, ox, 0, rw, static_cast<std::int32_t>(h), srcPremul, rt::AlphaMode::Premultiplied, clip);
                fillRectAlphaScalarRef(sScalar, ox, 0, rw, static_cast<std::int32_t>(h), srcPremul, rt::AlphaMode::Premultiplied, clip);
                const std::uint32_t cpSimd = crc32Buffer(simdBuf, elems * sizeof(std::uint32_t));
                const std::uint32_t cpScalar = crc32Buffer(scalarBuf, elems * sizeof(std::uint32_t));
                if (cpSimd != cpScalar || !buffersEqualU32(simdBuf, scalarBuf, elems)) {
                    return 41;
                }
                masterCrc = crc32Update(masterCrc, &cpSimd, sizeof(cpSimd));
            }
        }
    }

    // ------------------------------------------------------------------------
    // 5. applyMicaBackdropBlur parity (fast tint path !applyLuma && applyTint,
    //    Straight & Premultiplied, opaque & mixed alpha, clipped region, + luma)
    // ------------------------------------------------------------------------
    {
        const std::uint32_t w = 31u, h = 23u, pitch = 37u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        rt::Surface32 sSimd{ simdBuf, w, h, pitch };
        rt::Surface32 sScalar{ scalarBuf, w, h, pitch };

        struct MicaCase {
            rt::RectI region;
            rt::MicaBackdropParams params;
            int dstMode;
        };
        const MicaCase micaCases[] = {
            // Fast path: applyLuma == false && applyTint == true (Straight, opaque dst, unaligned non-mult-4)
            { { 3, 2, 23, 17 }, { 2u, 1u, rt::packBGRA(48u, 36u, 28u, 128u), 0u, rt::AlphaMode::Straight }, 0 },
            // Fast path: applyLuma == false && applyTint == true (Premultiplied, mixed alpha, clipped overhang)
            { { 5, 4, 40, 30 }, { 2u, 2u, rt::premultiplyBGRA(rt::packBGRA(200u, 100u, 50u, 173u)), 0u, rt::AlphaMode::Premultiplied }, 3 },
            // Fast path: blurPasses == 0, opaque tint (tintA == 255)
            { { 1, 1, 19, 13 }, { 0u, 0u, rt::packBGRA(10u, 20u, 30u, 255u), 0u, rt::AlphaMode::Straight }, 0 },
            // Fast path: additive emissive premultiplied tint (tintA == 0, RGB != 0)
            { { 2, 3, 21, 11 }, { 1u, 1u, rt::packBGRA(40u, 30u, 20u, 0u), 0u, rt::AlphaMode::Premultiplied }, 0 },
            // Full path: applyLuma == true && applyTint == true
            { { 0, 0, 31, 23 }, { 2u, 1u, rt::packBGRA(90u, 110u, 130u, 96u), 64u, rt::AlphaMode::Straight }, 0 }
        };

        for (const auto& mc : micaCases) {
            seedPatternSurface(simdBuf, w, h, pitch, mc.dstMode);
            seedPatternSurface(scalarBuf, w, h, pitch, mc.dstMode);
            rt::applyMicaBackdropBlur(sSimd, mc.region, mc.params, scratchA, kMaxPitch);
            applyMicaBackdropBlurScalarRef(sScalar, mc.region, mc.params, scratchB, kMaxPitch);

            const std::uint32_t cSimd = crc32Buffer(simdBuf, elems * sizeof(std::uint32_t));
            const std::uint32_t cScalar = crc32Buffer(scalarBuf, elems * sizeof(std::uint32_t));
            if (cSimd != cScalar || !buffersEqualU32(simdBuf, scalarBuf, elems)) {
                return 50;
            }
            masterCrc = crc32Update(masterCrc, &cSimd, sizeof(cSimd));
        }
    }

    const std::uint32_t finalCrc = crc32Finish(masterCrc);
    // Exact deterministic golden CRC32 across all SIMD/scalar operations (verified bit-exact
    // between SSE2 x86_64, PRISMX_RT_NO_SIMD scalar x86_64, and ARM64 scalar).
    constexpr std::uint32_t kExpectedGoldenCrc = 0x83D5E6D9u;
    if (finalCrc != kExpectedGoldenCrc) {
        return 60;
    }

    // ------------------------------------------------------------------------
    // 6. Exhaustive Mica Luminosity-Only & Fused Luminosity+Tint SSE2 Parity
    //    (all 256 luminosityOpacity & tintA levels, Straight & Premultiplied,
    //     all 4 dst alpha modes, non-mult-4 widths, unaligned X, clipped edges)
    // ------------------------------------------------------------------------
    {
        const std::uint32_t w = 29u, h = 7u, pitch = 35u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        rt::Surface32 sSimd{ simdBuf, w, h, pitch };
        rt::Surface32 sScalar{ scalarBuf, w, h, pitch };

        for (int dstMode = 0; dstMode < 4; ++dstMode) {
            for (std::uint32_t lvl = 0u; lvl <= 255u; ++lvl) {
                const std::uint8_t lumaOp = static_cast<std::uint8_t>(lvl);
                const std::uint8_t tintA  = static_cast<std::uint8_t>(255u - lvl);
                const std::uint8_t tR = static_cast<std::uint8_t>((lvl * 7u + 29u) & 0xFFu);
                const std::uint8_t tG = static_cast<std::uint8_t>((lvl * 13u + 83u) & 0xFFu);
                const std::uint8_t tB = static_cast<std::uint8_t>((lvl * 19u + 157u) & 0xFFu);

                const std::int32_t ox = static_cast<std::int32_t>((lvl % 6u) - 2u); // -2..3
                const std::int32_t oy = static_cast<std::int32_t>((lvl % 3u) - 1u); // -1..1
                const std::int32_t rw = static_cast<std::int32_t>(1u + (lvl % 31u)); // 1..31 (clipped overhang + non-mult-4)
                const std::int32_t rh = static_cast<std::int32_t>(1u + (lvl % 9u));
                const rt::RectI region{ ox, oy, rw, rh };

                // (a) applyLuma = true (when lvl > 0), applyTint = false
                {
                    const rt::MicaBackdropParams p{ 0u, 0u, rt::packBGRA(tB, tG, tR, 0u), lumaOp, rt::AlphaMode::Straight };
                    seedPatternSurface(simdBuf, w, h, pitch, dstMode);
                    seedPatternSurface(scalarBuf, w, h, pitch, dstMode);
                    rt::applyMicaBackdropBlur(sSimd, region, p, scratchA, kMaxPitch);
                    applyMicaBackdropBlurScalarRef(sScalar, region, p, scratchB, kMaxPitch);
                    if (!buffersEqualU32(simdBuf, scalarBuf, elems)) {
                        return 70;
                    }
                }

                // (b) applyLuma + applyTint (Straight)
                {
                    const rt::MicaBackdropParams p{ 0u, 0u, rt::packBGRA(tB, tG, tR, tintA), lumaOp, rt::AlphaMode::Straight };
                    seedPatternSurface(simdBuf, w, h, pitch, dstMode);
                    seedPatternSurface(scalarBuf, w, h, pitch, dstMode);
                    rt::applyMicaBackdropBlur(sSimd, region, p, scratchA, kMaxPitch);
                    applyMicaBackdropBlurScalarRef(sScalar, region, p, scratchB, kMaxPitch);
                    if (!buffersEqualU32(simdBuf, scalarBuf, elems)) {
                        return 71;
                    }
                }

                // (c) applyLuma + applyTint (Premultiplied, including saturating RGB > A and emissive A == 0)
                {
                    const std::uint32_t premulTint = (lvl % 9u == 0u)
                        ? rt::packBGRA(240u, 190u, 160u, tintA)
                        : rt::premultiplyBGRA(rt::packBGRA(tB, tG, tR, tintA));
                    const rt::MicaBackdropParams p{ 0u, 0u, premulTint, lumaOp, rt::AlphaMode::Premultiplied };
                    seedPatternSurface(simdBuf, w, h, pitch, dstMode);
                    seedPatternSurface(scalarBuf, w, h, pitch, dstMode);
                    rt::applyMicaBackdropBlur(sSimd, region, p, scratchA, kMaxPitch);
                    applyMicaBackdropBlurScalarRef(sScalar, region, p, scratchB, kMaxPitch);
                    if (!buffersEqualU32(simdBuf, scalarBuf, elems)) {
                        return 72;
                    }
                }
            }
        }
    }
    return 0;
}

} // namespace

int main() {
    return runParitySuite();
}
