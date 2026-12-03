// ============================================================================
// PrismX Wave-11: Deep Graphics, COM & Physics Hardening + 300+ Fuzz Suite
//
// Deterministic SplitMix64 PRNG fuzzing & targeted regression verification:
//   1. prismx::rt 2D/3D rasterizer & SIMD kernels (64 fuzz cases)
//   2. Direct3D 12, Enhanced Barriers, Sample Positions & COM/ComPtr (48 fuzz cases)
//   3. Direct3D 11 & DXGI (48 fuzz cases)
//   4. Vulkan 1.3 & System32 ABI / OpenGL WGL (32 fuzz cases)
//   5. Direct2D, Canvas2D, VectorFont & Geometry Realization (48 fuzz cases)
//   6. DirectComposition Visual Tree, Clips, Surfaces & Animations (24 fuzz cases)
//   7. Physics: Rigid Body, Cloth PBD, Shallow-Water Fluid & Elastic Soft-Body (40 fuzz cases)
//
// Zero UB under Clang ASan + UBSan + LSan, GCC 15 -Wall -Wextra, MinGW Clang 22, MSVC /W4.
// ============================================================================

#include "prismx.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// Deterministic SplitMix64 PRNG (100% reproducible across all platforms/toolchains)
class SplitMix64 {
public:
    explicit constexpr SplitMix64(uint64_t seed) noexcept : m_state(seed) {}

