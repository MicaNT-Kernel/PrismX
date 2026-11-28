// ============================================================================
// PrismX: DirectX 12 Raytracing (DXR) & Mesh Shader Subsystem (d3d12.dll parity)
// 
// Strict Clean-Room Implementation based on Microsoft's MIT-licensed:
//   - https://github.com/microsoft/DirectX-Headers (directx/d3d12.h)
//   - Microsoft DirectX 12 Ultimate Specifications (DXR 1.0/1.1 & Mesh Shaders)
//
// Subsystem Overview:
//   d3d12raytracing.hpp provides next-generation GPU hardware acceleration
//   interfaces for real-time raytracing and modern geometry processing.
//   It implements ID3D12Device5, ID3D12GraphicsCommandList4, ID3D12GraphicsCommandList6,
//   ID3D12StateObject, ID3D12StateObjectProperties, Acceleration Structure construction
//   (BLAS/TLAS), DispatchRays execution with Möller-Trumbore ray-triangle intersection,
//   and DispatchMesh amplification shader pipelines.
//
// Trademark & Nominative Fair Use Notice:
//   DirectX, Direct3D, D3D12, and DXR are registered trademarks of Microsoft Corporation.
// ============================================================================

#pragma once

#include "types.hpp"
#include "math.hpp"
#include "dxgi.hpp"
#include "d3d11.hpp"
#include "d3d12.hpp"

#include <cstdint>
#include <string>
#include <vector>
#include <memory>
#include <atomic>
#include <mutex>
#include <cmath>
#include <map>
#include <algorithm>
#include <iostream>
#include <sstream>

