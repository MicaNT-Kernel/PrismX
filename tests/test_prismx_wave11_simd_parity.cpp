// ============================================================================
// PrismX Wave-11: Bit-Exact SSE2 SIMD vs Scalar Parity Verification Suite
//
// Zero-STL, zero-heap freestanding C++23 verification of Wave-11 SSE2 kernels:
//   1. blitRgba32:
//      - Bit-exact SSE2 vs scalar parity across odd widths (1, 3, 5, 7, 13, 63, 129)
//      - Straight & Premultiplied alpha (incl. saturating premul RGB > A, A == 0)
//      - Opacity scaling (0, 1, 17, 64, 127, 128, 191, 254, 255)
//      - All 4 dst & src alpha layouts (opaque, transparent, semi, mixed quads)
//      - Padded stride & guard sentinels, negative/OOB/zero-size/INT32_MIN/MAX clip
//      - Overlapping self-blits (all shift deltas dx in -5..+5, dy in -3..+3)
//        verified bit-for-bit against non-overlapping snapshot reference
//   2. blurRectBox:
//      - Bit-exact SSE2 (Granlund-Montgomery 16-bit) vs 32-bit scalar parity
//      - Odd widths (1, 3, 5, 7, 13, 63, 129) & odd/even heights (1, 2, 3, 5, 7, 11)
//      - Radii across 0, 1, 2, 3, 7, 15, 31, 63, 100, 101..127 edge cases, 128, 130
//      - Multi-pass (1, 2, 3), with & without scratch buffer, extreme clip rects
//      - Uniform-color invariance & guard sentinels
//   3. fillRoundedRectAlpha & drawRoundedRect:
//      - Bit-exact SSE2 interior span acceleration vs pure scalar SDF parity
//      - Odd widths (1, 3, 5, 7, 13, 63, 129), corner radii incl. negative/0/NaN/Inf
//      - Straight & Premultiplied, opaque & semi-transparent fill/border
//      - Extreme clipping (negative/OOB/zero/INT32_MIN/INT32_MAX), 4-way symmetry
//
// Dependencies: ONLY "prismx/prismx_rt.hpp" (zero STL, zero heap).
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

constexpr std::uint32_t kGuardSentinel = 0xDEADBEEFu;
constexpr std::int32_t  kI32Min = (-2147483647 - 1);
constexpr std::int32_t  kI32Max = 2147483647;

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

[[nodiscard]] std::uint32_t crc32Buffer(const void* data, std::size_t bytes) noexcept {
    return ~crc32Update(0xFFFFFFFFu, data, bytes);
}