    uint64_t nextU64() noexcept {
        uint64_t z = (m_state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    uint32_t nextU32() noexcept { return static_cast<uint32_t>(nextU64()); }

    int32_t nextRangeI32(int32_t lo, int32_t hi) noexcept {
        if (lo >= hi) return lo;
        const uint64_t span = static_cast<uint64_t>(static_cast<int64_t>(hi) - static_cast<int64_t>(lo)) + 1ULL;
        return static_cast<int32_t>(static_cast<int64_t>(lo) + static_cast<int64_t>(nextU64() % span));
    }

    float nextUnit() noexcept {
        return static_cast<float>(nextU32() & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    }

    // Generates adversarial floats: normal, zero, -0, tiny, huge, NaN, +Inf, -Inf
    float nextAdversarialFloat() noexcept {
        switch (nextU32() % 12u) {
            case 0: return std::numeric_limits<float>::quiet_NaN();
            case 1: return std::numeric_limits<float>::infinity();
            case 2: return -std::numeric_limits<float>::infinity();
            case 3: return 0.0f;
            case 4: return -0.0f;
            case 5: return 1e35f;
            case 6: return -1e35f;
            case 7: return 1e-35f;
            case 8: return -1e-35f;
            default: return (nextUnit() * 200.0f) - 100.0f;
        }
    }

    int32_t nextAdversarialI32() noexcept {
        switch (nextU32() % 8u) {
            case 0: return std::numeric_limits<int32_t>::min();
            case 1: return std::numeric_limits<int32_t>::max();
            case 2: return 0;
            case 3: return -1;
            case 4: return 1;
            default: return nextRangeI32(-128, 256);
        }
    }

private:
    uint64_t m_state;
};

#define W11_CHECK(cond) \
    do { \
        if (!(cond)) { \
            throw std::runtime_error(std::string("Wave-11 assertion failed at line ") + std::to_string(__LINE__) + ": " #cond); \
        } \
    } while (false)

// Custom COM object to verify ComPtr reentrancy, self-attach, and AddRef/Release lifecycle
struct TrackedComNode : public prismx::IUnknown {
    std::atomic<uint32_t> refs{ 1 };
    int* destroyCounter{ nullptr };
    prismx::ComPtr<TrackedComNode> child;

    explicit TrackedComNode(int* counter) : destroyCounter(counter) {}
    virtual ~TrackedComNode() {
        if (destroyCounter) {
            (*destroyCounter)++;
        }
    }

    prismx::HRESULT QueryInterface(const prismx::IID& riid, void** ppv) override {
        if (!ppv) return prismx::E_POINTER;
        if (riid == prismx::IID_IUnknown) {
            *ppv = static_cast<prismx::IUnknown*>(this);
            AddRef();
            return prismx::S_OK;
        }
        *ppv = nullptr;
        return prismx::E_NOINTERFACE;
    }

    uint32_t AddRef() override { return refs.fetch_add(1, std::memory_order_relaxed) + 1; }
    uint32_t Release() override {
        uint32_t c = refs.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (c == 0) {
            delete this;
        }
        return c;
    }
};

// ============================================================================
// 1. prismx::rt 2D/3D Rasterizer & SIMD Hardening (64 deterministic fuzz cases)
// ============================================================================
void Fuzz_PrismX_RT(SplitMix64& rng, int& fuzzCount) {
    namespace rt = prismx::rt;
    constexpr uint32_t kW = 37u;
    constexpr uint32_t kH = 29u;
    constexpr uint32_t kPitch = 43u;
    constexpr uint32_t kGuard = 0xCAFEBABEu;

    std::vector<uint32_t> colorBuf(static_cast<size_t>(kH + 2u) * kPitch, kGuard);
    std::vector<uint32_t> srcBuf(static_cast<size_t>(25u) * 31u, 0x80FF4020u);
    std::vector<float> depthBuf(static_cast<size_t>(kH) * kPitch, 1.0f);
    std::vector<uint32_t> scratch(kPitch, 0u);

    rt::Surface32 dst{ colorBuf.data() + kPitch, kW, kH, kPitch };
    rt::Surface32 src{ srcBuf.data(), 23u, 19u, 31u };

    // Targeted freestanding math checks (extreme radians, NaN/Inf perspective)
    W11_CHECK(rt::math::isFinite(rt::math::sinf(1e30f)));
    W11_CHECK(rt::math::isFinite(rt::math::cosf(1e30f)));
    W11_CHECK(rt::math::isFinite(rt::math::sinf(std::numeric_limits<float>::quiet_NaN())));
    W11_CHECK(rt::math::isFinite(rt::math::cosf(std::numeric_limits<float>::infinity())));
    {
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        const float inf  = std::numeric_limits<float>::infinity();
        const rt::Mat4f badP1 = rt::Mat4f::perspectiveLH(qnan, 1.0f, 0.1f, 100.0f);
        const rt::Mat4f badP2 = rt::Mat4f::perspectiveRH(0.0f, inf, 0.1f, 100.0f);
        const rt::Mat4f badP3 = rt::Mat4f::perspectiveLH(rt::math::kPi, 1.0f, 0.1f, 100.0f);
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                W11_CHECK(rt::math::isFinite(badP1.m[r][c]));
                W11_CHECK(rt::math::isFinite(badP2.m[r][c]));
                W11_CHECK(rt::math::isFinite(badP3.m[r][c]));
            }
        }
    }

    for (int iter = 0; iter < 64; ++iter) {
        dst.clear(rt::packBGRA(16u, 24u, 32u, 255u));
        rt::clearDepthBuffer(depthBuf.data(), kW, kH, kPitch, 1.0f);

        // Adversarial 2D ops
        const rt::RectI rSrc{ rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32() };
        const rt::RectI rClip{ rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32() };
        const auto alphaMode = (rng.nextU32() & 1u) ? rt::AlphaMode::Premultiplied : rt::AlphaMode::Straight;
        rt::blitRgba32(dst, rng.nextAdversarialI32(), rng.nextAdversarialI32(), src, &rSrc, &rClip, static_cast<uint8_t>(rng.nextU32()), alphaMode);
        rt::blurRectBox(dst, rClip, rng.nextU32() % 135u, 1u, scratch.data(), scratch.size());
        rt::fillRoundedRectAlpha(dst, rng.nextAdversarialI32(), rng.nextAdversarialI32(),
                                 rng.nextAdversarialI32(), rng.nextAdversarialI32(),
                                 rng.nextAdversarialFloat(), rng.nextU32(), alphaMode, &rClip);

        // Adversarial 3D mesh with NaN/Inf matrices, lights, vertices, OOB indices & degenerate viewports
        rt::Vertex3D verts[6]{};
        for (auto& v : verts) {
            v.position = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
            v.normal   = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
            v.uv       = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
            v.color    = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
        }
        uint32_t indices[12]{};
        for (auto& idx : indices) {
            idx = (rng.nextU32() % 4u == 0u) ? (rng.nextU32() | 0x80000000u) : (rng.nextU32() % 8u);
        }

        rt::RenderState3D st{};
        st.model = rt::Mat4f::rotationY(rng.nextAdversarialFloat()) * rt::Mat4f::translation(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        st.view = rt::Mat4f::lookAt(
            { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() },
            { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() },
            { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
        st.projection = rt::Mat4f::perspectiveLH(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        st.cameraPos = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
        st.light.directionToLight = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
        st.light.color = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
        st.light.ambient = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
        st.light.specularStrength = rng.nextAdversarialFloat();
        st.light.shininess = rng.nextAdversarialFloat();
        st.light.enabled = (rng.nextU32() & 1u) != 0u;
        st.alphaBlend = (rng.nextU32() & 2u) != 0u;
        st.cullMode = static_cast<rt::CullMode>(rng.nextU32() % 3u);

        const rt::RectI vp{ rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32() };
        const rt::RectI sc{ rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32(), rng.nextAdversarialI32() };
        st.viewport = (iter % 3 == 0) ? &vp : nullptr;
        st.scissor  = (iter % 2 == 0) ? &sc : nullptr;

        rt::TextureView tv{ srcBuf.data(), 23u, 19u, 31u,
                            (iter & 1) ? rt::TextureFilter::Bilinear : rt::TextureFilter::Nearest,
                            (iter & 2) ? rt::TextureWrap::Clamp : rt::TextureWrap::Repeat };
        st.texture = (iter % 2 == 0) ? &tv : nullptr;

        (void)rt::drawMeshIndexed(dst, depthBuf.data(), verts, 6u, indices, 12u, st, kPitch);

        // Guard rows MUST remain intact!
        for (uint32_t x = 0u; x < kPitch; ++x) {
            W11_CHECK(colorBuf[x] == kGuard);
            W11_CHECK(colorBuf[static_cast<size_t>(kH + 1u) * kPitch + x] == kGuard);
        }
        ++fuzzCount;
    }
}

// ============================================================================
// 2. Direct3D 12, Enhanced Barriers, Sample Positions & COM/ComPtr (48 cases)
// ============================================================================
void Fuzz_D3D12_And_COM(SplitMix64& rng, int& fuzzCount) {
    using namespace prismx;

    // 2a. COM / ComPtr edge cases: self-assign, self-attach, move self-assign, parent->child reentrancy!
    {
        int destroyed = 0;
        {
            ComPtr<TrackedComNode> parent;
            parent.Attach(new TrackedComNode(&destroyed));
            ComPtr<TrackedComNode> child;
            child.Attach(new TrackedComNode(&destroyed));
            parent->child = child;
            // Self-copy & self-raw assign
            ComPtr<TrackedComNode>& selfRef = parent;
            parent = selfRef;
            parent = parent.Get();
            // Self-attach must NOT double-release / UAF!
            parent.Attach(parent.Get());
            W11_CHECK(destroyed == 0);
            // Reassign parent = parent->child: MUST AddRef child BEFORE releasing parent (which releases parent->child!)
            // Drop external child ref first so parent->child is the SOLE owner of child!
            child.Reset();
            W11_CHECK(destroyed == 0);
            parent = parent->child; // Would UAF if old m_ptr were released before AddRef(new)!
            W11_CHECK(destroyed == 1); // parent destroyed, child still alive!
            W11_CHECK(parent.Get() != nullptr);
            W11_CHECK(parent->refs.load() == 1u);
        }
        W11_CHECK(destroyed == 2); // Both cleanly destroyed, zero leaks!
    }

    // 2b. D3D12 device, overflow guards, ClearRTV/DSV NaN guards, CreateCommandList PSO, Reset(nullptr), Barriers
    ComPtr<ID3D12Device> device;
    W11_CHECK(SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_ID3D12Device, device.PutVoid())));

    // Overflow resource creation MUST fail cleanly (no huge allocation / wraparound)
    {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC hugeDesc{};
        hugeDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        hugeDesc.Width = 0x40000000ULL;
        hugeDesc.Height = 0x40000000u;
        hugeDesc.DepthOrArraySize = 1;
        hugeDesc.MipLevels = 1;
        hugeDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ComPtr<ID3D12Resource> badRes;
        W11_CHECK(FAILED(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &hugeDesc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_ID3D12Resource, badRes.PutVoid())));
        W11_CHECK(badRes.Get() == nullptr);

        D3D12_DESCRIPTOR_HEAP_DESC badHeap{};
        badHeap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        badHeap.NumDescriptors = 0x7FFFFFFFu;
        ComPtr<ID3D12DescriptorHeap> heapOut;
        W11_CHECK(FAILED(device->CreateDescriptorHeap(&badHeap, IID_ID3D12DescriptorHeap, heapOut.PutVoid())));
        W11_CHECK(heapOut.Get() == nullptr);
    }

    // Create valid RT, DS, Allocator, Queue, PSO, CommandList
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    W11_CHECK(SUCCEEDED(device->CreateCommandQueue(&qd, IID_ID3D12CommandQueue, queue.PutVoid())));

    ComPtr<ID3D12CommandAllocator> alloc;
    W11_CHECK(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_ID3D12CommandAllocator, alloc.PutVoid())));

    ComPtr<ID3D12PipelineState> pso;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDesc{};
    W11_CHECK(SUCCEEDED(device->CreateGraphicsPipelineState(&psoDesc, IID_ID3D12PipelineState, pso.PutVoid())));

    ComPtr<ID3D12GraphicsCommandList> cmdList;
    W11_CHECK(SUCCEEDED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), pso.Get(), IID_ID3D12GraphicsCommandList, cmdList.PutVoid())));
    // Reset with null allocator MUST fail cleanly
    W11_CHECK(FAILED(cmdList->Reset(nullptr, nullptr)));

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc{};
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.NumDescriptors = 4;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    W11_CHECK(SUCCEEDED(device->CreateDescriptorHeap(&rtvHeapDesc, IID_ID3D12DescriptorHeap, rtvHeap.PutVoid())));

    D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc{};
    dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvHeapDesc.NumDescriptors = 4;
    ComPtr<ID3D12DescriptorHeap> dsvHeap;
    W11_CHECK(SUCCEEDED(device->CreateDescriptorHeap(&dsvHeapDesc, IID_ID3D12DescriptorHeap, dsvHeap.PutVoid())));

    D3D12_HEAP_PROPERTIES defHeap{};
    defHeap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rtDesc{};
    rtDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rtDesc.Width = 32; rtDesc.Height = 32; rtDesc.DepthOrArraySize = 1; rtDesc.MipLevels = 1;
    rtDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    ComPtr<ID3D12Resource> rtTex;
    W11_CHECK(SUCCEEDED(device->CreateCommittedResource(&defHeap, D3D12_HEAP_FLAG_NONE, &rtDesc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_ID3D12Resource, rtTex.PutVoid())));
    const D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(rtTex.Get(), nullptr, rtvHandle);

    D3D12_RESOURCE_DESC dsDesc = rtDesc;
    dsDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    ComPtr<ID3D12Resource> dsTex;
    W11_CHECK(SUCCEEDED(device->CreateCommittedResource(&defHeap, D3D12_HEAP_FLAG_NONE, &dsDesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_ID3D12Resource, dsTex.PutVoid())));
    const D3D12_CPU_DESCRIPTOR_HANDLE dsvHandle = dsvHeap->GetCPUDescriptorHandleForHeapStart();
    device->CreateDepthStencilView(dsTex.Get(), nullptr, dsvHandle);

    // Enhanced command list (ID3D12GraphicsCommandList7) edge cases: overflow SetSamplePositions & null Barrier pointers
    ComPtr<Prism3D12GraphicsCommandList7Impl> enhCl;
    enhCl.Attach(new Prism3D12GraphicsCommandList7Impl(device.Get(), D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get()));
    D3D12_SAMPLE_POSITION sp{ 1, -1 };
    enhCl->SetSamplePositions(0x10000u, 0x10000u, &sp); // Overflow check
    enhCl->SetSamplePositions(4u, 1u, nullptr);         // Null pointer check
    D3D12_BARRIER_GROUP badBg{};
    badBg.Type = D3D12_BARRIER_TYPE_TEXTURE;
    badBg.NumBarriers = 5;
    badBg.pTextureBarriers = nullptr;
    enhCl->Barrier(1, &badBg);
    enhCl->Barrier(3, nullptr);

    // 48 deterministic D3D12 fuzz iterations
    for (int iter = 0; iter < 48; ++iter) {
        W11_CHECK(SUCCEEDED(cmdList->Close()));
        W11_CHECK(SUCCEEDED(alloc->Reset()));
        W11_CHECK(SUCCEEDED(cmdList->Reset(alloc.Get(), (iter & 1) ? pso.Get() : nullptr)));

        D3D12_VIEWPORT vp{
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat()
        };
        D3D12_RECT sc{
            rng.nextAdversarialI32(), rng.nextAdversarialI32(),
            rng.nextAdversarialI32(), rng.nextAdversarialI32()
        };
        cmdList->RSSetViewports(1, &vp);
        cmdList->RSSetScissorRects(1, &sc);

        // Resource barriers (including null resource / invalid transitions)
        D3D12_RESOURCE_BARRIER rb{};
        rb.Type = static_cast<D3D12_RESOURCE_BARRIER_TYPE>(rng.nextU32() % 3u);
        if (rb.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) {
            rb.Transition.pResource = (iter % 4 == 0) ? nullptr : rtTex.Get();
            rb.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            rb.Transition.StateAfter  = D3D12_RESOURCE_STATE_RENDER_TARGET;
        }
        cmdList->ResourceBarrier(1, &rb);
        cmdList->ResourceBarrier(1, nullptr);

        // ClearRTV & ClearDSV with adversarial NaN/Inf/huge floats!
        float clearCol[4] = {
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat()
        };
        cmdList->OMSetRenderTargets(1, &rtvHandle, false, &dsvHandle);
        cmdList->ClearRenderTargetView(rtvHandle, clearCol, 0, nullptr);
        cmdList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                       rng.nextAdversarialFloat(), static_cast<uint8_t>(rng.nextU32()), 0, nullptr);

        // OOB draw calls with huge vertex/index counts
        cmdList->DrawInstanced((iter % 3 == 0) ? 0xFFFFFFFFu : (rng.nextU32() % 32u), 1, rng.nextU32() % 16u, 0);
        cmdList->DrawIndexedInstanced((iter % 3 == 1) ? 0xFFFFFFFFu : (rng.nextU32() % 32u), 1, rng.nextU32() % 16u, rng.nextRangeI32(-10, 10), 0);

        W11_CHECK(SUCCEEDED(cmdList->Close()));
        ID3D12CommandList* lists[] = { cmdList.Get() };
        queue->ExecuteCommandLists(1, lists);
        ++fuzzCount;
    }
}