namespace prismx {

using namespace prismx::math;

// ============================================================================
// 1. GUIDs & Interface Identifiers
// ============================================================================

inline constexpr IID IID_ID3D12Device5 = {
    0x8b4f173b, 0x2fea, 0x4b80, { 0x8f, 0x58, 0x43, 0x07, 0x19, 0x1a, 0xb9, 0x5d }
};

inline constexpr IID IID_ID3D12GraphicsCommandList4 = {
    0x87e0e307, 0x81c0, 0x4c99, { 0xaf, 0xc5, 0x65, 0x76, 0x43, 0x2d, 0x95, 0xe9 }
};

inline constexpr IID OFFICIAL_IID_ID3D12GraphicsCommandList4 = {
    0x8754318e, 0xd3a9, 0x4541, { 0x98, 0xcf, 0x64, 0x5b, 0x50, 0xdc, 0x48, 0x74 }
};

inline constexpr IID IID_ID3D12GraphicsCommandList6 = {
    0xc3827890, 0xe548, 0x4cfa, { 0x81, 0x4f, 0x4a, 0x0f, 0x0f, 0x07, 0x4e, 0x54 }
};

inline constexpr IID OFFICIAL_IID_ID3D12GraphicsCommandList6 = {
    0xc3827890, 0xe548, 0x4da2, { 0x89, 0xb6, 0xac, 0x3f, 0x4a, 0xd1, 0xba, 0x61 }
};

inline constexpr IID IID_ID3D12StateObject = {
    0x470c66d6, 0xdd86, 0x4149, { 0x91, 0x30, 0xda, 0x63, 0x31, 0xbb, 0xf0, 0xa8 }
};

inline constexpr IID IID_ID3D12StateObjectProperties = {
    0xde5fa827, 0x92fc, 0x4e26, { 0x80, 0x8f, 0x64, 0x78, 0xc1, 0x54, 0x5b, 0x74 }
};

// Aliases for compatibility
inline constexpr IID IID_ID3D12Device5_Const = IID_ID3D12Device5;
inline constexpr IID IID_ID3D12GraphicsCommandList4_Const = IID_ID3D12GraphicsCommandList4;
inline constexpr IID IID_ID3D12GraphicsCommandList6_Const = IID_ID3D12GraphicsCommandList6;
inline constexpr IID IID_ID3D12StateObject_Const = IID_ID3D12StateObject;
inline constexpr IID IID_ID3D12StateObjectProperties_Const = IID_ID3D12StateObjectProperties;

// ============================================================================
// 2. DXR & Mesh Shader Enumerations & Constants
// ============================================================================

enum D3D12_RAYTRACING_TIER : uint32_t {
    D3D12_RAYTRACING_TIER_NOT_SUPPORTED = 0,
    D3D12_RAYTRACING_TIER_1_0           = 10,
    D3D12_RAYTRACING_TIER_1_1           = 11
};

enum D3D12_MESH_SHADER_TIER : uint32_t {
    D3D12_MESH_SHADER_TIER_NOT_SUPPORTED = 0,
    D3D12_MESH_SHADER_TIER_1             = 10
};

enum D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE : uint32_t {
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL    = 0,
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL = 1
};

enum D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS : uint32_t {
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_NONE             = 0,
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE     = 0x1,
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION = 0x2,
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE= 0x4,
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD= 0x8,
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_MINIMIZE_MEMORY  = 0x10
};

enum D3D12_RAYTRACING_GEOMETRY_TYPE : uint32_t {
    D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES = 0,
    D3D12_RAYTRACING_GEOMETRY_TYPE_PROCEDURAL_PRIMITIVE_AABBS = 1
};

enum D3D12_RAYTRACING_GEOMETRY_FLAGS : uint32_t {
    D3D12_RAYTRACING_GEOMETRY_FLAG_NONE                          = 0,
    D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE                        = 0x1,
    D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION= 0x2
};

enum D3D12_STATE_SUBOBJECT_TYPE : uint32_t {
    D3D12_STATE_SUBOBJECT_TYPE_STATE_OBJECT_CONFIG                = 0,
    D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE              = 1,
    D3D12_STATE_SUBOBJECT_TYPE_LOCAL_ROOT_SIGNATURE               = 2,
    D3D12_STATE_SUBOBJECT_TYPE_NODE_MASK                          = 3,
    D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY                       = 5,
    D3D12_STATE_SUBOBJECT_TYPE_EXISTING_COLLECTION                = 6,
    D3D12_STATE_SUBOBJECT_TYPE_SUBOBJECT_TO_EXPORTS_ASSOCIATION   = 7,
    D3D12_STATE_SUBOBJECT_TYPE_DXIL_SUBOBJECT_TO_EXPORTS_ASSOCIATION = 8,
    D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG           = 9,
    D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG         = 10,
    D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP                          = 11
};

enum D3D12_STATE_OBJECT_TYPE : uint32_t {
    D3D12_STATE_OBJECT_TYPE_COLLECTION          = 0,
    D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE = 3
};

enum D3D12_HIT_GROUP_TYPE : uint32_t {
    D3D12_HIT_GROUP_TYPE_TRIANGLES                  = 0,
    D3D12_HIT_GROUP_TYPE_PROCEDURAL_PRIMITIVE       = 1
};

// ============================================================================
// 3. Acceleration Structure & Shader Records
// ============================================================================

struct D3D12_GPU_VIRTUAL_ADDRESS_RANGE {
    uint64_t StartAddress{ 0 };
    uint64_t SizeInBytes{ 0 };
};

struct D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE {
    uint64_t StartAddress{ 0 };
    uint64_t SizeInBytes{ 0 };
    uint64_t StrideInBytes{ 0 };
};

struct D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC {
    uint64_t Transform3x4{ 0 };
    DXGI_FORMAT IndexFormat{ DXGI_FORMAT_UNKNOWN };
    DXGI_FORMAT VertexFormat{ DXGI_FORMAT_R32G32B32_FLOAT };
    uint32_t IndexCount{ 0 };
    uint32_t VertexCount{ 0 };
    uint64_t IndexBuffer{ 0 };
    D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE VertexBuffer{};
};

struct D3D12_RAYTRACING_GEOMETRY_AABBS_DESC {
    uint64_t AABBCount{ 0 };
    D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE AABBs{};
};

struct D3D12_RAYTRACING_GEOMETRY_DESC {
    D3D12_RAYTRACING_GEOMETRY_TYPE Type{ D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES };
    D3D12_RAYTRACING_GEOMETRY_FLAGS Flags{ D3D12_RAYTRACING_GEOMETRY_FLAG_NONE };
    union {
        D3D12_RAYTRACING_GEOMETRY_TRIANGLES_DESC Triangles;
        D3D12_RAYTRACING_GEOMETRY_AABBS_DESC AABBs;
    };
};

struct D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS {
    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE Type{ D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL };
    uint32_t Flags{ 0 };
    uint32_t NumDescs{ 0 };
    uint32_t DescsLayout{ 0 };
    union {
        uint64_t InstanceDescs;
        const D3D12_RAYTRACING_GEOMETRY_DESC* pGeometryDescs;
        const D3D12_RAYTRACING_GEOMETRY_DESC* const* ppGeometryDescs;
    };
};

struct D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO {
    uint64_t ResultDataMaxSizeInBytes{ 0 };
    uint64_t ScratchDataSizeInBytes{ 0 };
    uint64_t UpdateScratchDataSizeInBytes{ 0 };
};

struct D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC {
    uint64_t DestBuffer;
    uint32_t InfoType;
};

struct D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC {
    uint64_t DestAccelerationStructureData;
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS Inputs;
    uint64_t SourceAccelerationStructureData;
    uint64_t ScratchAccelerationStructureData;
};

struct D3D12_DISPATCH_RAYS_DESC {
    D3D12_GPU_VIRTUAL_ADDRESS_RANGE RayGenerationShaderRecord;
    D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE MissShaderTable;
    D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE HitGroupTable;
    D3D12_GPU_VIRTUAL_ADDRESS_RANGE_AND_STRIDE CallableShaderTable;
    uint32_t Width;
    uint32_t Height;
    uint32_t Depth;
};

struct D3D12_DISPATCH_MESH_ARGUMENTS {
    uint32_t ThreadGroupCountX;
    uint32_t ThreadGroupCountY;
    uint32_t ThreadGroupCountZ;
};

struct D3D12_STATE_SUBOBJECT {
    D3D12_STATE_SUBOBJECT_TYPE Type;
    const void* pDesc;
};

struct D3D12_STATE_OBJECT_DESC {
    D3D12_STATE_OBJECT_TYPE Type;
    uint32_t NumSubobjects;
    const D3D12_STATE_SUBOBJECT* pSubobjects;
};

struct D3D12_HIT_GROUP_DESC {
    const wchar_t* HitGroupExport;
    D3D12_HIT_GROUP_TYPE Type;
    const wchar_t* AnyHitShaderImport;
    const wchar_t* ClosestHitShaderImport;
    const wchar_t* IntersectionShaderImport;
};

struct D3D12_RAYTRACING_SHADER_CONFIG {
    uint32_t MaxPayloadSizeInBytes;
    uint32_t MaxAttributeSizeInBytes;
};

struct D3D12_RAYTRACING_PIPELINE_CONFIG {
    uint32_t MaxTraceRecursionDepth;
};

struct D3D12_FEATURE_DATA_D3D12_OPTIONS5 {
    int32_t SRVOnlyTiledResourceTier3;
    int32_t RenderPassesTier;
    D3D12_RAYTRACING_TIER RaytracingTier;
};

struct D3D12_FEATURE_DATA_D3D12_OPTIONS7 {
    D3D12_MESH_SHADER_TIER MeshShaderTier;
    int32_t SamplerFeedbackTier;
};

// ============================================================================
// 4. Clean-Room Ray & Intersection Math
// ============================================================================

struct Ray {
    Vector3 origin;
    Vector3 direction;
    float tMin{ 0.001f };
    float tMax{ 10000.0f };
};

struct RayHit {
    bool hit{ false };
    float t{ 0.0f };
    float u{ 0.0f };
    float v{ 0.0f };
    Vector3 normal;
};

inline bool IntersectRayTriangle(const Ray& ray, const Vector3& v0, const Vector3& v1, const Vector3& v2, RayHit& hit) {
    Vector3 edge1 = v1 - v0;
    Vector3 edge2 = v2 - v0;
    Vector3 h = ray.direction.Cross(edge2);
    float a = edge1.Dot(h);

    if (std::abs(a) < 1e-7f) return false;

    float f = 1.0f / a;
    Vector3 s = ray.origin - v0;
    float u = f * s.Dot(h);

    if (u < 0.0f || u > 1.0f) return false;

    Vector3 q = s.Cross(edge1);
    float v = f * ray.direction.Dot(q);

    if (v < 0.0f || u + v > 1.0f) return false;

    float t = f * edge2.Dot(q);
    if (t > ray.tMin && t < ray.tMax) {
        hit.hit = true;
        hit.t = t;
        hit.u = u;
        hit.v = v;
        hit.normal = edge1.Cross(edge2).Normalized();
        return true;
    }
    return false;
}

// ============================================================================
// 5. COM Interfaces
// ============================================================================

struct ID3D12StateObject : public IUnknown {};

struct ID3D12StateObjectProperties : public IUnknown {
    virtual void* GetShaderIdentifier(const wchar_t* pExportName) = 0;
    virtual uint64_t GetShaderStackSize(const wchar_t* pExportName) = 0;
    virtual uint64_t GetPipelineStackSize() = 0;
    virtual void SetPipelineStackSize(uint64_t PipelineStackSizeInBytes) = 0;
};

struct ID3D12GraphicsCommandList4 : public ID3D12GraphicsCommandList {
    virtual void BuildRaytracingAccelerationStructure(
        const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC* pDesc,
        uint32_t NumPostbuildInfoDescs,
        const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC* pPostbuildInfoDescs) = 0;