[[nodiscard]] bool buffersEqualU32(const std::uint32_t* a, const std::uint32_t* b, std::size_t count) noexcept {
    for (std::size_t i = 0u; i < count; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

void fillSentinel(std::uint32_t* buf, std::size_t count) noexcept {
    for (std::size_t i = 0u; i < count; ++i) {
        buf[i] = kGuardSentinel;
    }
}

void seedPatternSurface(
    std::uint32_t* buf,
    std::uint32_t w,
    std::uint32_t h,
    std::uint32_t pitch,
    int alphaModePattern,
    std::uint32_t salt,
    bool premulEncode = false) noexcept {
    for (std::uint32_t y = 0u; y < h; ++y) {
        std::uint32_t* row = buf + static_cast<std::size_t>(y) * pitch;
        for (std::uint32_t x = 0u; x < w; ++x) {
            const std::uint8_t r = static_cast<std::uint8_t>((x * 37u + y * 17u + salt * 11u) & 0xFFu);
            const std::uint8_t g = static_cast<std::uint8_t>((x * 13u + y * 53u + salt * 29u + 7u) & 0xFFu);
            const std::uint8_t b = static_cast<std::uint8_t>((x * 71u + y * 29u + salt * 43u + 19u) & 0xFFu);
            std::uint8_t a = 255u;
            if (alphaModePattern == 1) {
                a = 0u;
            } else if (alphaModePattern == 2) {
                constexpr std::uint8_t kSemi[6] = { 1u, 63u, 127u, 128u, 191u, 254u };
                a = kSemi[(x + y * 3u + salt) % 6u];
            } else if (alphaModePattern == 3) {
                constexpr std::uint8_t kMix[16] = {
                    255u, 255u, 255u, 255u,
                      0u,   0u,   0u,   0u,
                    255u, 255u, 255u, 254u,
                      0u, 128u, 255u,   1u
                };
                a = kMix[(x + y + salt) & 15u];
            }
            std::uint32_t px = rt::packBGRA(b, g, r, a);
            if (premulEncode) {
                // Deliberately include saturating super-bright premultiplied pixels (RGB > A)
                // and additive emissive pixels (A == 0, RGB != 0) every 9th pixel.
                if (((x + y * 5u + salt) % 9u) != 0u) {
                    px = rt::premultiplyBGRA(px);
                }
            }
            row[x] = px;
        }
        for (std::uint32_t x = w; x < pitch; ++x) {
            row[x] = kGuardSentinel;
        }
    }
}

// ============================================================================
// Pure Scalar Reference Implementations (independent of PRISMX_RT_HAS_SSE2)
// ============================================================================

void blitRgba32ScalarRef(
    const rt::Surface32& dst,
    std::int32_t dstX,
    std::int32_t dstY,
    const rt::Surface32& src,
    const rt::RectI* srcRect,
    const rt::RectI* dstClip,
    std::uint8_t opacity,
    rt::AlphaMode mode) noexcept {
    if (!dst.isValid() || !src.isValid() || opacity == 0u) return;
    const rt::RectI rawSr = (srcRect != nullptr) ? *srcRect : src.bounds();
    if (rawSr.isEmpty()) return;
    if (dstClip != nullptr && dstClip->isEmpty()) return;

    const std::int64_t sx64 = rawSr.x, sy64 = rawSr.y, sw64 = rawSr.w, sh64 = rawSr.h;
    const std::int64_t dx64 = dstX, dy64 = dstY;
    std::int64_t uMin = 0, vMin = 0, uMax = sw64, vMax = sh64;
    if (-sx64 > uMin) uMin = -sx64;
    if (-dx64 > uMin) uMin = -dx64;
    if (-sy64 > vMin) vMin = -sy64;
    if (-dy64 > vMin) vMin = -dy64;
    if (static_cast<std::int64_t>(src.width) - sx64 < uMax) uMax = static_cast<std::int64_t>(src.width) - sx64;
    if (static_cast<std::int64_t>(dst.width) - dx64 < uMax) uMax = static_cast<std::int64_t>(dst.width) - dx64;
    if (static_cast<std::int64_t>(src.height) - sy64 < vMax) vMax = static_cast<std::int64_t>(src.height) - sy64;
    if (static_cast<std::int64_t>(dst.height) - dy64 < vMax) vMax = static_cast<std::int64_t>(dst.height) - dy64;
    if (dstClip != nullptr) {
        const std::int64_t cU0 = static_cast<std::int64_t>(dstClip->x) - dx64;
        const std::int64_t cV0 = static_cast<std::int64_t>(dstClip->y) - dy64;
        const std::int64_t cU1 = dstClip->right64() - dx64;
        const std::int64_t cV1 = dstClip->bottom64() - dy64;
        if (cU0 > uMin) uMin = cU0;
        if (cV0 > vMin) vMin = cV0;
        if (cU1 < uMax) uMax = cU1;
        if (cV1 < vMax) vMax = cV1;
    }
    if (uMin >= uMax || vMin >= vMax) return;

    const std::uint32_t sx0 = static_cast<std::uint32_t>(sx64 + uMin);
    const std::uint32_t sy0 = static_cast<std::uint32_t>(sy64 + vMin);
    const std::uint32_t dx0 = static_cast<std::uint32_t>(dx64 + uMin);
    const std::uint32_t dy0 = static_cast<std::uint32_t>(dy64 + vMin);
    const std::uint32_t copyW = static_cast<std::uint32_t>(uMax - uMin);
    const std::uint32_t copyH = static_cast<std::uint32_t>(vMax - vMin);

    const std::size_t srcStart = reinterpret_cast<std::size_t>(src.rowPtr(sy0) + sx0);
    const std::size_t srcEnd   = reinterpret_cast<std::size_t>(src.rowPtr(sy0 + copyH - 1u) + sx0 + copyW);
    const std::size_t dstStart = reinterpret_cast<std::size_t>(dst.rowPtr(dy0) + dx0);
    const bool revRows = (dstStart > srcStart) && (dstStart < srcEnd);
    const std::size_t rowBytes = static_cast<std::size_t>(copyW) * sizeof(std::uint32_t);

    auto doRow = [&](std::uint32_t r) noexcept {
        const std::uint32_t* sRow = src.rowPtr(sy0 + r) + sx0;
        std::uint32_t* dRow = dst.rowPtr(dy0 + r) + dx0;
        const std::size_t sA = reinterpret_cast<std::size_t>(sRow);
        const std::size_t dA = reinterpret_cast<std::size_t>(dRow);
        const bool revCols = (dA > sA) && (dA < sA + rowBytes);
        if (mode == rt::AlphaMode::Premultiplied) {
            rt::detail::scalar::blitRowPremul(dRow, sRow, copyW, opacity, revCols);
        } else {
            rt::detail::scalar::blitRowStraight(dRow, sRow, copyW, opacity, revCols);
        }
    };
    if (!revRows) {
        for (std::uint32_t r = 0u; r < copyH; ++r) doRow(r);
    } else {
        for (std::uint32_t r = copyH; r-- > 0u;) doRow(r);
    }
}

void blurRectBoxScalarRef(
    const rt::Surface32& surface,
    const rt::RectI& region,
    std::uint32_t radius,
    std::uint32_t passes,
    std::uint32_t* scratch) noexcept {
    if (!surface.isValid() || radius == 0u || passes == 0u) return;
    const rt::RectI r = region.intersect(surface.bounds());
    if (r.isEmpty()) return;
    const std::uint32_t x0 = static_cast<std::uint32_t>(r.x);
    const std::uint32_t y0 = static_cast<std::uint32_t>(r.y);
    const std::uint32_t rw = static_cast<std::uint32_t>(r.w);
    const std::uint32_t rh = static_cast<std::uint32_t>(r.h);
    const std::uint32_t clampedRadius = rt::math::minU32(radius, 65535u);
    for (std::uint32_t pass = 0u; pass < passes; ++pass) {
        for (std::uint32_t y = 0u; y < rh; ++y) {
            rt::detail::boxBlurLineWithScratch(surface.rowPtr(y0 + y) + x0, 1u, rw, clampedRadius, scratch);
        }
        for (std::uint32_t x = 0u; x < rw; ++x) {
            rt::detail::boxBlurLineWithScratch(surface.rowPtr(y0) + (x0 + x), surface.pitchPixels, rh, clampedRadius, scratch);
        }
    }
}

void drawRoundedRectScalarRef(
    const rt::Surface32& dst,
    std::int32_t x, std::int32_t y, std::int32_t w, std::int32_t h,
    float cornerRadius,
    std::uint32_t fillBGRA,
    std::uint32_t borderBGRA,
    float borderWidth,
    rt::AlphaMode mode,
    const rt::RectI* clip) noexcept {
    if (!dst.isValid() || w <= 0 || h <= 0) return;
    if (clip != nullptr && clip->isEmpty()) return;

    const bool hasFill = (rt::unpackA(fillBGRA) > 0u) || (mode == rt::AlphaMode::Premultiplied && fillBGRA != 0u);
    const bool hasBorder = (borderWidth > 0.0f) &&
        ((rt::unpackA(borderBGRA) > 0u) || (mode == rt::AlphaMode::Premultiplied && borderBGRA != 0u));
    if (!hasFill && !hasBorder) return;

    const std::int64_t bx0 = static_cast<std::int64_t>(x) - 1;
    const std::int64_t by0 = static_cast<std::int64_t>(y) - 1;
    const std::int64_t bx1 = static_cast<std::int64_t>(x) + static_cast<std::int64_t>(w) + 1;
    const std::int64_t by1 = static_cast<std::int64_t>(y) + static_cast<std::int64_t>(h) + 1;
    const std::int64_t cx0 = (clip != nullptr) ? static_cast<std::int64_t>(clip->x) : 0;
    const std::int64_t cy0 = (clip != nullptr) ? static_cast<std::int64_t>(clip->y) : 0;
    const std::int64_t cx1 = (clip != nullptr) ? clip->right64() : static_cast<std::int64_t>(dst.width);
    const std::int64_t cy1 = (clip != nullptr) ? clip->bottom64() : static_cast<std::int64_t>(dst.height);

    std::int64_t minX = bx0; if (minX < 0) minX = 0; if (minX < cx0) minX = cx0;
    std::int64_t minY = by0; if (minY < 0) minY = 0; if (minY < cy0) minY = cy0;
    std::int64_t maxX = bx1; if (maxX > static_cast<std::int64_t>(dst.width)) maxX = static_cast<std::int64_t>(dst.width); if (maxX > cx1) maxX = cx1;
    std::int64_t maxY = by1; if (maxY > static_cast<std::int64_t>(dst.height)) maxY = static_cast<std::int64_t>(dst.height); if (maxY > cy1) maxY = cy1;
    if (minX >= maxX || minY >= maxY) return;

    const float hx = static_cast<float>(w) * 0.5f;
    const float hy = static_cast<float>(h) * 0.5f;
    const float centerX = static_cast<float>(x) + hx;
    const float centerY = static_cast<float>(y) + hy;
    const float r = rt::math::clampf(cornerRadius, 0.0f, rt::math::minf(hx, hy));
    const float bw = hasBorder ? rt::math::clampf(borderWidth, 0.0f, rt::math::minf(hx, hy)) : 0.0f;
    const float innerHx = hx - r;
    const float innerHy = hy - r;

    float fillPB = 0.0f, fillPG = 0.0f, fillPR = 0.0f, fillPA = 0.0f;
    float bordPB = 0.0f, bordPG = 0.0f, bordPR = 0.0f, bordPA = 0.0f;
    if (hasFill) rt::detail::decodeToPremulFloats(fillBGRA, mode, fillPB, fillPG, fillPR, fillPA);
    if (hasBorder) rt::detail::decodeToPremulFloats(borderBGRA, mode, bordPB, bordPG, bordPR, bordPA);

    for (std::int64_t py = minY; py < maxY; ++py) {
        std::uint32_t* row = dst.rowPtr(static_cast<std::uint32_t>(py));
        const float dy = rt::math::absf((static_cast<float>(py) + 0.5f) - centerY) - innerHy;
        const float my = rt::math::maxf(dy, 0.0f);
        const float my2 = my * my;
        for (std::int64_t px = minX; px < maxX; ++px) {
            const float dx = rt::math::absf((static_cast<float>(px) + 0.5f) - centerX) - innerHx;
            const float mx = rt::math::maxf(dx, 0.0f);
            const float sd = rt::math::sqrtf(mx * mx + my2) + rt::math::minf(rt::math::maxf(dx, dy), 0.0f) - r;
            const float outerCov = rt::math::clampf(0.5f - sd, 0.0f, 1.0f);
            if (outerCov <= 0.0f) continue;
            const float fillCov = hasBorder ? rt::math::clampf(0.5f - (sd + bw), 0.0f, 1.0f) : outerCov;
            const float borderCov = hasBorder ? rt::math::maxf(0.0f, outerCov - fillCov) : 0.0f;
            std::uint32_t& dstPx = row[static_cast<std::size_t>(px)];
            if (fillCov >= 1.0f && borderCov <= 0.0f) {
                if (hasFill) dstPx = rt::blendSrcOver(dstPx, fillBGRA, mode);
            } else if (borderCov >= 1.0f && fillCov <= 0.0f) {
                if (hasBorder) dstPx = rt::blendSrcOver(dstPx, borderBGRA, mode);
            } else {
                const float pb = fillPB * fillCov + bordPB * borderCov;
                const float pg = fillPG * fillCov + bordPG * borderCov;
                const float pr = fillPR * fillCov + bordPR * borderCov;
                const float pa = fillPA * fillCov + bordPA * borderCov;
                dstPx = rt::detail::blendPremulFloatsOverDst(dstPx, pb, pg, pr, pa, mode);
            }
        }
    }
}

// ============================================================================
// Static Zero-Heap Working Buffers (max 145 pitch * 41 rows = ~23 KB each)
// ============================================================================
constexpr std::uint32_t kBufMaxH     = 41u;
constexpr std::uint32_t kBufMaxPitch = 145u;
constexpr std::size_t   kBufElems    = static_cast<std::size_t>(kBufMaxH) * kBufMaxPitch;

std::uint32_t gSimdBuf[kBufElems];
std::uint32_t gScalarBuf[kBufElems];
std::uint32_t gSrcBuf[kBufElems];
std::uint32_t gSnapBuf[kBufElems];
std::uint32_t gScratchA[kBufMaxPitch];
std::uint32_t gScratchB[kBufMaxPitch];

int verifyBlitOddWidthsAndModes() noexcept {
    constexpr std::uint32_t kOddWidths[] = { 1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 13u, 15u, 16u, 17u, 31u, 63u, 64u, 65u, 129u };
    constexpr std::uint8_t  kOpacities[] = { 0u, 1u, 17u, 64u, 127u, 128u, 191u, 254u, 255u };

    for (std::size_t wi = 0u; wi < sizeof(kOddWidths) / sizeof(kOddWidths[0]); ++wi) {
        const std::uint32_t w = kOddWidths[wi];
        const std::uint32_t h = (wi % 3u == 0u) ? 5u : 3u;
        const std::uint32_t pitch = w + 7u;
        const std::size_t activeElems = static_cast<std::size_t>(h + 2u) * pitch; // +2 guard rows

        for (int dstMode = 0; dstMode < 4; ++dstMode) {
            const int srcMode = (dstMode + static_cast<int>(wi)) & 3;
            const std::uint8_t op = kOpacities[(wi * 3u + static_cast<std::size_t>(dstMode)) % (sizeof(kOpacities) / sizeof(kOpacities[0]))];

            // Straight & Premultiplied
            for (int m = 0; m < 2; ++m) {
                const rt::AlphaMode mode = (m == 0) ? rt::AlphaMode::Straight : rt::AlphaMode::Premultiplied;
                fillSentinel(gSimdBuf, activeElems);
                fillSentinel(gScalarBuf, activeElems);
                fillSentinel(gSrcBuf, activeElems);

                // Leave row 0 and row (h+1) as pure guard rows!
                std::uint32_t* simdBase   = gSimdBuf + pitch;
                std::uint32_t* scalarBase = gScalarBuf + pitch;
                std::uint32_t* srcBase    = gSrcBuf + pitch;

                seedPatternSurface(simdBase, w, h, pitch, dstMode, static_cast<std::uint32_t>(wi * 13u + 1u), false);
                seedPatternSurface(scalarBase, w, h, pitch, dstMode, static_cast<std::uint32_t>(wi * 13u + 1u), false);
                seedPatternSurface(srcBase, w, h, pitch, srcMode, static_cast<std::uint32_t>(wi * 29u + 7u), mode == rt::AlphaMode::Premultiplied);

                rt::Surface32 sSimd{ simdBase, w, h, pitch };
                rt::Surface32 sScalar{ scalarBase, w, h, pitch };
                rt::Surface32 sSrc{ srcBase, w, h, pitch };

                rt::blitRgba32(sSimd, 0, 0, sSrc, nullptr, nullptr, op, mode);
                blitRgba32ScalarRef(sScalar, 0, 0, sSrc, nullptr, nullptr, op, mode);

                if (!buffersEqualU32(gSimdBuf, gScalarBuf, activeElems) ||
                    crc32Buffer(gSimdBuf, activeElems * sizeof(std::uint32_t)) !=
                    crc32Buffer(gScalarBuf, activeElems * sizeof(std::uint32_t))) {
                    return 10 + m;
                }

                // Verify top & bottom guard rows completely untouched
                for (std::uint32_t x = 0u; x < pitch; ++x) {
                    if (gSimdBuf[x] != kGuardSentinel || gSimdBuf[static_cast<std::size_t>(h + 1u) * pitch + x] != kGuardSentinel) {
                        return 12;
                    }
                }
            }
        }
    }

    // Exhaustive opacity 0..255 on mixed-alpha quads (odd width 29) for both Straight & Premul
    {
        const std::uint32_t w = 29u, h = 5u, pitch = 37u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        rt::Surface32 sSimd{ gSimdBuf, w, h, pitch };
        rt::Surface32 sScalar{ gScalarBuf, w, h, pitch };
        rt::Surface32 sSrc{ gSrcBuf, w, h, pitch };
        for (std::uint32_t op = 0u; op <= 255u; ++op) {
            const std::uint8_t op8 = static_cast<std::uint8_t>(op);
            for (int m = 0; m < 2; ++m) {
                const rt::AlphaMode mode = (m == 0) ? rt::AlphaMode::Straight : rt::AlphaMode::Premultiplied;
                seedPatternSurface(gSimdBuf, w, h, pitch, static_cast<int>(op & 3u), op + 3u, false);
                seedPatternSurface(gScalarBuf, w, h, pitch, static_cast<int>(op & 3u), op + 3u, false);
                seedPatternSurface(gSrcBuf, w, h, pitch, 3, op * 5u + 11u, mode == rt::AlphaMode::Premultiplied);

                rt::blitRgba32(sSimd, static_cast<std::int32_t>((op % 5u) - 1u), 0, sSrc, nullptr, nullptr, op8, mode);
                blitRgba32ScalarRef(sScalar, static_cast<std::int32_t>((op % 5u) - 1u), 0, sSrc, nullptr, nullptr, op8, mode);
                if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
                    return 13 + m;
                }
            }
        }
    }

    return 0;
}

int verifyBlitExtremeClipping() noexcept {
    const std::uint32_t w = 31u, h = 17u, pitch = 37u;
    const std::size_t elems = static_cast<std::size_t>(h + 2u) * pitch;
    std::uint32_t* simdBase   = gSimdBuf + pitch;
    std::uint32_t* scalarBase = gScalarBuf + pitch;
    std::uint32_t* srcBase    = gSrcBuf + pitch;

    rt::Surface32 sSimd{ simdBase, w, h, pitch };
    rt::Surface32 sScalar{ scalarBase, w, h, pitch };
    rt::Surface32 sSrc{ srcBase, 23u, 13u, pitch };

    struct ClipCase {
        std::int32_t dstX, dstY;
        bool useSrcRect; rt::RectI srcRect;
        bool useDstClip; rt::RectI dstClip;
        std::uint8_t opacity;
        rt::AlphaMode mode;
    };

    const ClipCase cases[] = {
        // Negative dst coords with partial overlap
        { -7, -5, false, {}, false, {}, 255u, rt::AlphaMode::Straight },
        // Negative srcRect coords with partial overlap
        { 3, 2, true, { -4, -3, 19, 11 }, false, {}, 200u, rt::AlphaMode::Premultiplied },
        // Overhanging srcRect & overhanging dstClip
        { 15, 9, true, { 5, 4, 50, 40 }, true, { 12, 8, 100, 100 }, 173u, rt::AlphaMode::Straight },
        // Zero-width / zero-height / negative-size srcRect & dstClip
        { 0, 0, true, { 0, 0, 0, 10 }, false, {}, 255u, rt::AlphaMode::Straight },
        { 0, 0, true, { 0, 0, 10, -5 }, false, {}, 255u, rt::AlphaMode::Straight },
        { 0, 0, false, {}, true, { 5, 5, 0, 5 }, 255u, rt::AlphaMode::Premultiplied },
        { 0, 0, false, {}, true, { 5, 5, -10, -10 }, 255u, rt::AlphaMode::Premultiplied },
        // Completely out-of-bounds positive & negative
        { 1000, 1000, false, {}, false, {}, 255u, rt::AlphaMode::Straight },
        { -1000, -1000, false, {}, false, {}, 255u, rt::AlphaMode::Straight },
        // INT32_MIN / INT32_MAX overflow traps!
        { kI32Min, kI32Min, false, {}, false, {}, 255u, rt::AlphaMode::Straight },
        { kI32Max, kI32Max, false, {}, false, {}, 255u, rt::AlphaMode::Premultiplied },
        { kI32Min, 0, true, { kI32Min, 0, kI32Max, 13 }, true, { kI32Min, kI32Min, kI32Max, kI32Max }, 255u, rt::AlphaMode::Straight },
        { -100, -100, true, { -100, -100, kI32Max, kI32Max }, true, { 3, 2, 19, 11 }, 190u, rt::AlphaMode::Straight },
        { 5, 5, true, { 1, 1, kI32Max, kI32Max }, true, { -50, -50, kI32Max, kI32Max }, 255u, rt::AlphaMode::Premultiplied },
        { kI32Max - 3, kI32Max - 2, true, { 0, 0, 23, 13 }, true, { 0, 0, 31, 17 }, 255u, rt::AlphaMode::Straight },
        { 2, 3, true, { kI32Max - 2, kI32Max - 2, 10, 10 }, false, {}, 255u, rt::AlphaMode::Straight },
        // Disjoint dstClip
        { 2, 2, false, {}, true, { 28, 15, 10, 10 }, 255u, rt::AlphaMode::Straight },
        // Tight 1-pixel & 3-pixel clipped slits
        { 0, 0, false, {}, true, { 7, 4, 1, 9 }, 128u, rt::AlphaMode::Straight },
        { 1, 1, false, {}, true, { 6, 3, 3, 7 }, 128u, rt::AlphaMode::Premultiplied }
    };

    for (std::size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const auto& tc = cases[i];
        fillSentinel(gSimdBuf, elems);
        fillSentinel(gScalarBuf, elems);
        fillSentinel(gSrcBuf, elems);
        seedPatternSurface(simdBase, w, h, pitch, 3, static_cast<std::uint32_t>(i + 1u), false);
        seedPatternSurface(scalarBase, w, h, pitch, 3, static_cast<std::uint32_t>(i + 1u), false);
        seedPatternSurface(srcBase, 23u, 13u, pitch, 3, static_cast<std::uint32_t>(i * 7u + 3u), tc.mode == rt::AlphaMode::Premultiplied);

        const rt::RectI* sr = tc.useSrcRect ? &tc.srcRect : nullptr;
        const rt::RectI* dc = tc.useDstClip ? &tc.dstClip : nullptr;
        rt::blitRgba32(sSimd, tc.dstX, tc.dstY, sSrc, sr, dc, tc.opacity, tc.mode);
        blitRgba32ScalarRef(sScalar, tc.dstX, tc.dstY, sSrc, sr, dc, tc.opacity, tc.mode);

        if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
            return 20;
        }
    }

    // Invalid / zero-dim / null surfaces must safely no-op
    rt::Surface32 invalidNull{ nullptr, 16u, 16u, 16u };
    rt::Surface32 invalidZero{ simdBase, 0u, 16u, 16u };
    rt::Surface32 invalidPitch{ simdBase, 16u, 16u, 8u };
    rt::blitRgba32(invalidNull, 0, 0, sSrc);
    rt::blitRgba32(sSimd, 0, 0, invalidNull);
    rt::blitRgba32(invalidZero, 0, 0, sSrc);
    rt::blitRgba32(invalidPitch, 0, 0, sSrc);
    return 0;
}