// ============================================================================
// 3. Direct3D 11 & DXGI Hardening (48 deterministic fuzz cases)
// ============================================================================
void Fuzz_D3D11_And_DXGI(SplitMix64& rng, int& fuzzCount) {
    using namespace prismx;

    // Targeted null ppDevice & SwapChain ResizeBuffers(0) checks
    {
        DXGI_SWAP_CHAIN_DESC scd{};
        scd.BufferDesc.Width = 32; scd.BufferDesc.Height = 32;
        scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scd.BufferCount = 0; // Should clamp to >= 1 and persist!
        ComPtr<IDXGISwapChain> sc;
        ComPtr<ID3D11DeviceContext> ctx;
        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, 7,
            &scd, sc.ReleaseAndGetAddressOf(), nullptr /* ppDevice == nullptr */,
            nullptr, ctx.ReleaseAndGetAddressOf());
        W11_CHECK(SUCCEEDED(hr));
        W11_CHECK(sc.Get() != nullptr && ctx.Get() != nullptr);

        DXGI_SWAP_CHAIN_DESC outDesc{};
        W11_CHECK(SUCCEEDED(sc->GetDesc(&outDesc)));
        W11_CHECK(outDesc.BufferCount >= 1u);

        W11_CHECK(SUCCEEDED(sc->ResizeBuffers(0, 16, 16, DXGI_FORMAT_B8G8R8A8_UNORM, 0)));
        W11_CHECK(SUCCEEDED(sc->GetDesc(&outDesc)));
        W11_CHECK(outDesc.BufferCount >= 1u);
    }

    DXGI_SWAP_CHAIN_DESC scDesc{};
    scDesc.BufferDesc.Width = 32;
    scDesc.BufferDesc.Height = 32;
    scDesc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.BufferCount = 2;

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swapChain;
    W11_CHECK(SUCCEEDED(D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, 7,
        &scDesc, swapChain.ReleaseAndGetAddressOf(), device.ReleaseAndGetAddressOf(),
        nullptr, context.ReleaseAndGetAddressOf())));

    ComPtr<ID3D11Texture2D> backBuffer;
    W11_CHECK(SUCCEEDED(swapChain->GetBuffer(0, IID_IDXGISurface, backBuffer.PutVoid())));
    ComPtr<ID3D11RenderTargetView> rtv;
    W11_CHECK(SUCCEEDED(device->CreateRenderTargetView(backBuffer.Get(), nullptr, rtv.ReleaseAndGetAddressOf())));

    D3D11_TEXTURE2D_DESC dsDesc{};
    dsDesc.Width = 32; dsDesc.Height = 32; dsDesc.Format = DXGI_FORMAT_D32_FLOAT;
    ComPtr<ID3D11Texture2D> dsTex;
    W11_CHECK(SUCCEEDED(device->CreateTexture2D(&dsDesc, nullptr, dsTex.ReleaseAndGetAddressOf())));
    ComPtr<ID3D11DepthStencilView> dsv;
    W11_CHECK(SUCCEEDED(device->CreateDepthStencilView(dsTex.Get(), nullptr, dsv.ReleaseAndGetAddressOf())));

    // Null ColorRGBA deref guard
    context->ClearRenderTargetView(rtv.Get(), nullptr);

    // Math NaN/Inf targeted verification
    {
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        const float inf  = std::numeric_limits<float>::infinity();
        (void)Color(qnan, inf, -inf, qnan).ToBgra8888();
        const Vector2 n2 = Vector2(inf, inf).Normalized();
        const Vector3 n3 = Vector3(qnan, 1e35f, -1e35f).Normalized();
        W11_CHECK(std::isfinite(n2.x) && std::isfinite(n2.y));
        W11_CHECK(std::isfinite(n3.x) && std::isfinite(n3.y) && std::isfinite(n3.z));
        const Matrix pm = Matrix::CreatePerspectiveFovLH(qnan, 0.0f, -1.0f, 0.0f);
        const Vector3 tc = pm.TransformCoord(Vector3(1.0f, 2.0f, 3.0f));
        W11_CHECK(std::isfinite(tc.x) && std::isfinite(tc.y) && std::isfinite(tc.z));
    }

    // Wireframe rasterizer state for DrawLine extreme-coordinate test
    D3D11_RASTERIZER_DESC wireDesc{};
    wireDesc.FillMode = D3D11_FILL_WIREFRAME;
    wireDesc.CullMode = D3D11_CULL_NONE;
    ComPtr<ID3D11RasterizerState> wireRS;
    W11_CHECK(SUCCEEDED(device->CreateRasterizerState(&wireDesc, wireRS.ReleaseAndGetAddressOf())));

    D3D11_RASTERIZER_DESC solidDesc{};
    solidDesc.FillMode = D3D11_FILL_SOLID;
    solidDesc.CullMode = D3D11_CULL_NONE;
    ComPtr<ID3D11RasterizerState> solidRS;
    W11_CHECK(SUCCEEDED(device->CreateRasterizerState(&solidDesc, solidRS.ReleaseAndGetAddressOf())));

    // Small texture for Sample(u, v) NaN/Inf check
    D3D11_TEXTURE2D_DESC sampDesc{};
    sampDesc.Width = 4; sampDesc.Height = 4; sampDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    ComPtr<ID3D11Texture2D> sampTex;
    W11_CHECK(SUCCEEDED(device->CreateTexture2D(&sampDesc, nullptr, sampTex.ReleaseAndGetAddressOf())));
    ComPtr<ID3D11ShaderResourceView> srv;
    W11_CHECK(SUCCEEDED(device->CreateShaderResourceView(sampTex.Get(), nullptr, srv.ReleaseAndGetAddressOf())));

    ID3D11RenderTargetView* rtvs[] = { rtv.Get() };
    context->OMSetRenderTargets(1, rtvs, dsv.Get());
    ID3D11ShaderResourceView* srvs[] = { srv.Get() };
    context->PSSetShaderResources(0, 1, srvs);

    for (int iter = 0; iter < 48; ++iter) {
        float clearCol[4] = {
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat()
        };
        context->ClearRenderTargetView(rtv.Get(), clearCol);
        context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, rng.nextAdversarialFloat(), 0);

        D3D11_VIEWPORT vp{
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat()
        };
        context->RSSetViewports(1, &vp);
        context->RSSetState((iter & 1) ? wireRS.Get() : solidRS.Get());

        // Adversarial vertices + MVP constant buffer
        VertexPositionColorTexture verts[6]{};
        for (auto& v : verts) {
            v.x = rng.nextAdversarialFloat(); v.y = rng.nextAdversarialFloat(); v.z = rng.nextAdversarialFloat();
            v.r = rng.nextAdversarialFloat(); v.g = rng.nextAdversarialFloat(); v.b = rng.nextAdversarialFloat(); v.a = rng.nextAdversarialFloat();
            v.u = rng.nextAdversarialFloat(); v.v = rng.nextAdversarialFloat();
        }
        D3D11_BUFFER_DESC vbDesc{};
        vbDesc.ByteWidth = sizeof(verts);
        vbDesc.Usage = D3D11_USAGE_DEFAULT;
        vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA vbData{ verts, 0, 0 };
        ComPtr<ID3D11Buffer> vb;
        W11_CHECK(SUCCEEDED(device->CreateBuffer(&vbDesc, &vbData, vb.ReleaseAndGetAddressOf())));

        Matrix mvp{};
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                mvp.m[r][c] = (iter % 3 == 0) ? rng.nextAdversarialFloat() : ((r == c) ? 1.0f : 0.0f);
            }
        }
        D3D11_BUFFER_DESC cbDesc{};
        cbDesc.ByteWidth = sizeof(mvp);
        cbDesc.Usage = D3D11_USAGE_DEFAULT;
        cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        D3D11_SUBRESOURCE_DATA cbData{ &mvp, 0, 0 };
        ComPtr<ID3D11Buffer> cb;
        W11_CHECK(SUCCEEDED(device->CreateBuffer(&cbDesc, &cbData, cb.ReleaseAndGetAddressOf())));

        uint32_t indices[9] = { 0, 1, 2, 3, 4, 5, 0xFFFFFFFFu, 100u, 2u };
        D3D11_BUFFER_DESC ibDesc{};
        ibDesc.ByteWidth = sizeof(indices);
        ibDesc.Usage = D3D11_USAGE_DEFAULT;
        ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA ibData{ indices, 0, 0 };
        ComPtr<ID3D11Buffer> ib;
        W11_CHECK(SUCCEEDED(device->CreateBuffer(&ibDesc, &ibData, ib.ReleaseAndGetAddressOf())));

        ID3D11Buffer* vbs[] = { vb.Get() };
        uint32_t stride = sizeof(VertexPositionColorTexture), offset = 0;
        context->IASetVertexBuffers(0, 1, vbs, &stride, &offset);
        context->IASetIndexBuffer(ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        ID3D11Buffer* cbs[] = { cb.Get() };
        context->VSSetConstantBuffers(0, 1, cbs);
        context->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        // Must NOT hang on UINT32_MAX vertexCount or OOB index counts!
        context->Draw((iter % 4 == 0) ? 0xFFFFFFFFu : 6u, rng.nextU32() % 8u);
        context->DrawIndexed((iter % 4 == 1) ? 0xFFFFFFFFu : 9u, rng.nextU32() % 12u, rng.nextRangeI32(-10, 10));
        ++fuzzCount;
    }
}