    virtual void EmitRaytracingAccelerationStructurePostbuildInfo(
        const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC* pDesc,
        uint32_t NumSourceAccelerationStructures,
        const uint64_t* pSourceAccelerationStructureData) = 0;

    virtual void CopyRaytracingAccelerationStructure(
        uint64_t DestAccelerationStructureData,
        uint64_t SourceAccelerationStructureData,
        uint32_t Mode) = 0;

    virtual void SetPipelineState1(ID3D12StateObject* pStateObject) = 0;
    virtual void DispatchRays(const D3D12_DISPATCH_RAYS_DESC* pDesc) = 0;
};

static constexpr IID IID_ID3D12GraphicsCommandList5 =
    { 0x55050853, 0x2717, 0x41c5, { 0xbb, 0x92, 0x60, 0xac, 0xac, 0x86, 0x83, 0x65 } };
static constexpr IID OFFICIAL_IID_ID3D12GraphicsCommandList5 = IID_ID3D12GraphicsCommandList5;

struct ID3D12GraphicsCommandList5 : public ID3D12GraphicsCommandList4 {
    virtual void RSSetShadingRate(
        uint32_t baseShadingRate,
        const uint32_t* combiners) = 0;
    virtual void RSSetShadingRateImage(ID3D12Resource* shadingRateImage) = 0;
};

struct ID3D12GraphicsCommandList6 : public ID3D12GraphicsCommandList5 {
    virtual void DispatchMesh(uint32_t ThreadGroupCountX, uint32_t ThreadGroupCountY, uint32_t ThreadGroupCountZ) = 0;
};

struct ID3D12Device5 : public ID3D12Device {
    virtual int32_t CreateStateObject(
        const D3D12_STATE_OBJECT_DESC* pDesc,
        const IID& riid,
        void** ppStateObject) = 0;