int verifyBlitOverlappingSelfBlit() noexcept {
    const std::uint32_t w = 37u, h = 19u, pitch = 43u;
    const std::size_t elems = static_cast<std::size_t>(h) * pitch;
    const rt::RectI srcRect{ 10, 5, 17, 11 };

    constexpr std::uint8_t kOps[] = { 255u, 173u };
    for (int m = 0; m < 2; ++m) {
        const rt::AlphaMode mode = (m == 0) ? rt::AlphaMode::Straight : rt::AlphaMode::Premultiplied;
        for (std::uint8_t op : kOps) {
            for (std::int32_t dy = -3; dy <= 3; ++dy) {
                for (std::int32_t dx = -5; dx <= 5; ++dx) {
                    const std::uint32_t salt = static_cast<std::uint32_t>((dy + 7) * 31 + (dx + 9) + m * 101);
                    seedPatternSurface(gSimdBuf, w, h, pitch, 3, salt, mode == rt::AlphaMode::Premultiplied);
                    for (std::size_t i = 0u; i < elems; ++i) {
                        gScalarBuf[i] = gSimdBuf[i];
                        gSnapBuf[i]   = gSimdBuf[i];
                    }

                    rt::Surface32 sSimd{ gSimdBuf, w, h, pitch };
                    rt::Surface32 sScalar{ gScalarBuf, w, h, pitch };
                    rt::Surface32 sSnap{ gSnapBuf, w, h, pitch };

                    // Self-overlapping blit in-place on sSimd (SSE2 when available)
                    rt::blitRgba32(sSimd, srcRect.x + dx, srcRect.y + dy, sSimd, &srcRect, nullptr, op, mode);
                    // Non-overlapping snapshot reference using pure scalar
                    blitRgba32ScalarRef(sScalar, srcRect.x + dx, srcRect.y + dy, sSnap, &srcRect, nullptr, op, mode);

                    if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
                        return 30 + m;
                    }
                }
            }
        }
    }
    return 0;
}