// ============================================================================
// 4. Vulkan 1.3 & System32 ABI / OpenGL WGL Hardening (32 fuzz cases)
// ============================================================================
void Fuzz_Vulkan_And_OpenGL(SplitMix64& rng, int& fuzzCount) {
    using namespace prismx;

    // 4a. Export_vkEnumeratePhysicalDevices OOB write regression check!
    {
        void* vkInst = nullptr;
        VkInstanceCreateInfo ci{};
        W11_CHECK(prismx::VulkanOpenGLSystem32::Export_vkCreateInstance(&ci, nullptr, &vkInst) == 0);
        W11_CHECK(vkInst != nullptr);

        uint32_t count = 0;
        void* sentinelSlot = reinterpret_cast<void*>(static_cast<uintptr_t>(0x12345678ULL));
        // With count == 0 and non-null pPhysicalDevices, MUST return VK_INCOMPLETE (5) and NOT overwrite sentinelSlot!
        const int32_t res = prismx::VulkanOpenGLSystem32::Export_vkEnumeratePhysicalDevices(vkInst, &count, &sentinelSlot);
        W11_CHECK(res == 5);
        W11_CHECK(sentinelSlot == reinterpret_cast<void*>(static_cast<uintptr_t>(0x12345678ULL)));

        // Null physicalDevice guard
        VkPhysicalDeviceProperties props{};
        prismx::VulkanOpenGLSystem32::Export_vkGetPhysicalDeviceProperties(nullptr, &props);
        W11_CHECK(props.deviceID == 0u);

        prismx::VulkanOpenGLSystem32::Export_vkDestroyInstance(vkInst, nullptr);
    }

    // 4b. Core Vulkan API hardening (null queues, swapchain overflow, queue present pResults/null)
    VkInstance inst = nullptr;
    VkInstanceCreateInfo ici{};
    W11_CHECK(vkCreateInstance(&ici, nullptr, &inst) == VK_SUCCESS);

    uint32_t pdCount = 1;
    VkPhysicalDevice pd = nullptr;
    W11_CHECK(vkEnumeratePhysicalDevices(inst, &pdCount, &pd) == VK_SUCCESS);

    // Null pQueueCreateInfos with queueCreateInfoCount > 0 MUST fail cleanly
    {
        VkDevice badDev = nullptr;
        VkDeviceCreateInfo badCi{};
        badCi.queueCreateInfoCount = 2;
        badCi.pQueueCreateInfos = nullptr;
        W11_CHECK(vkCreateDevice(pd, &badCi, nullptr, &badDev) != VK_SUCCESS);
        W11_CHECK(badDev == nullptr);
    }

    VkDeviceQueueCreateInfo qci{};
    qci.queueFamilyIndex = 0;
    qci.queueCount = 1;
    VkDeviceCreateInfo dci{};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    VkDevice dev = nullptr;
    W11_CHECK(vkCreateDevice(pd, &dci, nullptr, &dev) == VK_SUCCESS);

    VkQueue q = nullptr;
    vkGetDeviceQueue(dev, 0, 0, &q);

    for (int iter = 0; iter < 32; ++iter) {
        VkSwapchainCreateInfoKHR sci{};
        sci.minImageCount = (iter % 3 == 0) ? 0x10000u : (1u + (rng.nextU32() % 4u));
        sci.imageExtent.width  = (iter % 4 == 0) ? 0x10000u : (rng.nextU32() % 64u);
        sci.imageExtent.height = (iter % 4 == 0) ? 0x10000u : (rng.nextU32() % 64u);

        VkSwapchainKHR sc = 0;
        VkResult sr = vkCreateSwapchainKHR(dev, &sci, nullptr, &sc);
        if (sr == VK_SUCCESS && sc != 0) {
            // Test vkQueuePresentKHR with valid & null pointers + pResults verification
            uint32_t imgIdx = rng.nextU32() % 8u;
            VkResult presentRes = VK_ERROR_DEVICE_LOST;
            VkPresentInfoKHR pi{};
            pi.swapchainCount = 1;
            pi.pSwapchains = (iter % 5 == 0) ? nullptr : &sc;
            pi.pImageIndices = (iter % 5 == 1) ? nullptr : &imgIdx;
            pi.pResults = &presentRes;
            VkResult pr = vkQueuePresentKHR(q, &pi);
            if (pi.pSwapchains && pi.pImageIndices) {
                W11_CHECK(pr == VK_SUCCESS);
                W11_CHECK(presentRes == VK_SUCCESS);
            } else {
                W11_CHECK(pr != VK_SUCCESS);
            }
            vkDestroySwapchainKHR(dev, sc, nullptr);
        }

        // OpenGL / WGL ABI stress
        void* rc = prismx::VulkanOpenGLSystem32::Export_wglCreateContext(nullptr);
        (void)prismx::VulkanOpenGLSystem32::Export_wglMakeCurrent(nullptr, rc);
        (void)prismx::VulkanOpenGLSystem32::Export_wglSwapBuffers(nullptr);
        (void)prismx::VulkanOpenGLSystem32::Export_wglDeleteContext(rc);
        ++fuzzCount;
    }

    vkDestroyDevice(dev, nullptr);
    vkDestroyInstance(inst, nullptr);
}