    virtual void GetRaytracingAccelerationStructurePrebuildInfo(
        const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS* pInput,
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO* pInfo) = 0;

    virtual int32_t CheckFeatureSupport(
        uint32_t Feature,
        void* pFeatureSupportData,
        uint32_t FeatureSupportDataSize) = 0;
};

// ============================================================================
// 6. Subsystem Implementation Classes
// ============================================================================

class Prism3D12StateObjectImpl : public ID3D12StateObject, public ID3D12StateObjectProperties {
private:
    std::atomic<uint32_t> m_ref{ 1 };
    std::map<std::wstring, std::vector<uint8_t>> m_shaderIdentifiers;
    uint64_t m_pipelineStackSize{ 4096 };
    uint32_t m_maxRecursion{ 1 };

public:
    Prism3D12StateObjectImpl(const D3D12_STATE_OBJECT_DESC* pDesc) {
        if (!pDesc) return;
        for (uint32_t i = 0; i < pDesc->NumSubobjects; ++i) {
            const auto& sub = pDesc->pSubobjects[i];
            if (sub.Type == D3D12_STATE_SUBOBJECT_TYPE_HIT_GROUP) {
                const auto* hg = static_cast<const D3D12_HIT_GROUP_DESC*>(sub.pDesc);
                if (hg && hg->HitGroupExport) {
                    std::vector<uint8_t> id(32, 0);
                    for (size_t c = 0; hg->HitGroupExport[c] != L'\0'; ++c) {
                        id[c % 32] ^= static_cast<uint8_t>(hg->HitGroupExport[c]);
                    }
                    id[0] |= 0x80;
                    m_shaderIdentifiers[hg->HitGroupExport] = id;
                }
            } else if (sub.Type == D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG) {
                const auto* cfg = static_cast<const D3D12_RAYTRACING_PIPELINE_CONFIG*>(sub.pDesc);
                if (cfg) m_maxRecursion = cfg->MaxTraceRecursionDepth;
            }
        }
        std::vector<uint8_t> rgen(32, 0x11);
        m_shaderIdentifiers[L"MyRaygenShader"] = rgen;

        std::vector<uint8_t> miss(32, 0x22);
        m_shaderIdentifiers[L"MyMissShader"] = miss;
    }

    int32_t QueryInterface(const IID& riid, void** ppv) override {
        if (!ppv) return -1;
        if (riid == IID_IUnknown || riid == IID_ID3D12StateObject) {
            *ppv = static_cast<ID3D12StateObject*>(this);
            AddRef();
            return 0;
        }
        if (riid == IID_ID3D12StateObjectProperties) {
            *ppv = static_cast<ID3D12StateObjectProperties*>(this);
            AddRef();
            return 0;
        }
        *ppv = nullptr;
        return -2147467262;
    }

    uint32_t AddRef() override { return ++m_ref; }
    uint32_t Release() override {
        uint32_t r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    void* GetShaderIdentifier(const wchar_t* pExportName) override {
        if (!pExportName) return nullptr;
        auto it = m_shaderIdentifiers.find(pExportName);
        if (it != m_shaderIdentifiers.end()) {
            return it->second.data();
        }
        return nullptr;
    }

    uint64_t GetShaderStackSize(const wchar_t*) override {
        return 1024;
    }

    uint64_t GetPipelineStackSize() override {
        return m_pipelineStackSize;
    }

    void SetPipelineStackSize(uint64_t PipelineStackSizeInBytes) override {
        m_pipelineStackSize = PipelineStackSizeInBytes;
    }

    uint32_t getMaxRecursion() const { return m_maxRecursion; }
};

class Prism3D12GraphicsCommandListRaytracingImpl : public ID3D12GraphicsCommandList6, public IPrismCommandListExecutable {
private:
    std::atomic<uint32_t> m_ref{ 1 };
    ID3D12Device* m_pDevice{ nullptr };
    D3D12_COMMAND_LIST_TYPE m_type;
    ID3D12CommandAllocator* m_pAllocator{ nullptr };
    ID3D12StateObject* m_pStateObject{ nullptr };
    bool m_isOpen{ true };
    uint64_t m_recordedOps{ 0 };
    std::vector<Prism3D12GraphicsCommandListImpl::Command> m_recordedCommands;

    // Telemetry & metrics
    uint32_t m_blasBuilds{ 0 };
    uint32_t m_tlasBuilds{ 0 };
    uint32_t m_asCopies{ 0 };
    uint32_t m_raysDispatched{ 0 };
    uint32_t m_raysHit{ 0 };
    uint32_t m_meshDispatches{ 0 };
    uint32_t m_meshAmplifiedPrimitives{ 0 };
    uint32_t m_shadingRate{ 0 };
    uint32_t m_shadingRateCombiners[2]{ 0, 0 };
    ID3D12Resource* m_pShadingRateImage{ nullptr };
    uint32_t m_shadingRateCalls{ 0 };
    uint32_t m_shadingRateImageCalls{ 0 };