int verifyBlurRectBoxParity() noexcept {
    constexpr std::uint32_t kWidths[]  = { 1u, 3u, 5u, 7u, 13u, 63u, 129u };
    constexpr std::uint32_t kHeights[] = { 1u, 2u, 3u, 5u, 7u, 11u };
    constexpr std::uint32_t kRadii[]   = { 0u, 1u, 2u, 3u, 7u, 15u, 31u, 63u, 100u, 101u, 102u, 103u, 110u, 126u, 127u, 128u, 130u };

    // 1. Odd widths x odd/even heights x radii including Granlund-Montgomery 101..127 & 128 transition
    for (std::size_t wi = 0u; wi < sizeof(kWidths) / sizeof(kWidths[0]); ++wi) {
        const std::uint32_t w = kWidths[wi];
        const std::uint32_t h = kHeights[wi % (sizeof(kHeights) / sizeof(kHeights[0]))];
        const std::uint32_t pitch = w + 7u;
        const std::size_t elems = static_cast<std::size_t>(h + 2u) * pitch;

        for (std::size_t ri = 0u; ri < sizeof(kRadii) / sizeof(kRadii[0]); ++ri) {
            const std::uint32_t radius = kRadii[ri];
            const std::uint32_t passes = (ri % 3u) + 1u;

            fillSentinel(gSimdBuf, elems);
            fillSentinel(gScalarBuf, elems);
            std::uint32_t* simdBase   = gSimdBuf + pitch;
            std::uint32_t* scalarBase = gScalarBuf + pitch;

            seedPatternSurface(simdBase, w, h, pitch, 3, static_cast<std::uint32_t>(wi * 17u + ri * 5u), false);
            seedPatternSurface(scalarBase, w, h, pitch, 3, static_cast<std::uint32_t>(wi * 17u + ri * 5u), false);

            rt::Surface32 sSimd{ simdBase, w, h, pitch };
            rt::Surface32 sScalar{ scalarBase, w, h, pitch };

            // Alternate calling with scratch buffer vs null scratch buffer
            std::uint32_t* scratchPtr = ((ri & 1u) == 0u) ? gScratchA : nullptr;
            const std::size_t scratchCap = ((ri & 1u) == 0u) ? kBufMaxPitch : 0u;

            // Note: for radius > 128 with nullptr scratch, scalar in-place ring clamps radius to 128,
            // so pass scratch when radius > 128 to compare exact radius against full-scratch scalar ref.
            if (radius > 128u) {
                scratchPtr = gScratchA;
                rt::blurRectBox(sSimd, sSimd.bounds(), radius, passes, scratchPtr, kBufMaxPitch);
            } else {
                rt::blurRectBox(sSimd, sSimd.bounds(), radius, passes, scratchPtr, scratchCap);
            }
            blurRectBoxScalarRef(sScalar, sScalar.bounds(), radius, passes, gScratchB);

            if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
                return 40;
            }
            // Verify guard rows untouched
            for (std::uint32_t x = 0u; x < pitch; ++x) {
                if (gSimdBuf[x] != kGuardSentinel || gSimdBuf[static_cast<std::size_t>(h + 1u) * pitch + x] != kGuardSentinel) {
                    return 41;
                }
            }
        }
    }

    // 2. Sub-region clipped blur & extreme INT32_MIN / INT32_MAX / negative / empty regions
    {
        const std::uint32_t w = 33u, h = 19u, pitch = 41u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        rt::Surface32 sSimd{ gSimdBuf, w, h, pitch };
        rt::Surface32 sScalar{ gScalarBuf, w, h, pitch };

        const rt::RectI regions[] = {
            {  3,  2, 19, 13 },
            { -5, -4, 17, 11 },
            { 20, 10, 50, 40 },
            {  0,  0,  0, 10 },
            {  5,  5, -3, -3 },
            { kI32Min, kI32Min, 100, 100 },
            { kI32Max, kI32Max, 100, 100 },
            { -10, -10, kI32Max, kI32Max },
            { kI32Min, 2, kI32Max, 5 }
        };
        for (std::size_t i = 0u; i < sizeof(regions) / sizeof(regions[0]); ++i) {
            seedPatternSurface(gSimdBuf, w, h, pitch, 2, static_cast<std::uint32_t>(i * 19u + 3u), false);
            seedPatternSurface(gScalarBuf, w, h, pitch, 2, static_cast<std::uint32_t>(i * 19u + 3u), false);
            rt::blurRectBox(sSimd, regions[i], 5u, 2u, gScratchA, kBufMaxPitch);
            blurRectBoxScalarRef(sScalar, regions[i], 5u, 2u, gScratchB);
            if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
                return 42;
            }
        }
    }

    // 3. Constant-color invariance across all radii 1..127 (verifies rounding + GM division bias!)
    {
        const std::uint32_t w = 13u, h = 9u, pitch = 17u;
        rt::Surface32 s{ gSimdBuf, w, h, pitch };
        const std::uint32_t col = rt::packBGRA(0xABu, 0xCDu, 0xEFu, 0x7Fu);
        for (std::uint32_t r = 1u; r <= 127u; ++r) {
            s.clear(col);
            rt::blurRectBox(s, s.bounds(), r, 1u);
            for (std::uint32_t y = 0u; y < h; ++y) {
                for (std::uint32_t x = 0u; x < w; ++x) {
                    if (s.getPixel(x, y) != col) {
                        return 43;
                    }
                }
            }
        }
    }

    return 0;
}