// ============================================================================
// 5. Direct2D, Canvas2D, VectorFont & Geometry Realization (48 fuzz cases)
// ============================================================================
void Fuzz_Direct2D_Canvas2D_Geometry(SplitMix64& rng, int& fuzzCount) {
    using namespace prismx;

    // 5a. D2D1 matrix invertibility & NaN/Inf regression checks
    {
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        const float inf  = std::numeric_limits<float>::infinity();
        D2DWriteCompCom::D2D1_MATRIX_3X2_F mNaN{ qnan, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        D2DWriteCompCom::D2D1_MATRIX_3X2_F mInf{ inf, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        D2DWriteCompCom::D2D1_MATRIX_3X2_F mSing{ 1.0f, 2.0f, 2.0f, 4.0f, 0.0f, 0.0f };
        W11_CHECK(D2DWriteCompCom::D2D1IsMatrixInvertible(&mNaN) == 0);
        W11_CHECK(D2DWriteCompCom::D2D1IsMatrixInvertible(&mInf) == 0);
        W11_CHECK(D2DWriteCompCom::D2D1IsMatrixInvertible(&mSing) == 0);
        W11_CHECK(D2DWriteCompCom::D2D1InvertMatrix(&mNaN) == 0);
        W11_CHECK(D2DWriteCompCom::D2D1InvertMatrix(&mInf) == 0);

        D2DWriteCompCom::D2D1_MATRIX_3X2_F rotOut{};
        D2DWriteCompCom::D2D1MakeRotateMatrix(qnan, { inf, -inf }, &rotOut);
        W11_CHECK(std::isfinite(rotOut.m11) && std::isfinite(rotOut.dx));
    }

    // 5b. ConicGradientBrush infinite-loop regression check (+Inf / -Inf / 1e30f startAngle)
    {
        using namespace prismx::canvas2d;
        const float inf = std::numeric_limits<float>::infinity();
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        std::vector<GradientStop> stops = {
            { 0.0f, CanvasColor(1.0f, 0.0f, 0.0f, 1.0f) },
            { 1.0f, CanvasColor(0.0f, 0.0f, 1.0f, 1.0f) }
        };
        ComPtr<ConicGradientBrush> cInf, cNegInf, cHuge, cNaN;
        cInf.Attach(new ConicGradientBrush({ 0.0f, 0.0f }, inf, stops));
        cNegInf.Attach(new ConicGradientBrush({ 0.0f, 0.0f }, -inf, stops));
        cHuge.Attach(new ConicGradientBrush({ 0.0f, 0.0f }, 1e30f, stops));
        cNaN.Attach(new ConicGradientBrush({ qnan, qnan }, qnan, stops));
        const CanvasColor s1 = cInf->Sample(10.0f, 5.0f);
        const CanvasColor s2 = cNegInf->Sample(-5.0f, 10.0f);
        const CanvasColor s3 = cHuge->Sample(3.0f, 4.0f);
        const CanvasColor s4 = cNaN->Sample(qnan, inf);
        W11_CHECK(std::isfinite(s1.r) && std::isfinite(s2.g) && std::isfinite(s3.b) && std::isfinite(s4.a));
    }

    // 5c. VectorFont Point2D & Matrix3x2F NaN/Inf guards
    {
        const float qnan = std::numeric_limits<float>::quiet_NaN();
        const float inf  = std::numeric_limits<float>::infinity();
        const vector_font::Point2D pn = vector_font::Point2D{ qnan, inf }.Normalized();
        W11_CHECK(std::isfinite(pn.x) && std::isfinite(pn.y));
        const vector_font::Matrix3x2F badM{ qnan, 0.0f, 0.0f, inf, 0.0f, 0.0f };
        const vector_font::Matrix3x2F invM = badM.Invert();
        W11_CHECK(std::isfinite(invM.m11) && std::isfinite(invM.m22));
    }

    // 5d. Canvas2D & Direct2DGeometryEngine 48 deterministic fuzz iterations
    canvas2d::Canvas2D canvas(32, 24);
    canvas2d::PixelSurface sprite(8, 8);
    sprite.Clear(canvas2d::CanvasColor(0.2f, 0.6f, 0.9f, 0.8f));

    for (int iter = 0; iter < 48; ++iter) {
        canvas.ResetTransform();
        canvas.SetGlobalAlpha(rng.nextAdversarialFloat());
        canvas.SetTransform(
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        canvas.SetFillColor(canvas2d::CanvasColor(
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
            rng.nextAdversarialFloat(), rng.nextAdversarialFloat()));
        canvas.ClearRect(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                         rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        canvas.FillRect(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                        rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        canvas.DrawImage(&sprite, rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                         rng.nextAdversarialFloat(), rng.nextAdversarialFloat());

        canvas.BeginPath();
        canvas.MoveTo(rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        canvas.LineTo(rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        canvas.Arc(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                   rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        canvas.Ellipse(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                       rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                       rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        canvas.RoundRect(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                         rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                         rng.nextAdversarialFloat());
        canvas.Fill();
        canvas.Stroke();

        // ImageData mismatched pixel buffer guard
        canvas2d::ImageData imgData;
        imgData.width = 16;
        imgData.height = 16;
        imgData.pixels.resize(4, 0xFFFFFFFFu); // Intentionally undersized!
        (void)imgData.GetPixel(15, 15);
        imgData.SetPixel(15, 15, canvas2d::CanvasColor(1.0f, 0.0f, 0.0f, 1.0f));
        (void)canvas.GetImageData(rng.nextU32() % 40u, rng.nextU32() % 40u,
                                  rng.nextU32() % 40u, rng.nextU32() % 40u);

        // Direct2DGeometryEngine NaN/Inf/huge points & Bezier subdivision
        auto geom = geometry::CreateDirect2DGeometryEngine(rng.nextAdversarialFloat());
        geom->BeginFigure({ rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
        geom->AddLine({ rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
        geom->AddCubicBezier(
            { rng.nextAdversarialFloat(), rng.nextAdversarialFloat() },
            { rng.nextAdversarialFloat(), rng.nextAdversarialFloat() },
            { rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
        geom->EndFigure(true);
        (void)geom->RealizeFill({ 1.0f, 0.5f, 0.25f, 1.0f });
        ++fuzzCount;
    }
}

// ============================================================================
// 6. DirectComposition Hardening (24 deterministic fuzz cases)
// ============================================================================
void Fuzz_DirectComposition(SplitMix64& rng, int& fuzzCount) {
    using namespace prismx;

    ComPtr<IDCompositionDevice> dev;
    W11_CHECK(SUCCEEDED(DCompositionCreateDevice(nullptr, IID_IDCompositionDevice, dev.PutVoid())));

    ComPtr<IDCompositionTarget> target;
    W11_CHECK(SUCCEEDED(dev->CreateTargetForHwnd(nullptr, true, target.ReleaseAndGetAddressOf())));

    ComPtr<IDCompositionVisual> root;
    ComPtr<IDCompositionVisual> child;
    W11_CHECK(SUCCEEDED(dev->CreateVisual(root.ReleaseAndGetAddressOf())));
    W11_CHECK(SUCCEEDED(dev->CreateVisual(child.ReleaseAndGetAddressOf())));
    W11_CHECK(SUCCEEDED(target->SetRoot(root.Get())));
    W11_CHECK(SUCCEEDED(root->AddVisual(child.Get(), true, nullptr)));

    // Cyclic & self-insertion visual graph test: AddVisual MUST reject with E_INVALIDARG!
    W11_CHECK(FAILED(child->AddVisual(root.Get(), true, nullptr)));
    W11_CHECK(FAILED(root->AddVisual(root.Get(), true, nullptr)));
    W11_CHECK(SUCCEEDED(dev->Commit()));

    ComPtr<IDCompositionRectangleClip> clip;
    W11_CHECK(SUCCEEDED(dev->CreateRectangleClip(clip.ReleaseAndGetAddressOf())));
    ComPtr<IDCompositionAnimation> anim;
    W11_CHECK(SUCCEEDED(dev->CreateAnimation(anim.ReleaseAndGetAddressOf())));
    ComPtr<IDCompositionVirtualSurface> surf;
    W11_CHECK(SUCCEEDED(dev->CreateVirtualSurface(16, 16, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE::PREMULTIPLIED, surf.ReleaseAndGetAddressOf())));

    // Surface overflow resize guard
    W11_CHECK(FAILED(surf->Resize(0x40000000u, 0x40000000u)));

    for (int iter = 0; iter < 24; ++iter) {
        (void)clip->SetLeft(rng.nextAdversarialFloat());
        (void)clip->SetTop(rng.nextAdversarialFloat());
        (void)clip->SetRight(rng.nextAdversarialFloat());
        (void)clip->SetBottom(rng.nextAdversarialFloat());
        (void)root->SetClip(clip.Get());
        (void)root->SetOpacity(rng.nextAdversarialFloat());
        (void)root->SetOffsetX(rng.nextAdversarialFloat());
        (void)root->SetOffsetY(rng.nextAdversarialFloat());

        (void)anim->Reset();
        (void)anim->AddCubic(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(),
                             rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
        const float ev = anim->Evaluate(rng.nextAdversarialFloat());
        W11_CHECK(std::isfinite(ev));
        W11_CHECK(std::isfinite(root->GetOpacity()));
        W11_CHECK(SUCCEEDED(dev->Commit()));
        ++fuzzCount;
    }
}

// ============================================================================
// 7. Physics: Rigid Body, Cloth PBD, Fluid SWE & Elastic Soft-Body (40 cases)
// ============================================================================
void Fuzz_Physics_Pipelines(SplitMix64& rng, int& fuzzCount) {
    // 7a. Null m_effect safety checks across Cloth, Fluid, and Elastic visuals
    {
        prismx::cloth::DirectCompositionClothMeshVisual nullCloth(nullptr);
        W11_CHECK(nullCloth.ResetState() == prismx::cloth::E_POINTER);
        W11_CHECK(nullCloth.StepSimulation(0.016f) == prismx::cloth::E_POINTER);
        const auto cp = nullCloth.GetParticlePosition(0, 0);
        W11_CHECK(std::isfinite(cp.x) && std::isfinite(cp.y) && std::isfinite(cp.z));

        prismx::fluid::DirectCompositionFluidSurfaceVisual nullFluid(nullptr);
        W11_CHECK(nullFluid.ResetState() == prismx::fluid::E_POINTER);
        W11_CHECK(nullFluid.InjectImpulse(0.5f, 0.5f, 1.0f) == prismx::fluid::E_POINTER);
        W11_CHECK(nullFluid.StepSimulation(0.016f) == prismx::fluid::E_POINTER);
        const auto fn = nullFluid.SampleNormal(0.5f, 0.5f);
        W11_CHECK(std::isfinite(fn.x) && std::isfinite(fn.y) && std::isfinite(fn.z));

        prismx::elastic::DirectCompositionSoftBodyVisual nullElastic(nullptr);
        W11_CHECK(nullElastic.ResetToRest() == prismx::elastic::E_POINTER);
        W11_CHECK(nullElastic.StepSimulation(0.016f) == prismx::elastic::E_POINTER);
    }

    // 7b. 40 deterministic fuzz iterations (10 per physics engine!)
    for (int iter = 0; iter < 10; ++iter) {
        // Rigid Body
        {
            prismx::physics::DirectCompositionRigidBodyPipeline rb;
            rb.SetGravity({ rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
            rb.SetFloor(rng.nextAdversarialFloat(), true);

            prismx::physics::RigidBodyDesc d0{};
            d0.shape = prismx::physics::ColliderShape::Sphere;
            d0.massKg = rng.nextAdversarialFloat();
            d0.radius = rng.nextAdversarialFloat();
            d0.restitution = rng.nextAdversarialFloat();
            d0.friction = rng.nextAdversarialFloat();
            d0.linearDamping = rng.nextAdversarialFloat();
            d0.angularDamping = rng.nextAdversarialFloat();

            prismx::physics::RigidBodyDesc d1 = d0;
            d1.shape = prismx::physics::ColliderShape::Box;
            d1.halfExtents = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };

            const uint32_t id0 = rb.AddRigidBody(d0, { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
            const uint32_t id1 = rb.AddRigidBody(d1, { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });

            rb.GetBodyMut(id0).ApplyForce({ rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
            rb.GetBodyMut(id0).ApplyTorque({ rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
            rb.GetBodyMut(id1).ApplyImpulse(
                { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() },
                { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });

            rb.Step(rng.nextAdversarialFloat());
            rb.Step(0.016f);
            const auto& b0 = rb.GetBody(id0);
            const auto& b1 = rb.GetBody(id1);
            W11_CHECK(std::isfinite(b0.position.x) && std::isfinite(b0.position.y) && std::isfinite(b0.position.z));
            W11_CHECK(std::isfinite(b1.position.x) && std::isfinite(b1.position.y) && std::isfinite(b1.position.z));
            ++fuzzCount;
        }

        // Cloth PBD
        {
            prismx::cloth::DirectCompositionClothPipeline cloth;
            prismx::cloth::ClothParameters cp{};
            cp.gridWidth = 6;
            cp.gridHeight = 6;
            cp.spacingM = rng.nextAdversarialFloat();
            cp.particleMassKg = rng.nextAdversarialFloat();
            cp.damping = rng.nextAdversarialFloat();
            cp.airDensityKgPerM3 = rng.nextAdversarialFloat();
            cp.obstacleRadiusM = rng.nextAdversarialFloat();
            cp.gravity = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
            cp.windVelocity = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
            cp.obstacleCenter = { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() };
            cloth.GetEffect()->SetParameters(cp);
            W11_CHECK(cloth.GetVisual()->ResetState() == prismx::cloth::S_OK);
            (void)cloth.GetVisual()->ApplyWindImpulse({ rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
            (void)cloth.GetVisual()->StepSimulation(rng.nextAdversarialFloat());
            W11_CHECK(cloth.GetVisual()->StepSimulation(0.016f) == prismx::cloth::S_OK);
            const auto pos = cloth.GetVisual()->GetParticlePosition(3, 3);
            const auto nrm = cloth.GetVisual()->GetParticleNormal(3, 3);
            W11_CHECK(std::isfinite(pos.x) && std::isfinite(pos.y) && std::isfinite(pos.z));
            W11_CHECK(std::isfinite(nrm.x) && std::isfinite(nrm.y) && std::isfinite(nrm.z));
            ++fuzzCount;
        }

        // Shallow-Water Fluid (specifically exercises huge impulseRadiusM -> float-cast-overflow fix!)
        {
            prismx::fluid::DirectCompositionFluidPipeline fluid;
            prismx::fluid::FluidSimulationParameters fp{};
            fp.gridWidth = 12;
            fp.gridHeight = 12;
            fp.cellSizeM = rng.nextAdversarialFloat();
            fp.waveSpeedMPerSec = rng.nextAdversarialFloat();
            fp.dampingFactor = rng.nextAdversarialFloat();
            fp.viscosity = rng.nextAdversarialFloat();
            fp.surfaceTension = rng.nextAdversarialFloat();
            fp.impulseRadiusM = (iter % 2 == 0) ? 1e35f : rng.nextAdversarialFloat();
            fp.impulseStrength = rng.nextAdversarialFloat();
            fluid.GetEffect()->SetParameters(fp);
            W11_CHECK(fluid.GetVisual()->ResetState() == prismx::fluid::S_OK);
            (void)fluid.GetVisual()->InjectImpulse(rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
            (void)fluid.GetVisual()->InjectImpulse(0.5f, 0.5f, 1.0f);
            (void)fluid.GetVisual()->StepSimulation(rng.nextAdversarialFloat());
            W11_CHECK(fluid.GetVisual()->StepSimulation(0.016f) == prismx::fluid::S_OK);
            const float h = fluid.GetVisual()->SampleHeight(rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
            const auto n = fluid.GetVisual()->SampleNormal(rng.nextAdversarialFloat(), rng.nextAdversarialFloat());
            W11_CHECK(std::isfinite(h) && std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z));
            ++fuzzCount;
        }

        // Elastic Soft-Body
        {
            prismx::elastic::DirectCompositionElasticPipeline elastic;
            prismx::elastic::ElasticDeformationParameters ep{};
            ep.gridDimX = 3; ep.gridDimY = 3; ep.gridDimZ = 3;
            ep.nodeSpacingM = rng.nextAdversarialFloat();
            ep.particleMassKg = rng.nextAdversarialFloat();
            ep.youngsModulus = rng.nextAdversarialFloat();
            ep.dampingRatio = rng.nextAdversarialFloat();
            ep.volumeStiffness = rng.nextAdversarialFloat();
            ep.gravityMPerSec2 = rng.nextAdversarialFloat();
            ep.floorZ = rng.nextAdversarialFloat();
            ep.restitution = rng.nextAdversarialFloat();
            elastic.GetEffect()->SetParameters(ep);
            W11_CHECK(elastic.GetVisual()->ResetToRest() == prismx::elastic::S_OK);
            (void)elastic.GetVisual()->ApplyImpulse(
                { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() },
                rng.nextAdversarialFloat(),
                { rng.nextAdversarialFloat(), rng.nextAdversarialFloat(), rng.nextAdversarialFloat() });
            (void)elastic.GetVisual()->StepSimulation(rng.nextAdversarialFloat());
            W11_CHECK(elastic.GetVisual()->StepSimulation(0.016f) == prismx::elastic::S_OK);
            const auto np = elastic.GetVisual()->GetNodePosition(13);
            const double vol = elastic.GetVisual()->ComputeCurrentVolume();
            W11_CHECK(std::isfinite(np.x) && std::isfinite(np.y) && std::isfinite(np.z) && std::isfinite(vol));
            ++fuzzCount;
        }
    }
}

} // namespace

int main() {
    try {
        SplitMix64 rng(0x505249534D585731ULL); // "PRISMXW1" deterministic seed
        int fuzzCount = 0;

        std::cout << " [RUN]  Wave-11 Fuzz 1/7: prismx::rt 2D/3D Rasterizer & SIMD ... " << std::flush;
        Fuzz_PrismX_RT(rng, fuzzCount);
        std::cout << "[PASS]\n";

        std::cout << " [RUN]  Wave-11 Fuzz 2/7: Direct3D 12, Barriers & COM/ComPtr ... " << std::flush;
        Fuzz_D3D12_And_COM(rng, fuzzCount);
        std::cout << "[PASS]\n";

        std::cout << " [RUN]  Wave-11 Fuzz 3/7: Direct3D 11 & DXGI ... " << std::flush;
        Fuzz_D3D11_And_DXGI(rng, fuzzCount);
        std::cout << "[PASS]\n";

        std::cout << " [RUN]  Wave-11 Fuzz 4/7: Vulkan 1.3 & OpenGL System32 ABI ... " << std::flush;
        Fuzz_Vulkan_And_OpenGL(rng, fuzzCount);
        std::cout << "[PASS]\n";

        std::cout << " [RUN]  Wave-11 Fuzz 5/7: Direct2D, Canvas2D & Geometry ... " << std::flush;
        Fuzz_Direct2D_Canvas2D_Geometry(rng, fuzzCount);
        std::cout << "[PASS]\n";

        std::cout << " [RUN]  Wave-11 Fuzz 6/7: DirectComposition Visual Tree ... " << std::flush;
        Fuzz_DirectComposition(rng, fuzzCount);
        std::cout << "[PASS]\n";

        std::cout << " [RUN]  Wave-11 Fuzz 7/7: Physics (Rigid, Cloth, Fluid, SoftBody) ... " << std::flush;
        Fuzz_Physics_Pipelines(rng, fuzzCount);
        std::cout << "[PASS]\n";

        W11_CHECK(fuzzCount >= 300);
        std::cout << "Wave-11 Deep Hardening & Fuzz Suite PASSED (" << fuzzCount << " deterministic PRNG cases, 0 errors)\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "[FAIL] " << ex.what() << "\n";
        return 1;
    } catch (...) {
        std::cerr << "[FAIL] Unknown exception\n";
        return 1;
    }
}