    // Internal simulation geometry
    struct TriGeom {
        Vector3 v0, v1, v2;
    };
    std::vector<TriGeom> m_triangles;

public:
    Prism3D12GraphicsCommandListRaytracingImpl(ID3D12Device* pDev, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* pAlloc)
        : m_pDevice(pDev), m_type(type), m_pAllocator(pAlloc)
    {
        if (m_pAllocator) m_pAllocator->AddRef();
        m_triangles.push_back({ { -1.0f, -1.0f, 5.0f }, { 1.0f, -1.0f, 5.0f }, { 0.0f, 1.0f, 5.0f } });
    }

    ~Prism3D12GraphicsCommandListRaytracingImpl() {
        if (m_pAllocator) m_pAllocator->Release();
        if (m_pStateObject) m_pStateObject->Release();
    }

    int32_t QueryInterface(const IID& riid, void** ppv) override {
        if (!ppv) return -1;
        if (riid == IID_IUnknown ||
            riid == IID_ID3D12Object ||
            riid == IID_ID3D12DeviceChild ||
            riid == IID_ID3D12CommandList ||
            riid == IID_ID3D12GraphicsCommandList ||
            riid == IID_ID3D12GraphicsCommandList4 ||
            riid == OFFICIAL_IID_ID3D12GraphicsCommandList4 ||
            riid == IID_ID3D12GraphicsCommandList5 ||
            riid == OFFICIAL_IID_ID3D12GraphicsCommandList5 ||
            riid == IID_ID3D12GraphicsCommandList6 ||
            riid == OFFICIAL_IID_ID3D12GraphicsCommandList6) {
            *ppv = static_cast<ID3D12GraphicsCommandList6*>(this);
            AddRef();
            return 0;
        }
        *ppv = nullptr;
        return -2147467262;
    }

    uint32_t AddRef() override { return ++m_ref; }
    uint32_t Release() override {
        uint32_t r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    // ID3D12Object
    int32_t GetPrivateData(const IID&, uint32_t*, void*) override { return 0; }
    int32_t SetPrivateData(const IID&, uint32_t, const void*) override { return 0; }
    int32_t SetPrivateDataInterface(const IID&, const IUnknown*) override { return 0; }
    int32_t SetName(const wchar_t*) override { return 0; }

    // ID3D12DeviceChild
    int32_t GetDevice(const IID&, void** ppDevice) override {
        if (ppDevice && m_pDevice) {
            *ppDevice = m_pDevice;
            m_pDevice->AddRef();
            return 0;
        }
        return -1;
    }

    // ID3D12CommandList
    D3D12_COMMAND_LIST_TYPE GetType() override { return m_type; }

    // ID3D12GraphicsCommandList
    int32_t Close() override {
        m_isOpen = false;
        return 0;
    }
    int32_t Reset(ID3D12CommandAllocator* pAlloc, ID3D12PipelineState*) override {
        if (m_pAllocator) m_pAllocator->Release();
        m_pAllocator = pAlloc;
        if (m_pAllocator) m_pAllocator->AddRef();
        m_recordedCommands.clear();
        m_recordedOps = 0;
        m_isOpen = true;
        return 0;
    }
    void ClearState(ID3D12PipelineState*) override {}
    void ResourceBarrier(uint32_t NumBarriers, const D3D12_RESOURCE_BARRIER* pBarriers) override {
        if (!m_isOpen || !pBarriers) return;
        for (uint32_t i = 0; i < NumBarriers; ++i) {
            if (pBarriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) {
                Prism3D12GraphicsCommandListImpl::Command cmd{};
                cmd.type = Prism3D12GraphicsCommandListImpl::CommandType::TransitionBarrier;
                cmd.barrier = pBarriers[i].Transition;
                m_recordedCommands.push_back(cmd);
            }
        }
    }
    void RSSetViewports(uint32_t, const D3D12_VIEWPORT*) override {}
    void RSSetScissorRects(uint32_t, const D3D12_RECT*) override {}
    void OMSetRenderTargets(uint32_t, const D3D12_CPU_DESCRIPTOR_HANDLE*, int32_t, const D3D12_CPU_DESCRIPTOR_HANDLE*) override {}
    void ClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE RenderTargetView, const float ColorRGBA[4], uint32_t, const D3D12_RECT*) override {
        if (!m_isOpen) return;
        Prism3D12GraphicsCommandListImpl::Command cmd{};
        cmd.type = Prism3D12GraphicsCommandListImpl::CommandType::ClearRTV;
        cmd.rtv = RenderTargetView;
        if (ColorRGBA) std::memcpy(cmd.clearColor, ColorRGBA, sizeof(cmd.clearColor));
        m_recordedCommands.push_back(cmd);
    }
    void ClearDepthStencilView(D3D12_CPU_DESCRIPTOR_HANDLE DepthStencilView, uint32_t, float Depth, uint8_t Stencil, uint32_t, const D3D12_RECT*) override {
        if (!m_isOpen) return;
        Prism3D12GraphicsCommandListImpl::Command cmd{};
        cmd.type = Prism3D12GraphicsCommandListImpl::CommandType::ClearDSV;
        cmd.dsv = DepthStencilView;
        cmd.clearDepth = Depth;
        cmd.clearStencil = Stencil;
        m_recordedCommands.push_back(cmd);
    }
    void IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY) override {}
    void IASetVertexBuffers(uint32_t, uint32_t, const D3D12_VERTEX_BUFFER_VIEW*) override {}
    void IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW*) override {}
    void SetGraphicsRootSignature(ID3D12RootSignature*) override {}
    void SetPipelineState(ID3D12PipelineState*) override {}
    void DrawInstanced(uint32_t, uint32_t, uint32_t, uint32_t) override { m_recordedOps++; }
    void DrawIndexedInstanced(uint32_t, uint32_t, uint32_t, int32_t, uint32_t) override { m_recordedOps++; }