int verifyRoundedRectParity() noexcept {
    constexpr std::uint32_t kWidths[] = { 1u, 3u, 5u, 7u, 13u, 63u, 129u };
    const float kNaN = rt::math::bitCastF32(0x7FC00000u);
    const float kInf = rt::math::bitCastF32(0x7F800000u);
    const float kRadii[] = { -5.0f, 0.0f, 0.5f, 2.0f, 7.5f, 32.0f, 999.0f, kNaN, kInf, -kInf };

    // 1. Odd widths, heights, radii, Straight & Premultiplied, opaque & semi-transparent, fill & border
    for (std::size_t wi = 0u; wi < sizeof(kWidths) / sizeof(kWidths[0]); ++wi) {
        const std::uint32_t w = kWidths[wi];
        const std::uint32_t h = (wi < 3u) ? 7u : 25u;
        const std::uint32_t pitch = w + 7u;
        const std::size_t elems = static_cast<std::size_t>(h + 2u) * pitch;
        std::uint32_t* simdBase   = gSimdBuf + pitch;
        std::uint32_t* scalarBase = gScalarBuf + pitch;

        rt::Surface32 sSimd{ simdBase, w, h, pitch };
        rt::Surface32 sScalar{ scalarBase, w, h, pitch };

        for (std::size_t ri = 0u; ri < sizeof(kRadii) / sizeof(kRadii[0]); ++ri) {
            const float rad = kRadii[ri];
            const std::uint8_t fillA = (ri % 4u == 0u) ? 255u : ((ri % 4u == 1u) ? 128u : ((ri % 4u == 2u) ? 64u : 0u));
            const rt::AlphaMode mode = ((ri & 1u) == 0u) ? rt::AlphaMode::Straight : rt::AlphaMode::Premultiplied;
            const std::uint32_t rawFill = rt::packBGRA(210u, 130u, 55u, fillA);
            const std::uint32_t fillCol = (mode == rt::AlphaMode::Premultiplied) ? rt::premultiplyBGRA(rawFill) : rawFill;
            const std::uint32_t rawBord = rt::packBGRA(250u, 240u, 230u, 192u);
            const std::uint32_t bordCol = (mode == rt::AlphaMode::Premultiplied) ? rt::premultiplyBGRA(rawBord) : rawBord;

            // (a) fillRoundedRectAlpha
            fillSentinel(gSimdBuf, elems);
            fillSentinel(gScalarBuf, elems);
            seedPatternSurface(simdBase, w, h, pitch, 3, static_cast<std::uint32_t>(wi * 11u + ri), false);
            seedPatternSurface(scalarBase, w, h, pitch, 3, static_cast<std::uint32_t>(wi * 11u + ri), false);

            rt::fillRoundedRectAlpha(sSimd, 1, 1, static_cast<std::int32_t>(w) - 1, static_cast<std::int32_t>(h) - 2, rad, fillCol, mode, nullptr);
            drawRoundedRectScalarRef(sScalar, 1, 1, static_cast<std::int32_t>(w) - 1, static_cast<std::int32_t>(h) - 2, rad, fillCol, 0u, 0.0f, mode, nullptr);
            if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
                return 50;
            }

            // (b) drawRoundedRect with anti-aliased border
            fillSentinel(gSimdBuf, elems);
            fillSentinel(gScalarBuf, elems);
            seedPatternSurface(simdBase, w, h, pitch, 3, static_cast<std::uint32_t>(wi * 23u + ri + 5u), false);
            seedPatternSurface(scalarBase, w, h, pitch, 3, static_cast<std::uint32_t>(wi * 23u + ri + 5u), false);

            rt::drawRoundedRect(sSimd, -2, -1, static_cast<std::int32_t>(w) + 3, static_cast<std::int32_t>(h) + 2, rad, fillCol, bordCol, 2.0f, mode, nullptr);
            drawRoundedRectScalarRef(sScalar, -2, -1, static_cast<std::int32_t>(w) + 3, static_cast<std::int32_t>(h) + 2, rad, fillCol, bordCol, 2.0f, mode, nullptr);
            if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
                return 51;
            }
        }
    }

    // 2. Extreme clipping rects (INT32_MIN, INT32_MAX, zero/negative size, disjoint)
    {
        const std::uint32_t w = 31u, h = 23u, pitch = 37u;
        const std::size_t elems = static_cast<std::size_t>(h) * pitch;
        rt::Surface32 sSimd{ gSimdBuf, w, h, pitch };
        rt::Surface32 sScalar{ gScalarBuf, w, h, pitch };
        const std::uint32_t col = rt::packBGRA(220u, 110u, 40u, 160u);

        struct RCase { std::int32_t x, y, rw, rh; bool useClip; rt::RectI clip; };
        const RCase cases[] = {
            {  3,  2, 21, 15, true,  {  5,  4, 13,  9 } },
            { -5, -3, 25, 19, true,  {  0,  0, 15, 12 } },
            {  0,  0,  0, 10, false, {} },
            {  0,  0, 10, -5, false, {} },
            {  2,  2, 20, 15, true,  {  5,  5,  0,  5 } },
            {  2,  2, 20, 15, true,  {  5,  5, -8, -8 } },
            { kI32Min, kI32Min, 50, 50, false, {} },
            { kI32Max, kI32Max, 50, 50, false, {} },
            { -10, -10, kI32Max, kI32Max, true, { 4, 3, 19, 13 } },
            { 2, 2, 25, 19, true, { kI32Min, kI32Min, kI32Max, kI32Max } },
            { 2, 2, 25, 19, true, { kI32Max - 2, kI32Max - 2, 10, 10 } }
        };
        for (std::size_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            const auto& tc = cases[i];
            seedPatternSurface(gSimdBuf, w, h, pitch, 3, static_cast<std::uint32_t>(i * 7u + 9u), false);
            seedPatternSurface(gScalarBuf, w, h, pitch, 3, static_cast<std::uint32_t>(i * 7u + 9u), false);
            const rt::RectI* cl = tc.useClip ? &tc.clip : nullptr;
            rt::fillRoundedRectAlpha(sSimd, tc.x, tc.y, tc.rw, tc.rh, 5.0f, col, rt::AlphaMode::Straight, cl);
            drawRoundedRectScalarRef(sScalar, tc.x, tc.y, tc.rw, tc.rh, 5.0f, col, 0u, 0.0f, rt::AlphaMode::Straight, cl);
            if (!buffersEqualU32(gSimdBuf, gScalarBuf, elems)) {
                return 52;
            }
        }
    }

    // 3. 4-way mirror symmetry invariant on centered rounded rect
    {
        const std::uint32_t w = 32u, h = 32u, pitch = 32u;
        rt::Surface32 s{ gSimdBuf, w, h, pitch };
        s.clear(rt::packBGRA(20u, 30u, 40u, 255u));
        rt::fillRoundedRectAlpha(s, 4, 4, 24, 24, 6.5f, rt::packBGRA(240u, 140u, 60u, 180u));
        for (std::uint32_t y = 0u; y < h; ++y) {
            for (std::uint32_t x = 0u; x < w; ++x) {
                const std::uint32_t p = s.getPixel(x, y);
                if (p != s.getPixel(w - 1u - x, y) ||
                    p != s.getPixel(x, h - 1u - y) ||
                    p != s.getPixel(w - 1u - x, h - 1u - y)) {
                    return 53;
                }
            }
        }
    }

    return 0;
}

int runWave11SimdParitySuite() noexcept {
    int rc = verifyBlitOddWidthsAndModes();
    if (rc != 0) return rc;
    rc = verifyBlitExtremeClipping();
    if (rc != 0) return rc;
    rc = verifyBlitOverlappingSelfBlit();
    if (rc != 0) return rc;
    rc = verifyBlurRectBoxParity();
    if (rc != 0) return rc;
    rc = verifyRoundedRectParity();
    if (rc != 0) return rc;
    return 0;
}

} // namespace

int main() {
    return runWave11SimdParitySuite();
}