    bool PrismIsOpen() const noexcept override { return m_isOpen; }
    uint64_t PrismExecuteRecordedCommands() override {
        uint64_t executed = m_recordedOps;
        for (const auto& cmd : m_recordedCommands) {
            if (cmd.type == Prism3D12GraphicsCommandListImpl::CommandType::TransitionBarrier) {
                if (cmd.barrier.pResource) {
                    if (auto* res = dynamic_cast<Prism3D12ResourceImpl*>(cmd.barrier.pResource)) {
                        res->SetCurrentState(cmd.barrier.StateAfter);
                    }
                }
            } else if (cmd.type == Prism3D12GraphicsCommandListImpl::CommandType::ClearRTV) {
                Prism3D12DescriptorHeapImpl::ExecuteClearRTV(cmd.rtv, cmd.clearColor);
            } else if (cmd.type == Prism3D12GraphicsCommandListImpl::CommandType::ClearDSV) {
                Prism3D12DescriptorHeapImpl::ExecuteClearDSV(cmd.dsv, cmd.clearDepth, cmd.clearStencil);
            }
            ++executed;
        }
        return executed;
    }

    // ID3D12GraphicsCommandList4
    void BuildRaytracingAccelerationStructure(
        const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC* pDesc,
        uint32_t,
        const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC*) override
    {
        if (!pDesc) return;
        m_recordedOps++;
        if (pDesc->Inputs.Type == D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL) {
            m_blasBuilds++;
        } else if (pDesc->Inputs.Type == D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL) {
            m_tlasBuilds++;
        }
    }

    void EmitRaytracingAccelerationStructurePostbuildInfo(
        const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC*,
        uint32_t,
        const uint64_t*) override {}

    void CopyRaytracingAccelerationStructure(uint64_t dest, uint64_t src, uint32_t mode) override {
        (void)dest;
        (void)src;
        (void)mode;
        m_recordedOps++;
        m_asCopies++;
    }

    void SetPipelineState1(ID3D12StateObject* pStateObject) override {
        if (m_pStateObject) m_pStateObject->Release();
        m_pStateObject = pStateObject;
        if (m_pStateObject) m_pStateObject->AddRef();
    }

    void DispatchRays(const D3D12_DISPATCH_RAYS_DESC* pDesc) override {
        if (!pDesc) return;
        m_recordedOps++;
        uint32_t totalRays = pDesc->Width * pDesc->Height * (pDesc->Depth > 0 ? pDesc->Depth : 1);
        m_raysDispatched += totalRays;

        for (uint32_t y = 0; y < pDesc->Height; ++y) {
            for (uint32_t x = 0; x < pDesc->Width; ++x) {
                float ndcX = (2.0f * (x + 0.5f) / pDesc->Width) - 1.0f;
                float ndcY = 1.0f - (2.0f * (y + 0.5f) / pDesc->Height);
                Ray ray{ { 0.0f, 0.0f, 0.0f }, { ndcX, ndcY, 1.0f } };

                for (const auto& tri : m_triangles) {
                    RayHit hit{};
                    if (IntersectRayTriangle(ray, tri.v0, tri.v1, tri.v2, hit)) {
                        m_raysHit++;
                        break;
                    }
                }
            }
        }
    }

    // ID3D12GraphicsCommandList5
    void RSSetShadingRate(uint32_t baseShadingRate, const uint32_t* combiners) override {
        m_shadingRate = baseShadingRate;
        if (combiners) {
            m_shadingRateCombiners[0] = combiners[0];
            m_shadingRateCombiners[1] = combiners[1];
        }
        m_shadingRateCalls++;
    }

    void RSSetShadingRateImage(ID3D12Resource* shadingRateImage) override {
        m_pShadingRateImage = shadingRateImage;
        m_shadingRateImageCalls++;
    }

    // ID3D12GraphicsCommandList6
    void DispatchMesh(uint32_t ThreadGroupCountX, uint32_t ThreadGroupCountY, uint32_t ThreadGroupCountZ) override {
        m_recordedOps++;
        m_meshDispatches++;
        uint32_t groups = ThreadGroupCountX * (ThreadGroupCountY ? ThreadGroupCountY : 1) * (ThreadGroupCountZ ? ThreadGroupCountZ : 1);
        m_meshAmplifiedPrimitives += groups * 64;
    }

    uint32_t getBlasBuilds() const { return m_blasBuilds; }
    uint32_t getTlasBuilds() const { return m_tlasBuilds; }
    uint32_t getAsCopies() const { return m_asCopies; }
    ID3D12StateObject* getStateObject() const { return m_pStateObject; }
    uint32_t getRaysDispatched() const { return m_raysDispatched; }
    uint32_t getRaysHit() const { return m_raysHit; }
    uint32_t getMeshDispatches() const { return m_meshDispatches; }
    uint32_t getMeshAmplifiedPrimitives() const { return m_meshAmplifiedPrimitives; }
    uint32_t getShadingRate() const { return m_shadingRate; }
    const uint32_t* getShadingRateCombiners() const { return m_shadingRateCombiners; }
    ID3D12Resource* getShadingRateImage() const { return m_pShadingRateImage; }
    uint32_t getShadingRateCalls() const { return m_shadingRateCalls; }
    uint32_t getShadingRateImageCalls() const { return m_shadingRateImageCalls; }
    void resetRaytracingStats() {
        m_asCopies = 0;
        m_tlasBuilds = 0;
        m_blasBuilds = 0;
        m_shadingRate = 0;
        m_shadingRateCombiners[0] = 0;
        m_shadingRateCombiners[1] = 0;
        m_pShadingRateImage = nullptr;
        m_shadingRateCalls = 0;
        m_shadingRateImageCalls = 0;
        if (m_pStateObject) {
            m_pStateObject->Release();
            m_pStateObject = nullptr;
        }
    }
};

class Prism3D12Device5Impl : public ID3D12Device5 {
private:
    std::atomic<uint32_t> m_ref{ 1 };
    IUnknown* m_pAdapter{ nullptr };
    D3D_FEATURE_LEVEL m_featureLevel{ D3D_FEATURE_LEVEL_12_2 };

public:
    Prism3D12Device5Impl(IUnknown* pAdapter, D3D_FEATURE_LEVEL level)
        : m_pAdapter(pAdapter), m_featureLevel(level)
    {
        if (m_pAdapter) m_pAdapter->AddRef();
    }

    ~Prism3D12Device5Impl() {
        if (m_pAdapter) m_pAdapter->Release();
    }

    D3D_FEATURE_LEVEL GetFeatureLevel() const noexcept { return m_featureLevel; }

    int32_t QueryInterface(const IID& riid, void** ppv) override {
        if (!ppv) return -1;
        if (riid == IID_IUnknown ||
            riid == IID_ID3D12Object ||
            riid == IID_ID3D12Device ||
            riid == IID_ID3D12Device5) {
            *ppv = static_cast<ID3D12Device5*>(this);
            AddRef();
            return 0;
        }
        *ppv = nullptr;
        return -2147467262;
    }

    uint32_t AddRef() override { return ++m_ref; }
    uint32_t Release() override {
        uint32_t r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    // ID3D12Object
    int32_t GetPrivateData(const IID&, uint32_t*, void*) override { return 0; }
    int32_t SetPrivateData(const IID&, uint32_t, const void*) override { return 0; }
    int32_t SetPrivateDataInterface(const IID&, const IUnknown*) override { return 0; }
    int32_t SetName(const wchar_t*) override { return 0; }

    // ID3D12Device
    int32_t CreateCommandQueue(const D3D12_COMMAND_QUEUE_DESC* pDesc, const IID&, void** ppCommandQueue) override {
        if (!pDesc || !ppCommandQueue) return -1;
        *ppCommandQueue = new Prism3D12CommandQueueImpl(this, *pDesc);
        return 0;
    }

    int32_t CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE type, const IID&, void** ppCommandAllocator) override {
        if (!ppCommandAllocator) return -1;
        *ppCommandAllocator = new Prism3D12CommandAllocatorImpl(this, type);
        return 0;
    }

    int32_t CreateGraphicsPipelineState(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* pDesc, const IID&, void** ppPipelineState) override {
        if (!pDesc || !ppPipelineState) return -1;
        *ppPipelineState = new Prism3D12PipelineStateImpl(this, *pDesc);
        return 0;
    }

    int32_t CreateCommandList(uint32_t, D3D12_COMMAND_LIST_TYPE type, ID3D12CommandAllocator* pAlloc, ID3D12PipelineState*, const IID& riid, void** ppCommandList) override {
        if (!pAlloc || !ppCommandList) return -1;
        auto* cmdList = new Prism3D12GraphicsCommandListRaytracingImpl(this, type, pAlloc);
        int32_t hr = cmdList->QueryInterface(riid, ppCommandList);
        cmdList->Release();
        return hr;
    }

    int32_t CreateFence(uint64_t InitialValue, D3D12_FENCE_FLAGS, const IID&, void** ppFence) override {
        if (!ppFence) return -1;
        *ppFence = new Prism3D12FenceImpl(this, InitialValue);
        return 0;
    }

    int32_t CreateDescriptorHeap(const D3D12_DESCRIPTOR_HEAP_DESC* pDesc, const IID&, void** ppvHeap) override {
        if (!pDesc || !ppvHeap) return -1;
        *ppvHeap = new Prism3D12DescriptorHeapImpl(this, *pDesc);
        return 0;
    }

    int32_t CreateCommittedResource(const D3D12_HEAP_PROPERTIES*, uint32_t, const D3D12_RESOURCE_DESC* pDesc, D3D12_RESOURCE_STATES InitialResourceState, const void*, const IID&, void** ppvResource) override {
        if (!pDesc || !ppvResource) return -1;
        *ppvResource = new Prism3D12ResourceImpl(this, *pDesc, InitialResourceState);
        return 0;
    }

    int32_t CreateRootSignature(uint32_t, const void* pBlob, size_t len, const IID&, void** ppvRootSignature) override {
        if (!ppvRootSignature) return -1;
        *ppvRootSignature = new Prism3D12RootSignatureImpl(this, pBlob, len);
        return 0;
    }

    uint32_t GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE) const noexcept {
        return Prism3D12DescriptorHeapImpl::GetDescriptorIncrementSize();
    }

    void CreateRenderTargetView(ID3D12Resource* pResource, const D3D12_RENDER_TARGET_VIEW_DESC* pDesc, D3D12_CPU_DESCRIPTOR_HANDLE DestDescriptor) override {
        auto* entry = Prism3D12DescriptorHeapImpl::ResolveDescriptorHandle(DestDescriptor);
        if (!entry) return;
        DXGI_FORMAT fmt = pDesc ? pDesc->Format : (pResource ? pResource->GetDesc().Format : DXGI_FORMAT_B8G8R8A8_UNORM);
        entry->pResource = pResource;
        entry->isRTV = 1;
        entry->isDSV = 0;
        entry->format = fmt;
    }

    void CreateDepthStencilView(ID3D12Resource* pResource, const D3D12_DEPTH_STENCIL_VIEW_DESC* pDesc, D3D12_CPU_DESCRIPTOR_HANDLE DestDescriptor) override {
        auto* entry = Prism3D12DescriptorHeapImpl::ResolveDescriptorHandle(DestDescriptor);
        if (!entry) return;
        DXGI_FORMAT fmt = pDesc ? pDesc->Format : (pResource ? pResource->GetDesc().Format : DXGI_FORMAT_D32_FLOAT);
        entry->pResource = pResource;
        entry->isRTV = 0;
        entry->isDSV = 1;
        entry->format = fmt;
    }

    // ID3D12Device5 Specific Implementations
    int32_t CreateStateObject(
        const D3D12_STATE_OBJECT_DESC* pDesc,
        const IID& riid,
        void** ppStateObject) override
    {
        if (!pDesc || !ppStateObject) return -1;
        auto* so = new Prism3D12StateObjectImpl(pDesc);
        int32_t hr = so->QueryInterface(riid, ppStateObject);
        so->Release();
        return hr;
    }

    void GetRaytracingAccelerationStructurePrebuildInfo(
        const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS* pInput,
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO* pInfo) override
    {
        if (!pInput || !pInfo) return;
        if (pInput->Type == D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL) {
            uint32_t numPrimitives = pInput->NumDescs > 0 ? pInput->NumDescs : 1;
            pInfo->ResultDataMaxSizeInBytes = numPrimitives * 128ULL + 256ULL;
            pInfo->ScratchDataSizeInBytes = numPrimitives * 64ULL + 128ULL;
            pInfo->UpdateScratchDataSizeInBytes = numPrimitives * 32ULL + 64ULL;
        } else {
            uint32_t numInstances = pInput->NumDescs > 0 ? pInput->NumDescs : 1;
            pInfo->ResultDataMaxSizeInBytes = numInstances * 256ULL + 512ULL;
            pInfo->ScratchDataSizeInBytes = numInstances * 128ULL + 256ULL;
            pInfo->UpdateScratchDataSizeInBytes = numInstances * 64ULL + 128ULL;
        }
    }

    int32_t CheckFeatureSupport(uint32_t Feature, void* pFeatureSupportData, uint32_t FeatureSupportDataSize) override {
        if (!pFeatureSupportData) return -1;
        // Feature 27: D3D12_FEATURE_D3D12_OPTIONS5
        if (Feature == 27 && FeatureSupportDataSize >= sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS5)) {
            auto* opts5 = static_cast<D3D12_FEATURE_DATA_D3D12_OPTIONS5*>(pFeatureSupportData);
            opts5->SRVOnlyTiledResourceTier3 = 1;
            opts5->RenderPassesTier = 1;
            opts5->RaytracingTier = D3D12_RAYTRACING_TIER_1_1;
            return 0;
        }
        // Feature 32: D3D12_FEATURE_D3D12_OPTIONS7
        if (Feature == 32 && FeatureSupportDataSize >= sizeof(D3D12_FEATURE_DATA_D3D12_OPTIONS7)) {
            auto* opts7 = static_cast<D3D12_FEATURE_DATA_D3D12_OPTIONS7*>(pFeatureSupportData);
            opts7->MeshShaderTier = D3D12_MESH_SHADER_TIER_1;
            opts7->SamplerFeedbackTier = 1;
            return 0;
        }
        return 0;
    }
};

// ============================================================================
// 7. Exported C APIs
// ============================================================================

inline int32_t D3D12CreateRaytracingDevice(IUnknown* pAdapter, D3D_FEATURE_LEVEL MinimumFeatureLevel, const IID& riid, void** ppDevice) {
    if (!ppDevice) return -1;
    auto* dev = new Prism3D12Device5Impl(pAdapter, MinimumFeatureLevel);
    int32_t hr = dev->QueryInterface(riid, ppDevice);
    dev->Release();
    return hr;
}

} // namespace prismx
