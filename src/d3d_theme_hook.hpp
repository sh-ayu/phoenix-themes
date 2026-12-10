#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3d11shader.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <algorithm>
#include <iterator>
#include <atomic>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../third_party/minhook/include/MinHook.h"
#include "theme_css.hpp"
#include "wallpaper_d3d.hpp"

namespace phoenix_d3d {

// Verified against Windows SDK 10.0.26100.0 (um/d3d11.h, um/d3d11_1.h, um/d3d10.h, shared/dxgi.h, shared/dxgi1_2.h):
// ID3D11Device:         [3] CreateBuffer, [12] CreateVertexShader, [40] GetImmediateContext
// ID3D11DeviceContext:  [11] VSSetShader, [14] Map, [15] Unmap, [21] DrawInstanced,
//                       [25] VSSetShaderResources, [48] UpdateSubresource, [50] ClearRenderTargetView
// ID3D11DeviceContext1: [132] ClearView
// ID3D10Multithread:    [5] SetMultithreadProtected
// IDXGIFactory2:        [15] CreateSwapChainForHwnd, [24] CreateSwapChainForComposition
// IDXGISwapChain:       [8] Present
constexpr size_t kIdxDevCreateBuffer = 3;
constexpr size_t kIdxDevCreateVertexShader = 12;
constexpr size_t kIdxDevGetImmediateContext = 40;
constexpr size_t kIdxCtxVSSetShader = 11;
constexpr size_t kIdxCtxMap = 14;
constexpr size_t kIdxCtxUnmap = 15;
constexpr size_t kIdxCtxDrawInstanced = 21;
constexpr size_t kIdxCtxVSSetShaderResources = 25;
constexpr size_t kIdxCtxUpdateSubresource = 48;
constexpr size_t kIdxCtxClearRenderTargetView = 50;
constexpr size_t kIdxCtx1ClearView = 132;
constexpr size_t kIdxMtSetMultithreadProtected = 5;
constexpr size_t kIdxFactoryCreateSwapChain = 10;  // IDXGIFactory::CreateSwapChain
constexpr size_t kIdxFactoryCreateSwapChainForHwnd = 15;
constexpr size_t kIdxFactoryCreateSwapChainForComposition = 24;
constexpr size_t kIdxSwapChainPresent = 8;

constexpr size_t kMaxDetourSlots = 16;

using LogFn = void (*)(const std::string&);

struct QuadLayout {
    UINT stride = 160;
    UINT offBounds = 8;
    UINT offContentMask = 24;
    UINT offBgTag = 40;
    UINT offBgSolid = 48;
    UINT offBgColor0 = 68;
    UINT offBgColor1 = 88;
    UINT offBorderColor = 112;
    UINT offCornerRadii = 128;
    UINT offBorderWidths = 144;
    UINT offOrder = 0;
    bool hasOrder = false;
    bool hasBorderWidths = false;
    bool reflected = false;
};

struct MonoLayout {
    UINT stride = 112;
    UINT offColor = 72;
    bool reflected = false;
};

struct PolyLayout {
    UINT stride = 96;
    UINT offOpacity = 44;
    UINT offBounds = 48;
    UINT offTileSize = 32;  // tile.bounds.size: the image's size in its texture
    bool reflected = false;
};

struct ShadowLayout {
    UINT stride = 0;
    UINT offBounds = 0;
    UINT offColor = 0;
    UINT offBlur = 0;
    bool hasBlur = false;
    bool reflected = false;
};

enum class BufferKind : uint8_t {
    Unknown = 0,
    Quads = 1,
    MonoSprites = 2,
    Shadows = 3,
    Constants = 4,  // small constant buffers (GPUI's batch parameters)
    PolySprites = 5,  // images: avatars, emoji, a call view's background
};

struct ActiveMapKey {
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11Resource* res = nullptr;
    UINT subresource = 0;

    bool operator==(const ActiveMapKey& o) const {
        return ctx == o.ctx && res == o.res && subresource == o.subresource;
    }
};

struct ActiveMapKeyHash {
    size_t operator()(const ActiveMapKey& k) const {
        size_t h1 = std::hash<void*>{}(k.ctx);
        size_t h2 = std::hash<void*>{}(k.res);
        size_t h3 = std::hash<UINT>{}(k.subresource);
        return h1 ^ (h2 * 2654435761ULL) ^ (h3 * 40503ULL);
    }
};

struct ActiveMap {
    D3D11_MAPPED_SUBRESOURCE realMapped{};
    std::vector<uint8_t> staging;
    BufferKind kind = BufferKind::Unknown;
    UINT byteWidth = 0;
};

using PFN_D3D11CreateDevice = HRESULT(WINAPI*)(
    IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
    ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);

using PFN_CreateBuffer = HRESULT(STDMETHODCALLTYPE*)(
    ID3D11Device*, const D3D11_BUFFER_DESC*, const D3D11_SUBRESOURCE_DATA*, ID3D11Buffer**);
using PFN_CreateVertexShader = HRESULT(STDMETHODCALLTYPE*)(
    ID3D11Device*, const void*, SIZE_T, ID3D11ClassLinkage*, ID3D11VertexShader**);
using PFN_GetImmediateContext = void(STDMETHODCALLTYPE*)(
    ID3D11Device*, ID3D11DeviceContext**);

using PFN_VSSetShader = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11VertexShader*, ID3D11ClassInstance* const*, UINT);
using PFN_Map = HRESULT(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11Resource*, UINT, D3D11_MAP, UINT, D3D11_MAPPED_SUBRESOURCE*);
using PFN_Unmap = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11Resource*, UINT);
using PFN_VSSetShaderResources = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, UINT, UINT, ID3D11ShaderResourceView* const*);
using PFN_DrawInstanced = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, UINT, UINT, UINT, UINT);
using PFN_UpdateSubresource = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11Resource*, UINT, const D3D11_BOX*, const void*, UINT, UINT);
using PFN_ClearRenderTargetView = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext*, ID3D11RenderTargetView*, const FLOAT[4]);
using PFN_ClearView = void(STDMETHODCALLTYPE*)(
    ID3D11DeviceContext1*, ID3D11View*, const FLOAT[4], const D3D11_RECT*, UINT);
using PFN_SetMultithreadProtected = BOOL(STDMETHODCALLTYPE*)(
    IUnknown*, BOOL);
using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
using PFN_CreateDXGIFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
using PFN_CreateSwapChainForHwnd = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using PFN_CreateSwapChainForComposition = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
using PFN_CreateSwapChain = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using PFN_SwapChainPresent = HRESULT(STDMETHODCALLTYPE*)(
    IDXGISwapChain*, UINT, UINT);

using PFN_D3DReflect = HRESULT(WINAPI*)(LPCVOID, SIZE_T, REFIID, void**);

struct DevOrigVtbl {
    PFN_CreateBuffer createBuffer = nullptr;
    PFN_CreateVertexShader createVertexShader = nullptr;
    PFN_GetImmediateContext getImmediateContext = nullptr;
};

struct FactoryOrigVtbl {
    PFN_CreateSwapChain createLegacy = nullptr;
    PFN_CreateSwapChainForHwnd createForHwnd = nullptr;
    PFN_CreateSwapChainForComposition createForComp = nullptr;
};

namespace detail {

// Unified RAII re-entrancy guard across ALL D3D11 hooks (prevents ClearView->ClearRTV double draw
// and ensures RenderWallpaperToRtv internal D3D calls never re-enter our detours).
inline thread_local int g_hookDepth = 0;

struct HookDepthGuard {
    HookDepthGuard() { ++g_hookDepth; }
    ~HookDepthGuard() { --g_hookDepth; }
};

inline SRWLOCK g_d3dLock = SRWLOCK_INIT;
inline SRWLOCK g_themeLock = SRWLOCK_INIT;
inline LogFn g_log = nullptr;
inline bool g_mhInitialized = false;

inline PFN_D3D11CreateDevice g_origD3D11CreateDevice = nullptr;
inline PFN_CreateDXGIFactory1 g_origCreateDXGIFactory1 = nullptr;
inline PFN_CreateDXGIFactory2 g_origCreateDXGIFactory2 = nullptr;

inline std::unordered_map<void**, DevOrigVtbl> g_devOrigs;
inline std::unordered_map<void**, PFN_SetMultithreadProtected> g_mtOrigs;
inline std::unordered_map<void**, FactoryOrigVtbl> g_factoryOrigs;
inline std::unordered_map<void**, PFN_SwapChainPresent> g_presentOrigs;

// MinHook detour slot tables for d3d11.dll CContext methods (immune to CContext vtable rewrites!)
inline std::unordered_set<void*> g_hookedMapFns;
inline std::unordered_set<void*> g_hookedUnmapFns;
inline std::unordered_set<void*> g_hookedVsFns;
inline std::unordered_set<void*> g_hookedSrvFns;
inline std::unordered_set<void*> g_hookedClearFns;
inline std::unordered_set<void*> g_hookedClearViewFns;
inline std::unordered_set<void*> g_hookedDrawInstFns;
inline std::unordered_set<void*> g_hookedUpdateSubFns;
inline std::unordered_set<void*> g_failedHookFns;

inline std::atomic<PFN_Map> g_mapOrigs[kMaxDetourSlots] = {};
inline std::atomic<PFN_Unmap> g_unmapOrigs[kMaxDetourSlots] = {};
inline std::atomic<PFN_VSSetShader> g_vsOrigs[kMaxDetourSlots] = {};
inline std::atomic<PFN_VSSetShaderResources> g_srvOrigs[kMaxDetourSlots] = {};
inline std::atomic<PFN_ClearRenderTargetView> g_clearOrigs[kMaxDetourSlots] = {};
inline std::atomic<PFN_ClearView> g_clearViewOrigs[kMaxDetourSlots] = {};
inline std::atomic<PFN_DrawInstanced> g_drawInstOrigs[kMaxDetourSlots] = {};
inline size_t g_drawInstCount = 0;
inline std::atomic<PFN_UpdateSubresource> g_updateSubOrigs[kMaxDetourSlots] = {};
inline size_t g_updateSubCount = 0;
inline size_t g_mapCount = 0;
inline size_t g_unmapCount = 0;
inline size_t g_vsCount = 0;
inline size_t g_srvCount = 0;
inline size_t g_clearCount = 0;
inline size_t g_clearViewCount = 0;
inline volatile LONG g_loggedClearView = 0;

// Protected by g_d3dLock
inline QuadLayout g_quadLayout;
inline MonoLayout g_monoLayout;
inline PolyLayout g_polyLayout;
inline ShadowLayout g_shadowLayout;

inline std::unordered_map<ID3D11VertexShader*, BufferKind> g_vsKinds;
inline std::unordered_map<ID3D11DeviceContext*, BufferKind> g_boundVsKind;
inline std::unordered_map<ID3D11Resource*, UINT> g_monoBufferByteWidths;
inline std::unordered_map<ID3D11Resource*, UINT> g_shadowBufferByteWidths;
inline std::unordered_map<ID3D11Resource*, UINT> g_polyBufferByteWidths;
inline std::unordered_map<ActiveMapKey, ActiveMap, ActiveMapKeyHash> g_activeMaps;

inline phoenix_theme::Theme g_theme;
inline float g_effectiveWallpaperOpacity = 0.35f;
inline volatile LONG g_diagQuadLogs = 0;

// The "Diag:" lines (and the pixel reads and traces behind some of them) were
// for finding out how GPUI draws; set this to true to get them back.
inline bool g_diagnostics = false;

// Per-swapchain backbuffer tracking: evicts stale backbuffer pointers on ResizeBuffers so
// recycled addresses can never be misclassified as a swapchain backbuffer.
inline std::unordered_map<IDXGISwapChain*, ID3D11Resource*> g_swapChainCurrentBB;
inline std::unordered_set<ID3D11Resource*> g_swapChainBackBuffers;
inline UINT g_viewportW = 0;
inline UINT g_viewportH = 0;

// Diagnostics: a bounded log of the render targets GPUI clears and the swap
// chains it makes, so a log shows why the wallpaper does or does not draw.
constexpr LONG kDiagClearLogMax = 0;  // 24 for diagnostics
constexpr LONG kDiagBackBufferLogMax = 6;
inline volatile LONG g_diagClearLogs = 0;
inline volatile LONG g_diagBackBufferLogs = 0;
inline std::unordered_set<ID3D11Resource*> g_diagLoggedTargets;  // protected by g_d3dLock
constexpr LONG kDiagLargeQuadLogMax = 0;  // 40 for diagnostics
inline volatile LONG g_diagLargeQuadLogs = 0;
inline volatile LONG g_loggedLayerClear = 0;

// What this render thread cleared last, so quad logs can say what they draw
// into: 0 unknown, 1 an offscreen target, 2 a layer surface, 3 the window.
inline thread_local int g_lastClearKind = 0;
inline const char* ClearKindName(int kind) {
    switch (kind) {
        case 1: return "offscreen";
        case 2: return "layer";
        case 3: return "window";
        default: return "unknown";
    }
}

// Layer surfaces are cleared to this while a wallpaper shows.
inline const FLOAT g_transparentClear[4] = {0.0f, 0.0f, 0.0f, 0.0f};

inline void Log(const std::string& msg) {
    if (!g_diagnostics && msg.compare(0, 5, "Diag:") == 0) return;
    if (g_log) g_log(msg);
}

inline void HookContextMethods(ID3D11DeviceContext* ctx);

inline void EnsureMinHookLocked() {
    if (!g_mhInitialized) {
        MH_STATUS st = MH_Initialize();
        if (st == MH_OK || st == MH_ERROR_ALREADY_INITIALIZED) {
            g_mhInitialized = true;
        }
    }
}

inline DevOrigVtbl GetDevOrig(ID3D11Device* self) {
    void** vtbl = *reinterpret_cast<void***>(self);
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_devOrigs.find(vtbl);
    DevOrigVtbl out = (it != g_devOrigs.end()) ? it->second : DevOrigVtbl{};
    ReleaseSRWLockShared(&g_d3dLock);
    return out;
}

inline QuadLayout GetQuadLayoutSnapshot() {
    AcquireSRWLockShared(&g_d3dLock);
    QuadLayout ql = g_quadLayout;
    ReleaseSRWLockShared(&g_d3dLock);
    return ql;
}

inline MonoLayout GetMonoLayoutSnapshot() {
    AcquireSRWLockShared(&g_d3dLock);
    MonoLayout ml = g_monoLayout;
    ReleaseSRWLockShared(&g_d3dLock);
    return ml;
}

inline PolyLayout GetPolyLayoutSnapshot() {
    AcquireSRWLockShared(&g_d3dLock);
    PolyLayout pl = g_polyLayout;
    ReleaseSRWLockShared(&g_d3dLock);
    return pl;
}

inline ShadowLayout GetShadowLayoutSnapshot() {
    AcquireSRWLockShared(&g_d3dLock);
    ShadowLayout sl = g_shadowLayout;
    ReleaseSRWLockShared(&g_d3dLock);
    return sl;
}

inline PFN_D3DReflect ResolveD3DReflect() {
    static const PFN_D3DReflect fn = []() -> PFN_D3DReflect {
        HMODULE mod = GetModuleHandleW(L"d3dcompiler_47.dll");
        if (!mod) mod = LoadLibraryW(L"d3dcompiler_47.dll");
        if (!mod) return nullptr;
        return reinterpret_cast<PFN_D3DReflect>(GetProcAddress(mod, "D3DReflect"));
    }();
    return fn;
}

inline bool FindMemberOffset(ID3D11ShaderReflectionType* type, const char* name, UINT& outOffset, ID3D11ShaderReflectionType** outSub = nullptr) {
    if (!type || !name) return false;
    D3D11_SHADER_TYPE_DESC td{};
    if (FAILED(type->GetDesc(&td))) return false;
    for (UINT i = 0; i < td.Members; ++i) {
        const char* mname = type->GetMemberTypeName(i);
        if (mname && strcmp(mname, name) == 0) {
            auto* sub = type->GetMemberTypeByIndex(i);
            D3D11_SHADER_TYPE_DESC mtd{};
            if (sub && SUCCEEDED(sub->GetDesc(&mtd))) {
                outOffset = mtd.Offset;
                if (outSub) *outSub = sub;
                return true;
            }
        }
    }
    return false;
}

inline bool InBounds(UINT stride, UINT off, UINT sz) {
    return off <= stride && (stride - off) >= sz;
}

// Whether GPUI's quad shader can draw a part of its quads from a view that
// starts at that part: it must find each quad by the instance number alone
// (SV_InstanceID, which starts at 0 in every draw) and take no offset from
// its constants. 1 yes, 0 no, -1 not known yet.
inline std::atomic<int> g_quadVsSplitSafe{-1};
inline volatile LONG g_loggedQuadVsInterface = 0;
// Where the quad shader finds the first quad of a batch: the constant buffer
// slot of BatchParams and the byte offset of batch_start_index in it.
inline std::atomic<int> g_quadBatchSlot{-1};
inline std::atomic<int> g_quadBatchOffset{-1};

inline bool NameLooksLikeOffset(const char* n) {
    if (!n) return false;
    std::string s(n);
    for (char& ch : s) ch = static_cast<char>((ch >= 'A' && ch <= 'Z') ? ch - 'A' + 'a' : ch);
    return s.find("offset") != std::string::npos || s.find("base") != std::string::npos ||
           s.find("first") != std::string::npos || s.find("start") != std::string::npos;
}

inline void AnalyzeQuadShaderInterface(ID3D11ShaderReflection* refl, const D3D11_SHADER_DESC& sdesc) {
    bool safe = true;
    std::string inputs;
    for (UINT i = 0; i < sdesc.InputParameters; ++i) {
        D3D11_SIGNATURE_PARAMETER_DESC pd{};
        if (FAILED(refl->GetInputParameterDesc(i, &pd))) {
            safe = false;
            continue;
        }
        if (!inputs.empty()) inputs += ", ";
        inputs += pd.SemanticName ? pd.SemanticName : "?";
        if (pd.SystemValueType != D3D_NAME_VERTEX_ID && pd.SystemValueType != D3D_NAME_INSTANCE_ID) safe = false;
    }
    std::string consts;
    int batchSlot = -1, batchOffset = -1;
    for (UINT i = 0; i < sdesc.ConstantBuffers; ++i) {
        auto* cb = refl->GetConstantBufferByIndex(i);
        D3D11_SHADER_BUFFER_DESC bd{};
        if (!cb || FAILED(cb->GetDesc(&bd))) continue;
        if (bd.Type != D3D_CT_CBUFFER && bd.Type != D3D_CT_TBUFFER) continue;
        consts += std::string(consts.empty() ? "" : "; ") + (bd.Name ? bd.Name : "?") + " {";
        const bool isBatch = bd.Name && strcmp(bd.Name, "BatchParams") == 0;
        for (UINT v = 0; v < bd.Variables; ++v) {
            auto* var = cb->GetVariableByIndex(v);
            D3D11_SHADER_VARIABLE_DESC vd{};
            if (!var || FAILED(var->GetDesc(&vd))) continue;
            consts += std::string(v ? ", " : "") + (vd.Name ? vd.Name : "?");
            if (isBatch && vd.Name && strcmp(vd.Name, "batch_start_index") == 0 && vd.Size >= 4) {
                batchOffset = static_cast<int>(vd.StartOffset);
                continue;  // read at every draw, see HandleDrawInstancedCommon
            }
            if (NameLooksLikeOffset(vd.Name)) safe = false;
        }
        consts += "}";
        if (isBatch) {
            D3D11_SHADER_INPUT_BIND_DESC ib{};
            if (SUCCEEDED(refl->GetResourceBindingDescByName("BatchParams", &ib))) batchSlot = static_cast<int>(ib.BindPoint);
        }
    }
    if ((batchSlot >= 0) != (batchOffset >= 0)) safe = false;  // found half of it
    // A part of a batch is drawn from a view of the quads that starts later; any
    // other buffer the shader reads per quad would not move along with it.
    std::string bound;
    UINT buffers = 0;
    for (UINT i = 0; i < sdesc.BoundResources; ++i) {
        D3D11_SHADER_INPUT_BIND_DESC ib{};
        if (FAILED(refl->GetResourceBindingDesc(i, &ib)) || ib.Type == D3D_SIT_CBUFFER) continue;
        bound += std::string(bound.empty() ? "" : ", ") + (ib.Name ? ib.Name : "?") + " (t" + std::to_string(ib.BindPoint) + ")";
        if (ib.Type == D3D_SIT_STRUCTURED || ib.Type == D3D_SIT_BYTEADDRESS || ib.Type == D3D_SIT_TBUFFER) ++buffers;
    }
    if (buffers > 1) safe = false;
    if (!bound.empty()) consts += "; reads " + bound;
    g_quadBatchSlot.store(batchSlot);
    g_quadBatchOffset.store(batchOffset);
    if (batchSlot >= 0) {
        consts += " (batch start read from slot b" + std::to_string(batchSlot) + " at byte " +
                  std::to_string(batchOffset) + ")";
    }
    g_quadVsSplitSafe.store(safe ? 1 : 0);
    if (InterlockedCompareExchange(&g_loggedQuadVsInterface, 1, 0) == 0) {
        Log("D3D11 quad shader takes " + (inputs.empty() ? std::string("no inputs") : inputs) + " and constants " +
            (consts.empty() ? std::string("none") : consts) +
            (safe ? "; parts of a batch can be drawn on their own" : "; parts of a batch are never drawn on their own"));
    }
}

inline BufferKind InspectVertexShader(const void* bytecode, SIZE_T bytecodeLen) {
    auto reflectFn = ResolveD3DReflect();
    if (!reflectFn || !bytecode || bytecodeLen < 32) return BufferKind::Unknown;

    ID3D11ShaderReflection* refl = nullptr;
    static const GUID kIidShaderReflection = {
        0x8d536ca1, 0x0cca, 0x4956, {0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84}};
    if (FAILED(reflectFn(bytecode, bytecodeLen, kIidShaderReflection, reinterpret_cast<void**>(&refl))) || !refl) {
        return BufferKind::Unknown;
    }

    BufferKind detected = BufferKind::Unknown;
    D3D11_SHADER_DESC sdesc{};
    if (SUCCEEDED(refl->GetDesc(&sdesc))) {
        for (UINT i = 0; i < sdesc.BoundResources; ++i) {
            D3D11_SHADER_INPUT_BIND_DESC bdesc{};
            if (FAILED(refl->GetResourceBindingDesc(i, &bdesc)) || !bdesc.Name) continue;
            if (bdesc.Type != D3D_SIT_STRUCTURED) continue;

            if (strcmp(bdesc.Name, "quads") == 0) {
                detected = BufferKind::Quads;
                AnalyzeQuadShaderInterface(refl, sdesc);
                auto* cb = refl->GetConstantBufferByName("quads");
                if (cb) {
                    auto* var = cb->GetVariableByIndex(0);
                    D3D11_SHADER_VARIABLE_DESC vdesc{};
                    if (var && SUCCEEDED(var->GetDesc(&vdesc)) && vdesc.Size >= 128) {
                        QuadLayout ql = GetQuadLayoutSnapshot();
                        ql.stride = vdesc.Size;
                        auto* elemType = var->GetType();
                        UINT tmpOff = 0;
                        if (FindMemberOffset(elemType, "bounds", tmpOff)) ql.offBounds = tmpOff;
                        if (FindMemberOffset(elemType, "content_mask", tmpOff)) ql.offContentMask = tmpOff;
                        UINT bgOff = 0;
                        ID3D11ShaderReflectionType* bgType = nullptr;
                        if (FindMemberOffset(elemType, "background", bgOff, &bgType)) {
                            UINT subOff = 0;
                            if (FindMemberOffset(bgType, "tag", subOff)) ql.offBgTag = bgOff + subOff;
                            if (FindMemberOffset(bgType, "solid", subOff)) ql.offBgSolid = bgOff + subOff;
                            if (FindMemberOffset(bgType, "colors", subOff)) {
                                ql.offBgColor0 = bgOff + subOff;
                                ql.offBgColor1 = ql.offBgColor0 + 20;
                            }
                        }
                        if (FindMemberOffset(elemType, "border_color", tmpOff)) ql.offBorderColor = tmpOff;
                        if (FindMemberOffset(elemType, "corner_radii", tmpOff)) ql.offCornerRadii = tmpOff;
                        if (FindMemberOffset(elemType, "border_widths", tmpOff) && InBounds(ql.stride, tmpOff, 16)) {
                            ql.offBorderWidths = tmpOff;
                            ql.hasBorderWidths = true;
                        }
                        if (FindMemberOffset(elemType, "order", tmpOff) && InBounds(ql.stride, tmpOff, 4)) {
                            ql.offOrder = tmpOff;
                            ql.hasOrder = true;
                        }

                        bool valid = InBounds(ql.stride, ql.offBounds, 16) &&
                                     InBounds(ql.stride, ql.offBgTag, 4) &&
                                     InBounds(ql.stride, ql.offBgSolid, 16) &&
                                     InBounds(ql.stride, ql.offBorderColor, 16) &&
                                     InBounds(ql.stride, ql.offCornerRadii, 16);
                        if (valid) {
                            bool firstReflect = false;
                            AcquireSRWLockExclusive(&g_d3dLock);
                            firstReflect = !g_quadLayout.reflected;
                            ql.reflected = true;
                            g_quadLayout = ql;
                            ReleaseSRWLockExclusive(&g_d3dLock);
                            if (firstReflect) {
                                Log("D3D11 reflected GPUI quads: stride=" + std::to_string(ql.stride) +
                                    " bounds=" + std::to_string(ql.offBounds) +
                                    " bgSolid=" + std::to_string(ql.offBgSolid) +
                                    " order=" + (ql.hasOrder ? std::to_string(ql.offOrder) : std::string("none")));
                            }
                        }
                    }
                }
                break;
            } else if (strcmp(bdesc.Name, "shadows") == 0) {
                detected = BufferKind::Shadows;
                auto* cb = refl->GetConstantBufferByName("shadows");
                if (cb) {
                    auto* var = cb->GetVariableByIndex(0);
                    D3D11_SHADER_VARIABLE_DESC vdesc{};
                    if (var && SUCCEEDED(var->GetDesc(&vdesc)) && vdesc.Size >= 48) {
                        ShadowLayout sl{};
                        sl.stride = vdesc.Size;
                        UINT tmpOff = 0;
                        const bool okBounds = FindMemberOffset(var->GetType(), "bounds", tmpOff);
                        if (okBounds) sl.offBounds = tmpOff;
                        const bool okColor = FindMemberOffset(var->GetType(), "color", tmpOff);
                        if (okColor) sl.offColor = tmpOff;
                        if (FindMemberOffset(var->GetType(), "blur_radius", tmpOff) && InBounds(vdesc.Size, tmpOff, 4)) {
                            sl.offBlur = tmpOff;
                            sl.hasBlur = true;
                        }
                        if (okBounds && okColor && InBounds(sl.stride, sl.offBounds, 16) && InBounds(sl.stride, sl.offColor, 16)) {
                            bool first = false;
                            AcquireSRWLockExclusive(&g_d3dLock);
                            first = !g_shadowLayout.reflected;
                            sl.reflected = true;
                            g_shadowLayout = sl;
                            ReleaseSRWLockExclusive(&g_d3dLock);
                            if (first) {
                                Log("D3D11 reflected GPUI shadows: stride=" + std::to_string(sl.stride) +
                                    " bounds=" + std::to_string(sl.offBounds) +
                                    " color=" + std::to_string(sl.offColor));
                            }
                        }
                    }
                }
                break;
            } else if (strcmp(bdesc.Name, "poly_sprites") == 0) {
                detected = BufferKind::PolySprites;
                auto* cb = refl->GetConstantBufferByName("poly_sprites");
                if (cb) {
                    auto* var = cb->GetVariableByIndex(0);
                    D3D11_SHADER_VARIABLE_DESC vdesc{};
                    if (var && SUCCEEDED(var->GetDesc(&vdesc)) && vdesc.Size >= 64) {
                        PolyLayout pl = GetPolyLayoutSnapshot();
                        pl.stride = vdesc.Size;
                        UINT opacityOff = 0, boundsOff = 0, tileOff = 0, tileBoundsOff = 0;
                        ID3D11ShaderReflectionType* tileType = nullptr;
                        const bool found = FindMemberOffset(var->GetType(), "opacity", opacityOff) &&
                                           FindMemberOffset(var->GetType(), "bounds", boundsOff) &&
                                           FindMemberOffset(var->GetType(), "tile", tileOff, &tileType) &&
                                           FindMemberOffset(tileType, "bounds", tileBoundsOff);
                        const UINT tileSizeOff = tileOff + tileBoundsOff + 8;
                        if (found && InBounds(pl.stride, opacityOff, 4) && InBounds(pl.stride, boundsOff, 16) &&
                            InBounds(pl.stride, tileSizeOff, 8)) {
                            pl.offOpacity = opacityOff;
                            pl.offBounds = boundsOff;
                            pl.offTileSize = tileSizeOff;
                            pl.reflected = true;
                            AcquireSRWLockExclusive(&g_d3dLock);
                            g_polyLayout = pl;
                            ReleaseSRWLockExclusive(&g_d3dLock);
                        }
                    }
                }
                break;
            } else if (strcmp(bdesc.Name, "mono_sprites") == 0) {
                detected = BufferKind::MonoSprites;
                auto* cb = refl->GetConstantBufferByName("mono_sprites");
                if (cb) {
                    auto* var = cb->GetVariableByIndex(0);
                    D3D11_SHADER_VARIABLE_DESC vdesc{};
                    if (var && SUCCEEDED(var->GetDesc(&vdesc)) && vdesc.Size >= 88) {
                        MonoLayout ml = GetMonoLayoutSnapshot();
                        ml.stride = vdesc.Size;
                        UINT tmpOff = 0;
                        if (FindMemberOffset(var->GetType(), "color", tmpOff)) ml.offColor = tmpOff;
                        if (InBounds(ml.stride, ml.offColor, 16)) {
                            AcquireSRWLockExclusive(&g_d3dLock);
                            ml.reflected = true;
                            g_monoLayout = ml;
                            ReleaseSRWLockExclusive(&g_d3dLock);
                        }
                    }
                }
                break;
            }
        }
    }

    refl->Release();
    return detected;
}

inline phoenix_theme::Theme GetActiveThemeSnapshot(float* outWallpaperOpacity = nullptr) {
    AcquireSRWLockShared(&g_themeLock);
    phoenix_theme::Theme copy = g_theme;
    if (outWallpaperOpacity) *outWallpaperOpacity = g_effectiveWallpaperOpacity;
    ReleaseSRWLockShared(&g_themeLock);
    return copy;
}

// --- Diagnostics: which quads cover a few fixed window points --------------
struct CensusPoint {
    const char* name;
    float x;
    float y;
};
constexpr size_t kCensusPointCount = 5;
inline const CensusPoint g_censusPoints[kCensusPointCount] = {
    {"main", 900.0f, 1060.0f}, {"row", 1100.0f, 630.0f}, {"rail", 4.0f, 560.0f},
    {"title", 1200.0f, 14.0f}, {"sidebar", 205.0f, 165.0f},
};
constexpr LONG kDiagCensusQuadMax = 0;  // 60 for diagnostics
constexpr LONG kDiagCensusBatchMax = 0;  // 40 for diagnostics
inline volatile LONG g_diagCensusQuads = 0;
inline volatile LONG g_diagCensusBatches = 0;
inline volatile LONG g_censusBatchSerial = 0;

struct CensusBatch {
    bool on = false;
    UINT id = 0;
    UINT count[kCensusPointCount] = {};
    float keep[kCensusPointCount] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f};  // product of (1 - alpha)
};

inline void CensusBegin(CensusBatch& cb, bool hasWallpaper) {
    cb.on = hasWallpaper &&
            (InterlockedCompareExchange(&g_diagCensusBatches, 0, 0) < kDiagCensusBatchMax ||
             InterlockedCompareExchange(&g_diagCensusQuads, 0, 0) < kDiagCensusQuadMax);
    if (cb.on) cb.id = static_cast<UINT>(InterlockedIncrement(&g_censusBatchSerial));
}

inline void CensusQuad(CensusBatch& cb, UINT i, int role, const float bounds[4], const float* clip,
                       const phoenix_theme::Hsla& before, const phoenix_theme::Hsla& after) {
    if (!cb.on || after.a <= 0.004f) return;
    float x0 = bounds[0], y0 = bounds[1], x1 = bounds[0] + bounds[2], y1 = bounds[1] + bounds[3];
    if (clip && clip[2] > 0.0f && clip[3] > 0.0f) {
        x0 = (std::max)(x0, clip[0]);
        y0 = (std::max)(y0, clip[1]);
        x1 = (std::min)(x1, clip[0] + clip[2]);
        y1 = (std::min)(y1, clip[1] + clip[3]);
    }
    char hit[64] = {};
    size_t hl = 0;
    for (size_t p = 0; p < kCensusPointCount; ++p) {
        const CensusPoint& cp = g_censusPoints[p];
        if (cp.x < x0 || cp.x >= x1 || cp.y < y0 || cp.y >= y1) continue;
        cb.count[p]++;
        cb.keep[p] *= (1.0f - after.a);
        const int n = snprintf(hit + hl, sizeof(hit) - hl, "%s%s", hl ? "," : "", cp.name);
        if (n > 0) hl = (std::min)(sizeof(hit) - 1, hl + static_cast<size_t>(n));
    }
    if (hl == 0 || InterlockedIncrement(&g_diagCensusQuads) > kDiagCensusQuadMax) return;
    char buf[320] = {};
    snprintf(buf, sizeof(buf),
             "Diag: batch %u quad #%u covers %s: role %d at %d,%d %dx%d clip %d,%d %dx%d, hsla %.2f,%.2f,%.2f,%.2f -> %.2f,%.2f,%.2f,%.2f",
             cb.id, i, hit, role, static_cast<int>(bounds[0]), static_cast<int>(bounds[1]),
             static_cast<int>(bounds[2]), static_cast<int>(bounds[3]),
             clip ? static_cast<int>(clip[0]) : -1, clip ? static_cast<int>(clip[1]) : -1,
             clip ? static_cast<int>(clip[2]) : -1, clip ? static_cast<int>(clip[3]) : -1,
             before.h, before.s, before.l, before.a, after.h, after.s, after.l, after.a);
    Log(buf);
}

inline void CensusEnd(const CensusBatch& cb, UINT quads) {
    if (!cb.on) return;
    bool any = false;
    for (size_t p = 0; p < kCensusPointCount; ++p) any = any || cb.count[p] > 0;
    if (!any || InterlockedIncrement(&g_diagCensusBatches) > kDiagCensusBatchMax) return;
    std::string line = "Diag: batch " + std::to_string(cb.id) + " (" + std::to_string(quads) + " quads) covers";
    for (size_t p = 0; p < kCensusPointCount; ++p) {
        if (!cb.count[p]) continue;
        char buf[64] = {};
        snprintf(buf, sizeof(buf), " %s with %u quads (%.2f opaque)", g_censusPoints[p].name, cb.count[p], 1.0f - cb.keep[p]);
        line += buf;
    }
    Log(line);
}

// --- Floating surfaces, shadows and fades over the wallpaper ---------------
// Discord draws quads that were opaque without blending, and some repaints of
// an opaque surface leave out what is under it. Anything we make see-through
// therefore shows the content under it in one repaint and the sky in the
// next. Overlays (modals, popouts, menus, tooltips) keep the opacity Discord
// drew them with for that reason; panels in the page itself get glass.
constexpr float kBarOpacity = 0.55f;       // message box, user panel, top-bar inputs

inline float AbsF(float v) { return v < 0.0f ? -v : v; }

// The left sidebar drawn in this repaint, for its full-width dark bars.
struct StructuralRect {
    float x, y, w, h;
    UINT serial;
};
inline thread_local StructuralRect g_leftSidebar = {};

// Diagnostics: each distinct rectangle is logged once.
inline thread_local float g_diagSeenRects[16][4] = {};
inline thread_local UINT g_diagSeenNext = 0;
inline bool DiagFreshRect(float x, float y, float w, float h) {
    for (const auto& r : g_diagSeenRects) {
        if (r[0] == x && r[1] == y && r[2] == w && r[3] == h) return false;
    }
    float* slot = g_diagSeenRects[g_diagSeenNext++ % 16];
    slot[0] = x;
    slot[1] = y;
    slot[2] = w;
    slot[3] = h;
    return true;
}

struct RecentShadow {
    float x, y, w, h;
    UINT serial;
};
constexpr UINT kRecentShadows = 16;
inline thread_local RecentShadow g_recentShadows[kRecentShadows] = {};
inline thread_local UINT g_recentShadowNext = 0;
inline thread_local UINT g_threadUpdateSerial = 0;  // the repaint this thread is drawing
// Where that repaint lies in the window (x, y, w, h); w is 0 when unknown.
inline thread_local float g_threadUpdateRect[4] = {0.0f, 0.0f, 0.0f, 0.0f};

constexpr LONG kDiagLateWindowMax = 8;
constexpr LONG kDiagFadeMax = 24;
constexpr LONG kDiagShadowBatchMax = 6;
constexpr LONG kDiagOverlayMax = 48;
constexpr LONG kDiagInflowMax = 16;
constexpr LONG kDiagThinBarMax = 6;
constexpr LONG kDiagSidebarBarMax = 6;
constexpr LONG kDiagLiveCountMax = 6;
inline volatile LONG g_diagLateWindow = 0;
inline volatile LONG g_diagFades = 0;
inline volatile LONG g_diagShadowBatches = 0;
inline volatile LONG g_diagOverlays = 0;
inline volatile LONG g_diagInflow = 0;
inline volatile LONG g_diagThinBars = 0;
inline volatile LONG g_diagSidebarBar = 0;
inline volatile LONG g_diagLiveCounts = 0;

inline bool DiagSlot(volatile LONG* counter, LONG max) {
    if (!g_diagnostics) return false;
    return InterlockedCompareExchange(counter, 0, 0) < max && InterlockedIncrement(counter) <= max;
}

// Logs one rule applied to one quad, once per distinct rectangle.
inline void NoteSurfaceRule(volatile LONG* counter, LONG max, const char* what, float x, float y, float w, float h,
                            const float* mask, const phoenix_theme::Hsla& before, float alphaAfter) {
    if (InterlockedCompareExchange(counter, 0, 0) >= max || !DiagFreshRect(x, y, w, h) || !DiagSlot(counter, max)) return;
    char buf[288] = {};
    snprintf(buf, sizeof(buf), "Diag: %s at %d,%d %dx%d (clip %d,%d %dx%d) hsla %.2f,%.2f,%.2f,%.2f -> alpha %.2f", what,
             static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h),
             mask ? static_cast<int>(mask[0]) : -1, mask ? static_cast<int>(mask[1]) : -1,
             mask ? static_cast<int>(mask[2]) : -1, mask ? static_cast<int>(mask[3]) : -1,
             before.h, before.s, before.l, before.a, alphaAfter);
    Log(buf);
}

inline bool IsDarkSurfaceColor(const phoenix_theme::Hsla& c) {
    return (c.s <= 0.24f && c.l <= 0.42f) || c.l <= 0.22f;
}

inline bool IsFloatingRect(float x, float y, float w, float h, float vpW, float vpH) {
    return x > 4.0f && y > 4.0f && (x + w) < vpW - 4.0f && (y + h) < vpH - 4.0f;
}

inline bool IsElevatedSize(float w, float h) {
    return w >= 120.0f && h >= 120.0f && w * h >= 30000.0f;
}

inline void RememberShadow(const float b[4]) {
    RecentShadow& r = g_recentShadows[g_recentShadowNext++ % kRecentShadows];
    r = RecentShadow{b[0], b[1], b[2], b[3], g_threadUpdateSerial};
}

// Whether a shadow drawn earlier in this repaint outlines these bounds.
inline bool MatchesRecentShadow(float x, float y, float w, float h) {
    for (const RecentShadow& s : g_recentShadows) {
        if (s.w <= 0.0f || s.serial != g_threadUpdateSerial) continue;
        const float dx = s.x - x, dy = s.y - y, dw = s.w - w, dh = s.h - h;
        if (dx >= -24.0f && dx <= 24.0f && dy >= -24.0f && dy <= 24.0f &&
            dw >= -48.0f && dw <= 48.0f && dh >= -48.0f && dh <= 48.0f) {
            return true;
        }
    }
    return false;
}

// A fade from a dark background colour to nothing (scroll edges, overflow
// fades): it blended into the solid panel under it, but over the wallpaper it
// shows as a dark smudge.
inline bool IsFadeGradient(const phoenix_theme::Hsla& a, const phoenix_theme::Hsla& b) {
    const bool aClear = a.a <= 0.02f;
    const bool bClear = b.a <= 0.02f;
    if (aClear && bClear) return false;
    if (aClear != bClear) {
        const phoenix_theme::Hsla& solid = aClear ? b : a;
        return solid.a >= 0.03f && IsDarkSurfaceColor(solid);
    }
    // Discord draws its scroll fades in steps, each a dark gradient between two
    // shades; the first step starts nearly opaque (the band above the call
    // tiles, the dark top of a chat or thread under its header).
    return (std::min)(a.a, b.a) < 0.95f && IsDarkSurfaceColor(a) && IsDarkSurfaceColor(b);
}

inline thread_local float g_fadeSeen[24][4] = {};
inline thread_local UINT g_fadeSeenNext = 0;
inline void NoteHiddenFade(float x, float y, float w, float h, const phoenix_theme::Hsla& a, const phoenix_theme::Hsla& b) {
    for (const auto& r : g_fadeSeen) {
        if (r[0] == x && r[1] == y && r[2] == w && r[3] == h) return;
    }
    float* slot = g_fadeSeen[g_fadeSeenNext++ % 24];
    slot[0] = x;
    slot[1] = y;
    slot[2] = w;
    slot[3] = h;
    if (!DiagSlot(&g_diagFades, kDiagFadeMax)) return;
    char buf[200] = {};
    snprintf(buf, sizeof(buf), "Diag: hid a dark fade at %d,%d %dx%d alpha %.2f to %.2f", static_cast<int>(x),
             static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), a.a, b.a);
    Log(buf);
}

inline void NoteLateWindowQuad(UINT i, uint32_t tag, const phoenix_theme::Hsla& c, bool darkScrim) {
    if ((c.a >= 0.999f && c.l <= 0.02f) || !DiagSlot(&g_diagLateWindow, kDiagLateWindowMax)) return;
    char buf[160] = {};
    snprintf(buf, sizeof(buf), "Diag: late window-sized quad #%u tag %u hsla %.2f,%.2f,%.2f,%.2f: %s", i, tag,
             c.h, c.s, c.l, c.a, darkScrim ? "kept as a scrim" : "made see-through");
    Log(buf);
}

// Whether a quad lies in the part of the window this repaint redraws. Upload
// buffers keep old quads past the ones a draw uses; those rarely do.
inline bool InThreadUpdate(float x, float y, float w, float h) {
    const float* u = g_threadUpdateRect;
    if (u[2] <= 0.0f || u[3] <= 0.0f) return true;
    return x < u[0] + u[2] && u[0] < x + w && y < u[1] + u[3] && u[1] < y + h;
}

// Overlays seen earlier in the same repaint, whose parts keep their own opacity.
struct SeenRect {
    float x, y, w, h;
    float a;
};
constexpr UINT kMaxSeenRects = 32;
struct SerialRects {
    UINT serial = 0;
    UINT count = 0;
    SeenRect r[kMaxSeenRects] = {};
};
inline thread_local SerialRects g_overlayRects;

inline void AddSeenRect(SerialRects& s, float x, float y, float w, float h, float a) {
    if (s.serial != g_threadUpdateSerial) {
        s.serial = g_threadUpdateSerial;
        s.count = 0;
    }
    for (UINT i = 0; i < s.count; ++i) {
        const SeenRect& e = s.r[i];
        if (e.x == x && e.y == y && e.w == w && e.h == h) return;
    }
    if (s.count < kMaxSeenRects) s.r[s.count++] = SeenRect{x, y, w, h, a};
}

inline const SeenRect* FindEnclosing(const SerialRects& s, float x, float y, float w, float h) {
    if (s.serial != g_threadUpdateSerial) return nullptr;
    for (UINT i = 0; i < s.count; ++i) {
        const SeenRect& e = s.r[i];
        if (x >= e.x - 0.5f && y >= e.y - 0.5f && x + w <= e.x + e.w + 0.5f && y + h <= e.y + e.h + 0.5f) return &e;
    }
    return nullptr;
}

// Overlays found in earlier repaints, by bounds and colour: a later repaint of
// the same overlay is recognised even when nothing else marks it.
struct StickyOverlay {
    float x, y, w, h, l, s;
    ULONGLONG seen;
};
constexpr UINT kStickyOverlays = 64;
constexpr ULONGLONG kStickyOverlayMs = 4000;
inline thread_local StickyOverlay g_stickyOverlays[kStickyOverlays] = {};
inline thread_local UINT g_stickyOverlayNext = 0;

inline bool MatchesStickyOverlay(float x, float y, float w, float h, const phoenix_theme::Hsla& c, ULONGLONG now) {
    for (StickyOverlay& s : g_stickyOverlays) {
        if (s.w <= 0.0f || now < s.seen || now - s.seen > kStickyOverlayMs) continue;
        if (AbsF(s.x - x) <= 0.75f && AbsF(s.y - y) <= 0.75f && AbsF(s.w - w) <= 0.75f && AbsF(s.h - h) <= 0.75f &&
            AbsF(s.l - c.l) <= 0.03f && AbsF(s.s - c.s) <= 0.05f) {
            return true;
        }
    }
    return false;
}

inline void RememberStickyOverlay(float x, float y, float w, float h, const phoenix_theme::Hsla& c, ULONGLONG now) {
    for (StickyOverlay& s : g_stickyOverlays) {
        if (s.w > 0.0f && s.x == x && s.y == y && s.w == w && s.h == h) {
            s.l = c.l;
            s.s = c.s;
            s.seen = now;
            return;
        }
    }
    g_stickyOverlays[g_stickyOverlayNext++ % kStickyOverlays] = StickyOverlay{x, y, w, h, c.l, c.s, now};
}

// GPUI clips a quad to its scroll view or panel. Overlays are painted after the
// page at the top level, with nothing to clip them but the window.
inline bool IsWholeWindowMask(const float* m, float vpW, float vpH) {
    return m && m[2] > 0.0f && m[3] > 0.0f && m[0] <= 1.0f && m[1] <= 1.0f &&
           m[0] + m[2] >= vpW - 1.0f && m[1] + m[3] >= vpH - 1.0f;
}

// A modal: centred in the window (Go Live, settings, dialogs). Pages inside the
// app sit right of the sidebar, so they are never centred on the window.
inline bool IsModalRect(float x, float y, float w, float h, float vpW, float vpH) {
    const float topGap = y;
    const float bottomGap = vpH - (y + h);
    if (w < 200.0f || h < 160.0f || topGap < 24.0f || bottomGap < 24.0f) return false;
    if (h >= vpH * 0.6f && topGap >= 40.0f && AbsF(topGap - bottomGap) <= 6.0f) return true;
    const float cx = x + w * 0.5f;
    const float cy = y + h * 0.5f;
    const bool hCentred = AbsF(cx - vpW * 0.5f) <= (std::max)(16.0f, vpW * 0.01f);
    const bool vCentred = AbsF(cy - vpH * 0.5f) <= vpH * 0.08f;
    return w >= 280.0f && hCentred && (h >= vpH * 0.45f || vCentred);
}

// The panels docked at the bottom left (voice connection, user panel) float
// over the server list and channel list without being overlays.
inline bool IsBottomLeftDock(float x, float y, float w, float h, float vpH) {
    return x <= 40.0f && (x + w) <= 340.0f && (y + h) >= vpH * 0.55f;
}

// The channel list's rectangle: from this repaint, or from one in the last
// 30 s. Repaints of a tooltip or a hover often leave the channel list out, and
// the rules below then gave the same box another opacity.
inline thread_local ULONGLONG g_leftSidebarSeenMs = 0;
inline const StructuralRect* KnownSidebar(ULONGLONG now) {
    const StructuralRect& sb = g_leftSidebar;
    if (sb.w <= 0.0f) return nullptr;
    if (sb.serial == g_threadUpdateSerial) return &sb;
    return (now >= g_leftSidebarSeenMs && now - g_leftSidebarSeenMs <= 30000) ? &sb : nullptr;
}

// Whether a quad is clipped into a box of its own: a clip 3 to 16 px inside
// it on both the left and the right, as Discord gives a tooltip's background
// (it spans the whole channel list and is clipped to the box you see).
// Partial repaints also clip everything to the part they redraw, which cuts
// much further in, so wider insets do not count.
inline bool IsClippedIntoBox(const float* m, float x, float w) {
    if (!m || m[2] <= 0.0f || m[3] <= 0.0f) return false;
    const float left = m[0] - x;
    const float right = (x + w) - (m[0] + m[2]);
    if (!(left >= 3.0f && left <= 16.0f && right >= 3.0f && right <= 16.0f)) return false;
    // An edge of the clip that is an edge of the part being repainted comes
    // from the repaint, not from a box: it made buttons and cards count as
    // tooltips in some repaints only.
    const float* u = g_threadUpdateRect;
    if (u[2] > 0.0f && u[3] > 0.0f &&
        (AbsF(m[0] - u[0]) <= 0.5f || AbsF((m[0] + m[2]) - (u[0] + u[2])) <= 0.5f)) {
        return false;
    }
    return true;
}

// A dark box over the channel list, rounded or clipped into a box and wider
// than most of the list: the tooltip of a server icon or folder.
inline bool IsSidebarFloat(float x, float y, float w, float h, float minRadius, const float* mask, ULONGLONG now) {
    const StructuralRect* sb = KnownSidebar(now);
    return sb && (minRadius >= 3.0f || IsClippedIntoBox(mask, x, w)) && h >= 20.0f && h <= 200.0f &&
           w >= sb->w * 0.6f && x >= sb->x - 2.0f && (x + w) <= sb->x + sb->w + 2.0f && y >= sb->y - 2.0f &&
           (y + h) <= sb->y + sb->h + 2.0f;
}

// A modal's dimmed backdrop: a window-sized dark see-through quad. What is
// drawn after it in the same repaint is the modal or the image viewer.
struct BackdropMark {
    UINT serial = 0;
    UINT batch = 0;
    UINT index = 0;
};
inline thread_local BackdropMark g_backdrop;
inline thread_local UINT g_quadBatchSeq = 0;  // quad uploads on this thread, in order

inline void NoteBackdrop(UINT batch, UINT index) {
    if (g_threadUpdateSerial == 0 || g_backdrop.serial == g_threadUpdateSerial) return;
    g_backdrop = BackdropMark{g_threadUpdateSerial, batch, index};
}

constexpr LONG kDiagScrimMax = 16;
inline volatile LONG g_diagScrims = 0;
inline thread_local float g_scrimSeen[8][5] = {};
inline thread_local UINT g_scrimSeenNext = 0;
inline void NoteScrim(UINT i, float x, float y, float w, float h, const phoenix_theme::Hsla& c, bool taken) {
    const float t = taken ? 1.0f : 0.0f;
    for (const auto& r : g_scrimSeen) {
        if (r[0] == x && r[1] == y && r[2] == w && r[3] == h && r[4] == t) return;
    }
    float* slot = g_scrimSeen[g_scrimSeenNext++ % 8];
    slot[0] = x;
    slot[1] = y;
    slot[2] = w;
    slot[3] = h;
    slot[4] = t;
    if (!DiagSlot(&g_diagScrims, kDiagScrimMax)) return;
    char buf[200] = {};
    snprintf(buf, sizeof(buf), "Diag: dark see-through layer #%u at %d,%d %dx%d hsla %.2f,%.2f,%.2f,%.2f: %s", i,
             static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), c.h, c.s, c.l, c.a,
             taken ? "a modal's backdrop" : "not a backdrop (does not cover the window)");
    Log(buf);
}

inline bool AfterBackdrop(UINT batch, UINT index) {
    return g_threadUpdateSerial != 0 && g_backdrop.serial == g_threadUpdateSerial &&
           (batch != g_backdrop.batch || index > g_backdrop.index);
}

// A popout reaching across the right edge of the channel list: nothing in a
// page does, apart from the voice and user panels docked at the bottom left
// (the soundboard and other popouts opened from them do).
inline bool CrossesSidebarEdge(float x, float y, float w, float h, float vpH, ULONGLONG now) {
    const StructuralRect* sb = KnownSidebar(now);
    if (!sb) return false;
    const float edge = sb->x + sb->w;
    return w >= 120.0f && h >= 60.0f && y >= 28.0f && x < edge - 12.0f && (x + w) > edge + 12.0f &&
           !IsBottomLeftDock(x, y, w, h, vpH);
}

constexpr LONG kDiagBackdropMax = 24;
constexpr LONG kDiagLightTileMax = 4;
constexpr LONG kDiagRoundBoxMax = 6;
inline volatile LONG g_diagBackdrop = 0;
inline volatile LONG g_diagLightTiles = 0;
inline volatile LONG g_diagRoundBoxes = 0;

// Discord's colour for floating surfaces (tooltips, menus, popouts, modals):
// hsla about 0.67, 0.09, 0.04. Panels in the page itself are black or other
// greys, so this colour marks an overlay wherever it is drawn, also over the
// panels docked at the bottom left.
inline bool IsFloatingSurfaceColour(const phoenix_theme::Hsla& c) {
    return AbsF(c.h - 0.667f) <= 0.04f && AbsF(c.s - 0.09f) <= 0.035f && AbsF(c.l - 0.04f) <= 0.015f;
}

// Channel and server settings fill the window: their list starts at the left
// edge of the window and their page runs to the right edge, both from the very
// top. The app's own pages start under the title bar.
inline bool IsSettingsPagePanel(phoenix_theme::QuadRole role, float x, float y, float w, float h, float vpW, float vpH) {
    using phoenix_theme::QuadRole;
    if (y > 4.0f || h < vpH * 0.9f) return false;
    if (role == QuadRole::Default) return x <= 4.0f && w >= 300.0f && w <= vpW * 0.6f;
    if (role == QuadRole::MainPane) return x >= 250.0f && (x + w) >= vpW - 4.0f;
    return false;
}

// Glass cards and bars drawn recently (the voice and user panels, message box,
// small cards). Boxes drawn on them (buttons, a muted button's background,
// small cards) take their glass: kept solid they showed as dark holes.
struct GlassRect {
    float x, y, w, h, a;
    ULONGLONG seen;
};
constexpr UINT kGlassRects = 48;
constexpr ULONGLONG kGlassRectMs = 5000;
inline thread_local GlassRect g_glassRects[kGlassRects] = {};
inline thread_local UINT g_glassRectNext = 0;

inline bool IsSmallGlassPanel(float w, float h) {
    return w >= 96.0f && h >= 28.0f && w <= 600.0f && h <= 400.0f;
}

inline void RememberGlassRect(float x, float y, float w, float h, float a, ULONGLONG now) {
    for (GlassRect& g : g_glassRects) {
        if (g.w > 0.0f && g.x == x && g.y == y && g.w == w && g.h == h) {
            g.a = a;
            g.seen = now;
            return;
        }
    }
    g_glassRects[g_glassRectNext++ % kGlassRects] = GlassRect{x, y, w, h, a, now};
}

// The smallest recent glass panel around a box, bigger than the box itself.
inline const GlassRect* FindGlassAround(float x, float y, float w, float h, ULONGLONG now) {
    const GlassRect* best = nullptr;
    for (const GlassRect& g : g_glassRects) {
        if (g.w <= 0.0f || now < g.seen || now - g.seen > kGlassRectMs) continue;
        if (g.w * g.h <= w * h * 1.2f) continue;
        if (x >= g.x - 0.5f && y >= g.y - 0.5f && x + w <= g.x + g.w + 0.5f && y + h <= g.y + g.h + 0.5f) {
            if (!best || g.w * g.h < best->w * best->h) best = &g;
        }
    }
    return best;
}

constexpr LONG kDiagOnGlassMax = 24;
inline volatile LONG g_diagOnGlass = 0;

// The rule that decided the last quad's opacity, for the diagnostics.
inline thread_local const char* g_lastRule = "none";

// Opacity for a quad drawn over the wallpaper, after its colour was mapped to
// the theme. `mask` is its clip rectangle (or null), `track` whether it may be
// remembered for the quads drawn after it in this repaint, `afterBackdrop`
// whether a modal's backdrop was drawn before it in this repaint.
// Everything kept solid keeps exactly the opacity Discord drew it with: the
// rules below reach the same box by different routes in different repaints,
// and any difference between them showed as a box changing shade on hover.
inline void AdjustFloatingSurface(const phoenix_theme::Theme& theme, phoenix_theme::Hsla& c, const phoenix_theme::Hsla& before,
                                  phoenix_theme::QuadRole role, float x, float y, float w, float h, float vpW, float vpH,
                                  const float* mask, float minRadius, float maxRadius, bool track, bool afterBackdrop,
                                  ULONGLONG now) {
    using phoenix_theme::QuadRole;
    g_lastRule = "none";
    if (vpW < 400.0f || vpH < 300.0f || before.a <= 0.005f) return;
    if (role == QuadRole::FullWindowRoot || role == QuadRole::ServerRail || role == QuadRole::Sidebar ||
        role == QuadRole::HeaderBar) {
        g_lastRule = "structural";
        return;
    }
    const bool isDefault = role == QuadRole::Default;
    const bool isMain = role == QuadRole::MainPane;
    const bool floating = IsFloatingRect(x, y, w, h, vpW, vpH);

    if (!IsDarkSurfaceColor(before)) {
        g_lastRule = "light";
        // Call tiles take their colour from each person's avatar: dark ones became
        // the theme's glass and light ones stayed solid. They all get that glass.
        if (isDefault && floating && !afterBackdrop && before.a >= 0.9f && w >= 320.0f && h >= 180.0f &&
            theme.bg_elevated.set && !phoenix_theme::IsDiscordBlurple(before) &&
            !FindEnclosing(g_overlayRects, x, y, w, h)) {
            c.h = theme.bg_elevated.color.h;
            c.s = theme.bg_elevated.color.s;
            c.l = theme.bg_elevated.color.l;
            c.a = (std::min)(before.a, theme.panel_opacity);
            g_lastRule = "light tile";
            NoteSurfaceRule(&g_diagLightTiles, kDiagLightTileMax, "large light tile given the glass of the dark ones", x, y,
                            w, h, mask, before, c.a);
        }
        return;
    }

    // Channel and server settings are solid, like user settings: their list
    // was glass and their page showed the bare sky.
    if (before.a >= 0.9f && IsSettingsPagePanel(role, x, y, w, h, vpW, vpH)) {
        c.a = before.a;
        g_lastRule = "settings";
        if (track) AddSeenRect(g_overlayRects, x, y, w, h, c.a);
        NoteSurfaceRule(&g_diagOverlays, kDiagOverlayMax, "settings page kept solid", x, y, w, h, mask, before, c.a);
        return;
    }

    // Thin bars (quote bars, separators, thin scrollbars) were lighter than the
    // black around them; mapped to the dark theme they became black lines over
    // the sky. They take the border colour instead.
    if (isDefault && theme.ui_border.set) {
        const float thin = (std::min)(w, h);
        if (thin <= 4.5f && (std::max)(w, h) >= 12.0f) {
            c.h = theme.ui_border.color.h;
            c.s = theme.ui_border.color.s;
            c.l = theme.ui_border.color.l;
            c.a = (std::min)(before.a, thin <= 1.5f ? 0.35f : 0.55f);
            g_lastRule = "thin bar";
            NoteSurfaceRule(&g_diagThinBars, kDiagThinBarMax, "thin dark bar given the border colour", x, y, w, h, mask,
                            before, c.a);
            return;
        }
    }

    // A modal (Create Your Server, the image viewer, Go Live) keeps every part
    // as Discord drew it: glass there showed the page under the modal. The
    // backdrop is drawn in every repaint of the modal, so nothing needs to be
    // remembered past this repaint.
    const bool bottomBar = (y + h) >= vpH - 16.0f && h >= 24.0f && h <= 96.0f && w >= 150.0f;
    const bool inDockArea = (x + w) <= 272.0f && y >= vpH - 220.0f;
    const bool pageBottomBar = bottomBar && w >= vpW * 0.5f;
    if (afterBackdrop && (isDefault || isMain) && !inDockArea && !pageBottomBar) {
        c.a = before.a;
        g_lastRule = "modal part";
        if (track && floating && before.a >= 0.9f) AddSeenRect(g_overlayRects, x, y, w, h, c.a);
        NoteSurfaceRule(&g_diagBackdrop, kDiagBackdropMax, "part of a modal over its backdrop kept as drawn", x, y, w, h,
                        mask, before, c.a);
        return;
    }

    // Search boxes up in the top bar: under 36 px tall and 320 wide.
    const bool headerInput =
        y >= 30.0f && (y + h) <= 84.0f && h >= 20.0f && h <= 36.0f && w >= 120.0f && w <= 320.0f;
    // Sizes come from the quad itself, never from its clip: partial repaints
    // clip everything to the part they redraw, so a big panel looked small in
    // some repaints and got another opacity there.
    const bool boxShaped = minRadius >= 3.0f || IsClippedIntoBox(mask, x, w);
    const bool tooltipSize = w <= 320.0f && h <= 100.0f;
    const bool hasArea = w >= 1.0f && h >= 1.0f;

    if (before.a >= 0.9f && floating && (isDefault || isMain)) {
        bool overlay = MatchesStickyOverlay(x, y, w, h, before, now);
        const char* why = nullptr;
        if (!overlay) {
            if (IsModalRect(x, y, w, h, vpW, vpH)) {
                why = "modal kept solid";
            } else if (isDefault && !bottomBar && !headerInput && IsFloatingSurfaceColour(before) &&
                       w <= vpW * 0.45f && h <= vpH * 0.85f) {
                why = "overlay in the floating colour kept solid";
            } else if (isDefault && !bottomBar && !headerInput && y >= 28.0f && w >= 32.0f && h >= 20.0f &&
                       w <= vpW * 0.4f && h <= vpH * 0.92f && !IsBottomLeftDock(x, y, w, h, vpH) &&
                       IsWholeWindowMask(mask, vpW, vpH)) {
                why = "popout, menu or tooltip kept solid";
            } else if (isDefault && IsSidebarFloat(x, y, w, h, minRadius, mask, now)) {
                why = "tooltip over the channel list kept solid";
            } else if (isDefault && CrossesSidebarEdge(x, y, w, h, vpH, now)) {
                why = "popout across the channel list edge kept solid";
            } else if (IsElevatedSize(w, h) && MatchesRecentShadow(x, y, w, h)) {
                why = "panel with a shadow kept solid";
            }
            overlay = why != nullptr;
        }
        if (overlay) {
            c.a = before.a;
            g_lastRule = why ? why : "remembered overlay";
            if (track) {
                // only a rule that recognised it now renews the memory, so a box
                // taken for an overlay once does not stay one for good
                if (why) RememberStickyOverlay(x, y, w, h, before, now);
                AddSeenRect(g_overlayRects, x, y, w, h, c.a);
            }
            if (why) NoteSurfaceRule(&g_diagOverlays, kDiagOverlayMax, why, x, y, w, h, mask, before, c.a);
            return;
        }
    }

    // The parts of an overlay keep their own opacity: glass there showed the
    // sky through the overlay.
    if (FindEnclosing(g_overlayRects, x, y, w, h)) {
        c.a = before.a;
        g_lastRule = "overlay part";
        return;
    }
    if (isMain) {
        g_lastRule = "main pane";
        if (floating) {
            NoteSurfaceRule(&g_diagInflow, kDiagInflowMax, "large floating panel left see-through", x, y, w, h, mask,
                            before, c.a);
        }
        return;
    }
    if (bottomBar || headerInput) {
        if (c.a > kBarOpacity) c.a = kBarOpacity;
        g_lastRule = "bar";
        if (track && isDefault && before.a >= 0.9f && c.a < before.a && IsSmallGlassPanel(w, h)) {
            RememberGlassRect(x, y, w, h, c.a, now);
        }
        return;
    }
    if (isDefault && floating && tooltipSize && hasArea && !IsFloatingSurfaceColour(before)) {
        // Buttons and small cards on a glass card or bar take its glass: drawn
        // solid they were darker than the glass around them. Only boxes with a
        // rounded corner: tooltips are drawn in the floating colour or as square
        // boxes clipped to their shape, and overlays were handled above.
        if (before.a >= 0.9f && maxRadius >= 2.0f) {
            if (const GlassRect* g = FindGlassAround(x, y, w, h, now)) {
                c.a = (std::min)(before.a, g->a);
                g_lastRule = "box on glass";
                NoteSurfaceRule(&g_diagOnGlass, kDiagOnGlassMax, "box on a glass card given its glass", x, y, w, h, mask,
                                before, c.a);
                return;
            }
        }
        // A see-through dark box on a glass card or bar (a muted button's
        // background is black at 22%) darkened the bright glass far more than the
        // dark panel it was made for; it darkens only the card's share now.
        if (before.a >= 0.03f && before.a < 0.6f) {
            const bool inMessageBox = x >= 264.0f && y >= vpH - 80.0f && (y + h) <= vpH - 2.0f;
            float glass = (inDockArea || inMessageBox) ? kBarOpacity : 0.0f;
            if (glass <= 0.0f) {
                if (const GlassRect* g = FindGlassAround(x, y, w, h, now)) glass = g->a;
            }
            if (glass > 0.0f) {
                c.a = before.a * glass;
                g_lastRule = "shade on glass";
                NoteSurfaceRule(&g_diagOnGlass, kDiagOnGlassMax, "see-through dark box on a glass card softened", x, y,
                                w, h, mask, before, c.a);
                return;
            }
        }
    }
    // Tooltips, toasts, buttons and other boxes up to tooltip size keep the
    // opacity Discord gave them; only cards and panels get glass. Wide tooltips
    // got glass and narrow ones did not, so the same kind of box looked
    // different depending on its text.
    if (isDefault && floating && before.a >= 0.9f && c.a < before.a && boxShaped && tooltipSize) {
        c.a = before.a;
        g_lastRule = "tooltip-size box";
        // a clip can be cut by a later partial repaint, so the box is remembered
        if (minRadius < 3.0f && track) RememberStickyOverlay(x, y, w, h, before, now);
        NoteSurfaceRule(&g_diagRoundBoxes, kDiagRoundBoxMax, "box of tooltip size kept as drawn", x, y, w, h, mask,
                        before, c.a);
        return;
    }
    g_lastRule = c.a < before.a ? "glass" : "as drawn";
    if (track && isDefault && before.a >= 0.9f && c.a < before.a && c.a >= 0.2f && IsSmallGlassPanel(w, h)) {
        RememberGlassRect(x, y, w, h, c.a, now);
    }
    if (c.a < 0.9f && c.a >= 0.2f && floating && w * h >= 40000.0f) {
        NoteSurfaceRule(&g_diagInflow, kDiagInflowMax, "floating panel given glass", x, y, w, h, mask, before, c.a);
    }
}

// Diagnostics for the parts still under investigation: the quads in the header
// row right of the channel list, the panels whose top lies in that row, and
// the panels docked at the bottom left. Each distinct rectangle is logged once,
// and again whenever the opacity it ends up with changes, with both rules.
constexpr LONG kDiagHeaderRowMax = 80;
constexpr LONG kDiagDockMax = 48;
constexpr LONG kDiagPanelTopMax = 32;
constexpr LONG kDiagFlipMax = 48;
constexpr LONG kDiagGradientMax = 40;
constexpr LONG kDiagShadowKeptMax = 12;
inline volatile LONG g_diagHeaderRow = 0;
inline volatile LONG g_diagDock = 0;
inline volatile LONG g_diagPanelTop = 0;
inline volatile LONG g_diagFlips = 0;
inline volatile LONG g_diagGradients = 0;
inline volatile LONG g_diagShadowsKept = 0;
inline thread_local float g_regionSeen[96][4] = {};
inline thread_local UINT g_regionSeenNext = 0;
inline bool RegionFreshRect(float x, float y, float w, float h) {
    for (const auto& r : g_regionSeen) {
        if (r[0] == x && r[1] == y && r[2] == w && r[3] == h) return false;
    }
    float* slot = g_regionSeen[g_regionSeenNext++ % 96];
    slot[0] = x;
    slot[1] = y;
    slot[2] = w;
    slot[3] = h;
    return true;
}

struct RegionAlpha {
    float x, y, w, h, a, drawn;  // opacity we gave it, opacity Discord drew it with
    const char* rule;
};
inline thread_local RegionAlpha g_regionAlpha[96] = {};
inline thread_local UINT g_regionAlphaNext = 0;

// Returns the entry for these bounds, or null when they are new (then added).
inline RegionAlpha* RegionAlphaEntry(float x, float y, float w, float h, float a, float drawn, const char* rule) {
    for (RegionAlpha& r : g_regionAlpha) {
        if (r.rule && r.x == x && r.y == y && r.w == w && r.h == h) return &r;
    }
    g_regionAlpha[g_regionAlphaNext++ % 96] = RegionAlpha{x, y, w, h, a, drawn, rule};
    return nullptr;
}

inline void NoteRegionQuad(UINT i, int role, float x, float y, float w, float h, const float* m, float minRadius,
                           float maxRadius, const phoenix_theme::Hsla& b, const phoenix_theme::Hsla& a, float vpW,
                           float vpH) {
    if (vpW < 400.0f || vpH < 300.0f || w < 2.0f || h < 2.0f) return;
    const bool headerRow = y >= 24.0f && (y + h) <= 104.0f && x >= 264.0f && w >= 60.0f;
    const bool panelTop = !headerRow && y >= 24.0f && y <= 100.0f && h > 60.0f && x >= 264.0f && w >= 100.0f &&
                          w < vpW * 0.85f;
    const bool dock = (x + w) <= 272.0f && y >= vpH - 220.0f;
    const bool bottomBar = !dock && (y + h) >= vpH - 16.0f && h >= 24.0f && h <= 96.0f && w >= 150.0f;
    if (!headerRow && !panelTop && !dock && !bottomBar) return;
    const char* where = headerRow ? "header row" : panelTop ? "panel top" : dock ? "dock" : "bottom bar";
    const char* rule = g_lastRule ? g_lastRule : "none";
    if (RegionAlpha* prev = RegionAlphaEntry(x, y, w, h, a.a, b.a, rule)) {
        const float before = prev->a;
        const char* beforeRule = prev->rule;
        // only a change of rule counts, not Discord fading something in or out
        const bool sameDrawn = AbsF(prev->drawn - b.a) <= 0.01f;
        prev->a = a.a;
        prev->drawn = b.a;
        prev->rule = rule;
        if (sameDrawn && AbsF(before - a.a) > 0.03f && DiagSlot(&g_diagFlips, kDiagFlipMax)) {
            char fbuf[320] = {};
            snprintf(fbuf, sizeof(fbuf),
                     "Diag: %s quad changed at %d,%d %dx%d (clip %d,%d %dx%d): alpha %.2f (%s) -> %.2f (%s)", where,
                     static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h),
                     m ? static_cast<int>(m[0]) : -1, m ? static_cast<int>(m[1]) : -1, m ? static_cast<int>(m[2]) : -1,
                     m ? static_cast<int>(m[3]) : -1, before, beforeRule, a.a, rule);
            Log(fbuf);
        }
        return;
    }
    volatile LONG* counter = headerRow ? &g_diagHeaderRow : (panelTop || bottomBar) ? &g_diagPanelTop : &g_diagDock;
    const LONG max = headerRow ? kDiagHeaderRowMax : (panelTop || bottomBar) ? kDiagPanelTopMax : kDiagDockMax;
    if (InterlockedCompareExchange(counter, 0, 0) >= max || !DiagSlot(counter, max)) return;
    char buf[360] = {};
    snprintf(buf, sizeof(buf),
             "Diag: %s quad #%u role %d at %d,%d %dx%d (clip %d,%d %dx%d) radius %.1f-%.1f hsla %.2f,%.2f,%.2f,%.2f -> %.2f,%.2f,%.2f,%.2f (%s)",
             where, i, role, static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h),
             m ? static_cast<int>(m[0]) : -1, m ? static_cast<int>(m[1]) : -1, m ? static_cast<int>(m[2]) : -1,
             m ? static_cast<int>(m[3]) : -1, minRadius, maxRadius, b.h, b.s, b.l, b.a, a.h, a.s, a.l, a.a, rule);
    Log(buf);
}

inline void NoteKeptGradient(UINT i, float x, float y, float w, float h, const phoenix_theme::Hsla& c0,
                             const phoenix_theme::Hsla& c1) {
    if (c0.a <= 0.02f && c1.a <= 0.02f) return;  // nothing to see
    const bool headerRow = y >= 24.0f && y <= 104.0f && x >= 264.0f && w >= 60.0f;
    if (!headerRow && (w < 200.0f || !(IsDarkSurfaceColor(c0) || IsDarkSurfaceColor(c1)))) return;
    if (InterlockedCompareExchange(&g_diagGradients, 0, 0) >= kDiagGradientMax || !RegionFreshRect(x, y, w, h) ||
        !DiagSlot(&g_diagGradients, kDiagGradientMax)) {
        return;
    }
    char buf[256] = {};
    snprintf(buf, sizeof(buf), "Diag: gradient #%u kept at %d,%d %dx%d hsla %.2f,%.2f,%.2f,%.2f to %.2f,%.2f,%.2f,%.2f", i,
             static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h), c0.h, c0.s, c0.l, c0.a,
             c1.h, c1.s, c1.l, c1.a);
    Log(buf);
}

// --- Consistent blending -------------------------------------------------------
// GPUI draws the quads that were opaque without blending in most repaints, so a
// see-through one (the glass we give panels and cards) replaces what was drawn
// under it and shows the sky. Some repaints draw a whole batch with blending
// instead (around tooltips over the voice and user panels, for one): the same
// glass then lay over the channel list's glass and came out darker, in boxes
// the size of the repaint. Such batches are drawn in parts here, each part the
// way the other repaints draw it. Each quad's mode comes from its upload.
enum : uint8_t { kQuadBlend = 0, kQuadOverwrite = 1, kQuadEither = 2 };
constexpr size_t kMaxTracePoints = 8;
struct QuadModes {
    ID3D11Resource* res = nullptr;
    UINT live = 0;
    UINT seq = 0;
    UINT seeThrough = 0;  // opaque quads made see-through, among the live ones
    std::vector<uint8_t> mode;
    std::vector<uint8_t> opaque;   // drawn opaque by Discord (solid, or a gradient opaque at both ends)
    std::vector<uint64_t> key;     // bounds and colour, to know a quad again in later repaints
    std::vector<uint32_t> cover[kMaxTracePoints];  // diag: the quads over each trace point
    float thread = 0.0f;           // diag: left edge of the right-hand panel, when one is uploaded
};
inline thread_local QuadModes g_quadModes[4];
inline thread_local UINT g_quadModesNext = 0;
inline thread_local QuadModes g_upload;  // the upload TransformBufferData just did
inline thread_local UINT g_uploadLive = 0;
inline thread_local UINT g_uploadSeq = 0;
inline thread_local UINT g_uploadSeeThrough = 0;

inline void RememberQuadModes(ID3D11Resource* res) {
    if (!res) return;
    QuadModes* slot = nullptr;
    for (QuadModes& m : g_quadModes) {
        if (m.res == res) {
            slot = &m;
            break;
        }
    }
    if (!slot) slot = &g_quadModes[g_quadModesNext++ % 4];
    slot->res = res;
    slot->live = g_uploadLive;
    slot->seq = g_uploadSeq;
    slot->seeThrough = g_uploadSeeThrough;
    slot->thread = g_upload.thread;
    slot->mode.swap(g_upload.mode);
    slot->opaque.swap(g_upload.opaque);
    slot->key.swap(g_upload.key);
    for (size_t p = 0; p < kMaxTracePoints; ++p) slot->cover[p].swap(g_upload.cover[p]);
    g_upload.mode.clear();
    g_upload.opaque.clear();
    g_upload.key.clear();
    for (auto& c : g_upload.cover) c.clear();
    g_upload.thread = 0.0f;
}

inline const QuadModes* FindQuadModes(ID3D11Resource* res) {
    for (const QuadModes& m : g_quadModes) {
        if (m.res == res && !m.mode.empty()) return &m;
    }
    return nullptr;
}

// What GPUI last wrote into its constant buffers, so a draw can tell which
// quads it takes (BatchParams.batch_start_index). Filled from Map/Unmap,
// UpdateSubresource and CreateBuffer.
constexpr UINT kMaxCapturedConstants = 64 * 1024;
struct CbContents {
    std::vector<uint8_t> bytes;
    uint64_t gen = 0;  // how many times GPUI wrote it
};
inline std::unordered_map<ID3D11Resource*, CbContents> g_cbContents;  // under g_d3dLock
inline volatile LONG g_cbDiscardMaps = 0;   // diag: how GPUI fills its constant buffers
inline volatile LONG g_cbDirectMaps = 0;
inline volatile LONG g_cbUpdates = 0;
inline volatile LONG g_cbCreated = 0;

inline void RememberConstants(ID3D11Resource* res, const void* data, UINT size) {
    if (!res || !data || size == 0 || size > kMaxCapturedConstants) return;
    AcquireSRWLockExclusive(&g_d3dLock);
    try {
        if (g_cbContents.size() > 4096) g_cbContents.clear();
        CbContents& c = g_cbContents[res];
        c.bytes.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
        ++c.gen;
    } catch (...) {
    }
    ReleaseSRWLockExclusive(&g_d3dLock);
}

inline void ForgetConstants(ID3D11Resource* res) {
    AcquireSRWLockExclusive(&g_d3dLock);
    g_cbContents.erase(res);
    ReleaseSRWLockExclusive(&g_d3dLock);
}

inline bool ReadConstantU32(ID3D11Resource* res, size_t at, uint32_t& out, uint64_t& gen) {
    bool ok = false;
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_cbContents.find(res);
    if (it != g_cbContents.end() && at + 4 <= it->second.bytes.size()) {
        memcpy(&out, it->second.bytes.data() + at, 4);
        gen = it->second.gen;
        ok = true;
    }
    ReleaseSRWLockShared(&g_d3dLock);
    return ok;
}

// Constant buffers bound as BatchParams that GPUI fills some other way than a
// discarding Map; their mapped memory is copied when GPUI unmaps them.
inline std::unordered_set<ID3D11Resource*> g_batchCbsDirect;  // under g_d3dLock
struct DirectMap {
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11Resource* res = nullptr;
    void* data = nullptr;
    UINT size = 0;
};
inline thread_local DirectMap g_directMaps[4];

// Diagnostics: every quad over a few window points, in drawing order, logged
// whenever the list changes (the thread header's bands and the dark box over
// the voice buttons).
struct TracePoint {
    const char* name;
    float x, y;
};
inline const TracePoint g_tracePoints[] = {
    {"thread-top", 1700.0f, 36.0f}, {"thread-band", 1700.0f, 42.0f}, {"thread-body", 1700.0f, 60.0f},
    {"thread-right", 1918.0f, 60.0f}, {"thread-left", 1441.0f, 60.0f}, {"dock-box", 150.0f, 1000.0f},
    {"dock-left", 55.0f, 1010.0f},
};
constexpr size_t kTracePointCount = sizeof(g_tracePoints) / sizeof(g_tracePoints[0]);
static_assert(kTracePointCount <= kMaxTracePoints, "too many trace points");
inline bool IsThreadPoint(size_t p) { return p < kTracePointCount && strncmp(g_tracePoints[p].name, "thread", 6) == 0; }
constexpr LONG kDiagTracePerPoint = 12;
constexpr LONG kDiagTracedShadowMax = 16;
inline volatile LONG g_diagTracedShadows = 0;
inline volatile LONG g_diagTraceCounts[kTracePointCount] = {};
inline thread_local std::vector<uint64_t> g_traceSeen[kTracePointCount];  // quad lists already logged per point
struct OrigQuad {
    uint32_t tag = 0;
    phoenix_theme::Hsla solid{}, c0{}, c1{};
};
inline thread_local std::vector<OrigQuad> g_origQuads;
inline thread_local std::vector<const char*> g_quadRules;
inline thread_local std::vector<uint8_t> g_uploadRoles;  // each quad's QuadRole in the upload being themed

inline bool TraceActive() {
    if (!g_diagnostics) return false;
    for (size_t p = 0; p < kTracePointCount; ++p) {
        if (InterlockedCompareExchange(&g_diagTraceCounts[p], 0, 0) < kDiagTracePerPoint) return true;
    }
    return false;
}

inline bool QuadCoversPoint(const uint8_t* q, const QuadLayout& ql, bool hasContentMask, float px, float py) {
    float b[4] = {};
    memcpy(b, q + ql.offBounds, sizeof(b));
    if (!(b[2] > 0.0f && b[3] > 0.0f && px >= b[0] && px < b[0] + b[2] && py >= b[1] && py < b[1] + b[3])) return false;
    if (hasContentMask) {
        float m[4] = {};
        memcpy(m, q + ql.offContentMask, sizeof(m));
        if (m[2] > 0.0f && m[3] > 0.0f && !(px >= m[0] && px < m[0] + m[2] && py >= m[1] && py < m[1] + m[3])) return false;
    }
    return true;
}

// Diagnostics: which quads of the upload lie over each trace point, for the
// draw log, and whether a panel docked at the right is in it.
inline void NoteTraceCover(const uint8_t* data, UINT count, const QuadLayout& ql, bool hasContentMask, float vpW) {
    for (auto& c : g_upload.cover) c.clear();
    g_upload.thread = 0.0f;
    for (UINT i = 0; i < count; ++i) {
        const uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
        float b[4] = {};
        memcpy(b, q + ql.offBounds, sizeof(b));
        if (!(b[2] > 0.0f && b[3] > 0.0f)) continue;
        if (i < g_uploadRoles.size() && g_uploadRoles[i] == static_cast<uint8_t>(phoenix_theme::QuadRole::Sidebar) &&
            b[0] >= vpW * 0.5f) {
            g_upload.thread = b[0];
        }
        for (size_t p = 0; p < kTracePointCount; ++p) {
            if (QuadCoversPoint(q, ql, hasContentMask, g_tracePoints[p].x, g_tracePoints[p].y)) {
                g_upload.cover[p].push_back(i);
            }
        }
    }
}

// Panels docked at the right (a thread, the member list) are drawn as one big
// black box plus pieces of others along its edges: a strip at the top and a
// column at the side. Given glass, every piece added a layer, and the thread
// header came out darker in its top 12 pixels and at its side. Per panel only
// the big glass box in front keeps its glass; the others in its layer or
// below that lie within it, give or take two pixels, become see-through like
// the window behind. Boxes in a layer above it are left alone (their copies
// would keep the panel from being drawn there). The order field is a layer
// shared by many quads, so "in front" is the layer, then the position. Only
// the live quads are looked at here; their copies are cleared later.
constexpr LONG kDiagHiddenGlassMax = 16;
inline volatile LONG g_diagHiddenGlass = 0;
inline thread_local float g_hiddenGlassSeen[16][4] = {};
inline thread_local UINT g_hiddenGlassNext = 0;
inline void HideStackedPanelGlass(uint8_t* data, UINT count, const QuadLayout& ql, bool hasContentMask, float vpW,
                                  const phoenix_theme::Theme& theme, bool tracing) {
    struct Cand {
        UINT i;
        uint32_t order;
        float x0, y0, x1, y1;  // the part not clipped away
        phoenix_theme::Hsla c;
        bool keeper, hidden;
    };
    static thread_local std::vector<Cand> cands;
    cands.clear();
    const uint8_t sidebar = static_cast<uint8_t>(phoenix_theme::QuadRole::Sidebar);
    for (UINT i = 0; i < count && i < g_uploadRoles.size() && i < g_origQuads.size(); ++i) {
        if (g_uploadRoles[i] != sidebar) continue;
        const OrigQuad& o = g_origQuads[i];
        if (o.tag != 0 || o.solid.a < 0.999f || o.solid.a > 1.001f) continue;
        const uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
        phoenix_theme::Hsla c{};
        memcpy(&c, q + ql.offBgSolid, sizeof(c));
        if (c.a <= 0.005f || c.a >= 0.999f) continue;
        float b[4] = {};
        memcpy(b, q + ql.offBounds, sizeof(b));
        if (b[0] < vpW * 0.5f) continue;
        float x0 = b[0], y0 = b[1], x1 = b[0] + b[2], y1 = b[1] + b[3];
        if (hasContentMask) {
            float m[4] = {};
            memcpy(m, q + ql.offContentMask, sizeof(m));
            if (m[2] > 0.0f && m[3] > 0.0f) {
                x0 = (std::max)(x0, m[0]);
                y0 = (std::max)(y0, m[1]);
                x1 = (std::min)(x1, m[0] + m[2]);
                y1 = (std::min)(y1, m[1] + m[3]);
            }
        }
        if (x1 <= x0 || y1 <= y0) continue;
        uint32_t order = 0;
        if (ql.hasOrder) memcpy(&order, q + ql.offOrder, sizeof(order));
        cands.push_back(Cand{i, order, x0, y0, x1, y1, c, false, false});
    }
    if (cands.size() < 2) return;
    auto before = [](const Cand& a, const Cand& b) { return a.order < b.order || (a.order == b.order && a.i < b.i); };
    auto area = [](const Cand& k) { return (k.x1 - k.x0) * (k.y1 - k.y0); };
    auto same = [](const phoenix_theme::Hsla& a, const phoenix_theme::Hsla& b) {
        return AbsF(a.h - b.h) <= 0.002f && AbsF(a.s - b.s) <= 0.002f && AbsF(a.l - b.l) <= 0.002f &&
               AbsF(a.a - b.a) <= 0.002f;
    };
    constexpr float kSlack = 2.0f;
    for (;;) {
        // the biggest box not yet placed starts a panel; of the boxes nearly as
        // big that lie over it, the one in front keeps the glass
        Cand* big = nullptr;
        for (Cand& c : cands) {
            if (c.keeper || c.hidden) continue;
            if (!big || area(c) > area(*big)) big = &c;
        }
        if (!big) break;
        Cand* k = big;
        for (Cand& c : cands) {
            if (c.keeper || c.hidden || !same(c.c, big->c) || area(c) < 0.9f * area(*big)) continue;
            if (c.x0 < big->x0 - kSlack || c.y0 < big->y0 - kSlack || c.x1 > big->x1 + kSlack || c.y1 > big->y1 + kSlack) {
                continue;
            }
            if (before(*k, c)) k = &c;
        }
        k->keeper = true;
        for (Cand& c : cands) {
            if (c.keeper || c.hidden || !same(c.c, k->c)) continue;
            if (c.x0 < k->x0 - kSlack || c.y0 < k->y0 - kSlack || c.x1 > k->x1 + kSlack || c.y1 > k->y1 + kSlack) continue;
            if (c.order > k->order) {
                c.keeper = true;  // in a layer above it: its copies would keep the panel from being drawn there
                continue;
            }
            c.hidden = true;
        }
        if (!big->keeper && !big->hidden) big->keeper = true;  // not inside the box chosen: a panel of its own
    }
    for (const Cand& a : cands) {
        if (!a.hidden) continue;
        phoenix_theme::Hsla c = a.c;
        if (theme.bg_primary.set) {
            c.h = theme.bg_primary.color.h;
            c.s = theme.bg_primary.color.s;
            c.l = theme.bg_primary.color.l;
        }
        c.a = 0.0f;
        memcpy(data + static_cast<size_t>(a.i) * ql.stride + ql.offBgSolid, &c, sizeof(c));
        if (tracing && a.i < g_quadRules.size()) g_quadRules[a.i] = "panel glass within the panel's own glass";
        bool seen = false;
        for (const auto& r : g_hiddenGlassSeen) {
            seen = seen || (r[0] == a.x0 && r[1] == a.y0 && r[2] == a.x1 && r[3] == a.y1);
        }
        if (seen) continue;
        float* slot = g_hiddenGlassSeen[g_hiddenGlassNext++ % 16];
        slot[0] = a.x0;
        slot[1] = a.y0;
        slot[2] = a.x1;
        slot[3] = a.y1;
        if (DiagSlot(&g_diagHiddenGlass, kDiagHiddenGlassMax)) {
            char buf[200] = {};
            snprintf(buf, sizeof(buf), "Diag: panel glass #%u within the panel's own glass made see-through at %d,%d %dx%d",
                     a.i, static_cast<int>(a.x0), static_cast<int>(a.y0), static_cast<int>(a.x1 - a.x0),
                     static_cast<int>(a.y1 - a.y0));
            Log(buf);
        }
    }
}

// After the live quads GPUI uploads copies of the ones it takes for opaque
// (same order and bounds, a smaller clip) and draws them first, without
// blending and front to back; then it draws every live quad, those too, over
// them. A panel made glass was so drawn twice where its copy lay: two layers
// in some parts of the thread (its sides and the band under its header) and
// one in the rest. The copies of the panels docked at the right now leave only
// the window's own background there (as the window-sized ones do), and the
// panel itself is drawn over it once. Other boxes keep their look.
constexpr LONG kDiagClearedCopiesMax = 8;
inline volatile LONG g_diagClearedCopies = 0;
inline void ClearSeeThroughCopies(uint8_t* data, UINT count, UINT liveCount, const QuadLayout& ql, float vpW,
                                  const phoenix_theme::Theme& theme, bool tracing) {
    if (liveCount >= count || g_upload.mode.size() < count) return;
    auto keyOf = [&](const uint8_t* q) {
        uint32_t order = 0;
        memcpy(&order, q + ql.offOrder, sizeof(order));
        float b[4] = {};
        memcpy(b, q + ql.offBounds, sizeof(b));
        uint64_t k = 1469598103934665603ULL ^ order;
        for (float v : b) {
            k = (k ^ static_cast<uint64_t>(static_cast<uint32_t>(static_cast<int32_t>(v * 64.0f)))) * 1099511628211ULL;
        }
        return k;
    };
    static thread_local std::unordered_map<uint64_t, UINT> live;
    live.clear();
    for (UINT j = 0; j < liveCount; ++j) {
        const uint8_t* q = data + static_cast<size_t>(j) * ql.stride;
        float b[4] = {};
        memcpy(b, q + ql.offBounds, sizeof(b));
        if (b[2] > 0.0f && b[3] > 0.0f) live.emplace(keyOf(q), j);
    }
    UINT cleared = 0;
    for (UINT i = liveCount; i < count; ++i) {
        uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
        float b[4] = {};
        memcpy(b, q + ql.offBounds, sizeof(b));
        if (!(b[2] > 0.0f && b[3] > 0.0f) || i >= g_origQuads.size() || g_origQuads[i].tag != 0) continue;
        auto it = live.find(keyOf(q));
        if (it == live.end()) continue;  // not a copy of a live quad
        const uint8_t* orig = data + static_cast<size_t>(it->second) * ql.stride;
        phoenix_theme::Hsla oc{};
        memcpy(&oc, orig + ql.offBgSolid, sizeof(oc));
        if (g_upload.mode[it->second] != kQuadOverwrite || oc.a >= 0.999f) continue;
        const bool rightPanel = it->second < g_uploadRoles.size() &&
                                g_uploadRoles[it->second] == static_cast<uint8_t>(phoenix_theme::QuadRole::Sidebar) &&
                                b[0] >= vpW * 0.5f;
        if (!rightPanel) continue;
        phoenix_theme::Hsla c = oc;
        if (theme.bg_primary.set) {
            c.h = theme.bg_primary.color.h;
            c.s = theme.bg_primary.color.s;
            c.l = theme.bg_primary.color.l;
        }
        c.a = 0.0f;
        memcpy(q + ql.offBgSolid, &c, sizeof(c));
        g_upload.mode[i] = kQuadOverwrite;
        if (tracing && i < g_quadRules.size()) g_quadRules[i] = "copy of a see-through box";
        ++cleared;
    }
    if (cleared && DiagSlot(&g_diagClearedCopies, kDiagClearedCopiesMax)) {
        Log("Diag: " + std::to_string(cleared) + " copies of see-through boxes made see-through in an upload of " +
            std::to_string(liveCount) + " live quads");
    }
}

inline void TraceQuadPoints(const uint8_t* data, UINT count, UINT liveCount, const QuadLayout& ql, UINT batchSeq,
                            bool hasContentMask) {
    if (g_origQuads.size() < count || g_quadRules.size() < count) return;
    for (size_t p = 0; p < kTracePointCount; ++p) {
        if (InterlockedCompareExchange(&g_diagTraceCounts[p], 0, 0) >= kDiagTracePerPoint) continue;
        // the thread's points only while a panel is docked at the right
        if (IsThreadPoint(p) && g_upload.thread <= 0.0f) continue;
        const float px = g_tracePoints[p].x, py = g_tracePoints[p].y;
        uint64_t sig = 1469598103934665603ULL;
        std::string items;
        UINT n = 0;
        for (UINT i = 0; i < count; ++i) {
            const uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
            if (!QuadCoversPoint(q, ql, hasContentMask, px, py)) continue;
            float b[4] = {};
            memcpy(b, q + ql.offBounds, sizeof(b));
            float m[4] = {};
            if (hasContentMask) memcpy(m, q + ql.offContentMask, sizeof(m));
            const OrigQuad& o = g_origQuads[i];
            phoenix_theme::Hsla sc{}, c0{}, c1{};
            memcpy(&sc, q + ql.offBgSolid, sizeof(sc));
            memcpy(&c0, q + ql.offBgColor0, sizeof(c0));
            memcpy(&c1, q + ql.offBgColor1, sizeof(c1));
            float radii[4] = {};
            memcpy(radii, q + ql.offCornerRadii, sizeof(radii));
            const float maxR = (std::max)((std::max)(radii[0], radii[1]), (std::max)(radii[2], radii[3]));
            float bw[4] = {};
            if (ql.hasBorderWidths) memcpy(bw, q + ql.offBorderWidths, sizeof(bw));
            phoenix_theme::Hsla border{};
            memcpy(&border, q + ql.offBorderColor, sizeof(border));
            uint32_t order = 0;
            if (ql.hasOrder) memcpy(&order, q + ql.offOrder, sizeof(order));
            const char mode = i < g_upload.mode.size()
                                  ? (g_upload.mode[i] == kQuadOverwrite ? 'O' : g_upload.mode[i] == kQuadEither ? 'E' : 'B')
                                  : '?';
            char clip[64] = {};
            const bool sameClip = !hasContentMask || (m[0] == b[0] && m[1] == b[1] && m[2] == b[2] && m[3] == b[3]);
            if (!sameClip) {
                snprintf(clip, sizeof(clip), " clip %d,%d %dx%d", static_cast<int>(m[0]), static_cast<int>(m[1]),
                         static_cast<int>(m[2]), static_cast<int>(m[3]));
            }
            char borders[64] = {};
            if (bw[0] > 0.0f || bw[1] > 0.0f || bw[2] > 0.0f || bw[3] > 0.0f) {
                snprintf(borders, sizeof(borders), " border %.0f,%.0f,%.0f,%.0f %.2f,%.2f,%.2f,%.2f", bw[0], bw[1], bw[2],
                         bw[3], border.h, border.s, border.l, border.a);
            }
            char buf[360] = {};
            if (o.tag == 0) {
                snprintf(buf, sizeof(buf), "%s#%u%s o%u %c solid %.2f,%.2f,%.2f a%.2f>%.2f [%d,%d %dx%d%s] r%.0f%s %s",
                         n ? "; " : "", i, i >= liveCount ? "*" : "", order, mode, o.solid.h, o.solid.s, o.solid.l,
                         o.solid.a, sc.a, static_cast<int>(b[0]), static_cast<int>(b[1]), static_cast<int>(b[2]),
                         static_cast<int>(b[3]), clip, maxR, borders, g_quadRules[i] ? g_quadRules[i] : "-");
            } else {
                snprintf(buf, sizeof(buf), "%s#%u%s o%u %c tag%u %.2f,%.2f,%.2f a%.2f/%.2f>%.2f/%.2f [%d,%d %dx%d%s] r%.0f%s %s",
                         n ? "; " : "", i, i >= liveCount ? "*" : "", order, mode, o.tag, o.c0.h, o.c0.s, o.c0.l, o.c0.a,
                         o.c1.a, c0.a, c1.a, static_cast<int>(b[0]), static_cast<int>(b[1]), static_cast<int>(b[2]),
                         static_cast<int>(b[3]), clip, maxR, borders, g_quadRules[i] ? g_quadRules[i] : "-");
            }
            items += buf;
            ++n;
            const int vals[11] = {static_cast<int>(i), static_cast<int>(o.tag), static_cast<int>(b[0]), static_cast<int>(b[1]),
                                  static_cast<int>(b[2]), static_cast<int>(b[3]), static_cast<int>(o.solid.a * 100.0f + o.c0.a * 10.0f),
                                  static_cast<int>(sc.a * 100.0f + c0.a * 10.0f), static_cast<int>(m[1]), static_cast<int>(m[3]),
                                  static_cast<int>(mode)};
            for (int v : vals) sig = (sig ^ static_cast<uint64_t>(static_cast<uint32_t>(v))) * 1099511628211ULL;
        }
        if (!n) continue;
        std::vector<uint64_t>& seen = g_traceSeen[p];
        if (std::find(seen.begin(), seen.end(), sig) != seen.end()) continue;
        if (seen.size() >= 64) seen.erase(seen.begin());
        seen.push_back(sig);
        if (!DiagSlot(&g_diagTraceCounts[p], kDiagTracePerPoint)) continue;
        const float* u = g_threadUpdateRect;
        char head[220] = {};
        snprintf(head, sizeof(head), "Diag: quads over %s %d,%d in upload %u (%u live of %u, update #%u at %d,%d %dx%d): ",
                 g_tracePoints[p].name, static_cast<int>(px), static_cast<int>(py), batchSeq, liveCount, count,
                 g_threadUpdateSerial, static_cast<int>(u[0]), static_cast<int>(u[1]), static_cast<int>(u[2]),
                 static_cast<int>(u[3]));
        Log(std::string(head) + items);
    }
}

// --- The channel list under the user panel ------------------------------------
// The user panel at the bottom left is opaque to Discord, so a small repaint
// around it (hovering your name or a button) leaves out what lies behind it,
// the channel list's background too. A full repaint draws that background under
// the panel's glass from where the list starts. The panel showed a seam where
// the list begins and lighter boxes where it had been repainted. The list's
// background, its border and the copies of it drawn first (above the panel,
// beside it and below it) now end where the panel begins, the way the small
// repaints draw them.
inline volatile LONG g_loggedDockTrim = 0;
inline void TrimSidebarUnderDock(uint8_t* data, UINT count, UINT liveCount, const QuadLayout& ql, float vpH) {
    const UINT live = liveCount < count ? liveCount : count;
    if (vpH < 300.0f || live == 0 || g_origQuads.size() < count || g_uploadRoles.size() < count) return;
    // The panel: boxes Discord draws opaque in the bottom left corner, across the
    // server list and the channel list, stacked up from the bottom. A box is drawn
    // in pieces; its edges share the channel list's layer and come after the list.
    float top = vpH, left = 0.0f, right = 0.0f;
    uint32_t order = 0;
    UINT first = 0;  // the panel's first piece in its layer
    bool found = false;
    for (int pass = 0; pass < 4; ++pass) {
        bool grew = false;
        for (UINT i = 0; i < live; ++i) {
            const OrigQuad& o = g_origQuads[i];
            if (o.tag != 0 || o.solid.a < 0.999f) continue;
            const uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
            float b[4] = {};
            memcpy(b, q + ql.offBounds, sizeof(b));
            if (b[0] > 16.0f || b[2] < 150.0f || b[2] > 420.0f || b[3] < 30.0f || b[3] > 260.0f) continue;
            const float bottom = b[1] + b[3];
            const bool atBottom = bottom >= vpH - 16.0f && b[1] >= vpH * 0.5f;
            const bool onTop = found && bottom >= top - 16.0f && bottom <= top + 16.0f;
            if (!(atBottom || onTop) || b[1] >= top) continue;
            uint32_t layer = 0;
            memcpy(&layer, q + ql.offOrder, sizeof(layer));
            top = b[1];
            if (!found || layer > order) {
                order = layer;
                first = i;
            } else if (layer == order && i < first) {
                first = i;
            }
            left = found ? (std::min)(left, b[0]) : b[0];
            right = found ? (std::max)(right, b[0] + b[2]) : b[0] + b[2];
            found = true;
            grew = true;
        }
        if (!grew) break;
    }
    if (!found) return;
    auto trim = [&](uint8_t* q) {
        float m[4] = {};
        memcpy(m, q + ql.offContentMask, sizeof(m));
        if (!(m[2] > 0.0f && m[3] > 0.0f) || m[1] + m[3] <= top) return false;
        m[3] = (std::max)(0.0f, top - m[1]);
        memcpy(q + ql.offContentMask, m, sizeof(m));
        return true;
    };
    // The list behind the panel, from above it down under it: in a lower layer,
    // or in the panel's own layer before it. Its copies (past the live quads) keep
    // its layer and box with a smaller clip.
    const uint8_t sidebar = static_cast<uint8_t>(phoenix_theme::QuadRole::Sidebar);
    UINT trimmed = 0;
    for (UINT i = 0; i < count; ++i) {
        if (g_uploadRoles[i] != sidebar) continue;
        uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
        float b[4] = {};
        memcpy(b, q + ql.offBounds, sizeof(b));
        uint32_t layer = 0;
        memcpy(&layer, q + ql.offOrder, sizeof(layer));
        const bool behind = layer < order || (layer == order && (i >= live || i < first));
        if (!behind || b[0] > 120.0f || b[0] < left || b[0] + b[2] > right + 12.0f || b[1] >= top ||
            b[1] + b[3] <= top + 1.0f || !trim(q)) {
            continue;
        }
        ++trimmed;
    }
    if (trimmed > 0 && InterlockedCompareExchange(&g_loggedDockTrim, 1, 0) == 0) {
        Log("User panel found at y=" + std::to_string(static_cast<int>(top)) +
            ": the channel list's glass now ends there in every repaint");
    }
}

// --- Images over the whole page -----------------------------------------------
// A voice channel's call view draws its background as one image over the page,
// black at the top and blue lower down, where every other page shows the
// wallpaper. It runs from the page's left edge from top to bottom of the window,
// up to the window's edge or a panel docked at the right. Pictures (attachments,
// the media viewer, avatars, a profile's panel image) never fill a page like
// that, and a page background stretched from a small texture is caught too.
// Such images are hidden, so the wallpaper shows there like on the other pages.
struct SeenLargeImage {
    int x, y, w, h;
};
inline std::vector<SeenLargeImage> g_loggedLargeImages;  // guarded by g_d3dLock

inline void HidePageBackgroundImages(uint8_t* data, UINT byteSize) {
    const PolyLayout pl = GetPolyLayoutSnapshot();
    if (!pl.reflected || pl.stride < 64 || !InBounds(pl.stride, pl.offOpacity, 4) || !InBounds(pl.stride, pl.offBounds, 16) ||
        !InBounds(pl.stride, pl.offTileSize, 8)) {
        return;
    }
    AcquireSRWLockShared(&g_d3dLock);
    const float vpW = static_cast<float>(g_viewportW), vpH = static_cast<float>(g_viewportH);
    ReleaseSRWLockShared(&g_d3dLock);
    if (vpW < 400.0f || vpH < 300.0f) return;
    const UINT count = byteSize / pl.stride;
    for (UINT i = 0; i < count; ++i) {
        uint8_t* sprite = data + static_cast<size_t>(i) * pl.stride;
        float b[4] = {};
        memcpy(b, sprite + pl.offBounds, sizeof(b));
        if (!(b[2] > 0.0f && b[3] > 0.0f) || b[2] * b[3] < vpW * vpH * 0.5f) continue;
        float opacity = 0.0f;
        memcpy(&opacity, sprite + pl.offOpacity, sizeof(opacity));
        if (!(opacity > 0.0f)) continue;
        int32_t tile[2] = {};
        memcpy(tile, sprite + pl.offTileSize, sizeof(tile));
        const float tw = static_cast<float>(tile[0]), th = static_cast<float>(tile[1]);
        const bool stretched = tile[0] > 0 && tile[1] > 0 && (b[2] >= 2.0f * tw || b[3] >= 2.0f * th);
        // from the page's left edge, top to bottom, up to the window's edge or a panel docked at the right
        const bool fillsPage = b[0] >= 160.0f && b[0] <= 420.0f && b[2] >= vpW * 0.45f && b[1] <= 64.0f &&
                               b[1] + b[3] >= vpH - 24.0f;
        const bool hide = stretched || fillsPage;
        if (hide) {
            const float none = 0.0f;
            memcpy(sprite + pl.offOpacity, &none, sizeof(none));
        }
        // once per place, so a page that keeps its image can be found in the log
        const SeenLargeImage seen{static_cast<int>(b[0]), static_cast<int>(b[1]), static_cast<int>(b[2]), static_cast<int>(b[3])};
        bool fresh = false;
        AcquireSRWLockExclusive(&g_d3dLock);
        if (g_loggedLargeImages.size() < 16 &&
            std::none_of(g_loggedLargeImages.begin(), g_loggedLargeImages.end(), [&seen](const SeenLargeImage& e) {
                return e.x == seen.x && e.y == seen.y && e.w == seen.w && e.h == seen.h;
            })) {
            g_loggedLargeImages.push_back(seen);
            fresh = true;
        }
        ReleaseSRWLockExclusive(&g_d3dLock);
        if (fresh) {
            char buf[200] = {};
            snprintf(buf, sizeof(buf), "Large image at %d,%d %dx%d from a %dx%d texture: %s", seen.x, seen.y, seen.w, seen.h,
                     tile[0], tile[1], hide ? "hidden, the wallpaper shows instead" : "kept");
            Log(buf);
        }
    }
}

inline void TransformBufferData(BufferKind kind, uint8_t* data, UINT byteSize,
                                const phoenix_theme::Theme& theme, bool hasWallpaper) {
    if ((!theme.active && !hasWallpaper) || !data || byteSize == 0) return;

    if (kind == BufferKind::Quads) {
        const QuadLayout ql = GetQuadLayoutSnapshot();
        if (ql.stride < 128 ||
            !InBounds(ql.stride, ql.offBounds, 16) ||
            !InBounds(ql.stride, ql.offBgTag, 4) ||
            !InBounds(ql.stride, ql.offBgSolid, 16) ||
            !InBounds(ql.stride, ql.offBorderColor, 16) ||
            !InBounds(ql.stride, ql.offCornerRadii, 16)) {
            return;
        }
        const bool hasContentMask = InBounds(ql.stride, ql.offContentMask, 16);
        const bool hasGradientColors = InBounds(ql.stride, ql.offBgColor0, 16) &&
                                       InBounds(ql.stride, ql.offBgColor1, 16);
        const UINT count = byteSize / ql.stride;
        // GPUI draws quads in rising order and uploads only as many as a draw
        // uses; past them the buffer holds older quads, whose order drops.
        UINT liveCount = count;
        if (ql.hasOrder) {
            uint32_t prevOrder = 0;
            for (UINT i = 0; i < count; ++i) {
                uint32_t order = 0;
                memcpy(&order, data + static_cast<size_t>(i) * ql.stride + ql.offOrder, sizeof(order));
                if (i > 0 && order < prevOrder) {
                    liveCount = i;
                    break;
                }
                prevOrder = order;
            }
        }
        const ULONGLONG nowMs = GetTickCount64();
        const UINT batchSeq = ++g_quadBatchSeq;
        if (hasWallpaper && count >= 32 && DiagSlot(&g_diagLiveCounts, kDiagLiveCountMax)) {
            char lbuf[128] = {};
            snprintf(lbuf, sizeof(lbuf), "Diag: quad upload %u of %u slots, %u in draw order", batchSeq, count, liveCount);
            Log(lbuf);
        }

        // Use exact swapchain viewport dimensions (immune to 10,000px tall scroll containers!)
        AcquireSRWLockShared(&g_d3dLock);
        float vpW = static_cast<float>(g_viewportW);
        float vpH = static_cast<float>(g_viewportH);
        ReleaseSRWLockShared(&g_d3dLock);
        if (vpW < 400.0f || vpH < 300.0f) {
            for (UINT i = 0; i < count; ++i) {
                float b[4] = {};
                memcpy(b, data + static_cast<size_t>(i) * ql.stride + ql.offBounds, sizeof(b));
                if (b[2] <= 4096.0f && b[3] <= 2560.0f) {
                    if (b[2] > vpW) vpW = b[2];
                    if (b[3] > vpH) vpH = b[3];
                }
            }
        }

        UINT touched = 0;
        UINT changedColors = 0;
        bool seenFullWindowRoot = false;
        bool wantLog = (InterlockedCompareExchange(&g_diagQuadLogs, 0, 0) > 0);
        std::string sampleDiag;
        CensusBatch census;
        CensusBegin(census, hasWallpaper);

        // What each quad was before the theme, for its drawing mode and the traces.
        const bool tracing = hasWallpaper && TraceActive();
        g_upload.mode.assign(count, kQuadBlend);
        g_upload.opaque.assign(count, 0);
        g_upload.key.assign(count, 0);
        g_uploadRoles.assign(count, 0);
        g_uploadLive = liveCount;
        g_uploadSeq = batchSeq;
        g_uploadSeeThrough = 0;
        if (g_origQuads.size() < count) g_origQuads.resize(count);
        if (tracing) g_quadRules.assign(count, nullptr);
        for (UINT i = 0; i < count; ++i) {
            const uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
            OrigQuad& o = g_origQuads[i];
            memcpy(&o.tag, q + ql.offBgTag, sizeof(o.tag));
            memcpy(&o.solid, q + ql.offBgSolid, sizeof(o.solid));
            if (hasGradientColors) {
                memcpy(&o.c0, q + ql.offBgColor0, sizeof(o.c0));
                memcpy(&o.c1, q + ql.offBgColor1, sizeof(o.c1));
            } else {
                o.c0 = phoenix_theme::Hsla{};
                o.c1 = phoenix_theme::Hsla{};
            }
        }

        for (UINT i = 0; i < count; ++i) {
            uint8_t* q = data + static_cast<size_t>(i) * ql.stride;

            float bounds[4] = {}; // origin.x, origin.y, size.x, size.y
            memcpy(bounds, q + ql.offBounds, sizeof(bounds));
            const float x = bounds[0], y = bounds[1], w = bounds[2], h = bounds[3];

            const bool isLargePanel = (w >= 96.0f && h >= 48.0f) ||
                                      (w >= 44.0f && h >= 200.0f) ||
                                      (w >= 200.0f && h >= 28.0f);

            phoenix_theme::QuadRole role = phoenix_theme::QuadRole::Default;
            bool isLateFullWindow = false;
            if (vpW >= 400.0f && vpH >= 300.0f) {
                if (w >= vpW * 0.85f && h >= vpH * 0.85f) {
                    // Early window-sized quads (i < 8) are the window's own background. A later one
                    // is either the dark scrim behind a modal or an image viewer, which must keep its
                    // dimming, or a colored layer such as a Nitro client theme's gradient, which is
                    // recolored like any other quad. Only the color tells them apart (see below).
                    if (i < 8) {
                        role = phoenix_theme::QuadRole::FullWindowRoot;
                    } else {
                        isLateFullWindow = true;
                    }
                } else if (x <= 12.0f && w >= 44.0f && w <= 96.0f && h >= vpH * 0.50f) {
                    role = phoenix_theme::QuadRole::ServerRail;
                } else if (w >= 140.0f && h >= vpH * 0.50f && (y + h) >= vpH - 8.0f &&
                           ((w <= 380.0f && (x <= 120.0f || (x + w) >= vpW - 40.0f)) ||
                            // wider panels docked at the right edge, such as Active Now
                            (w <= 480.0f && (x + w) >= vpW - 40.0f))) {
                    role = phoenix_theme::QuadRole::Sidebar;
                } else if (y <= 56.0f && w >= vpW * 0.45f && h >= 24.0f && h <= 64.0f) {
                    role = phoenix_theme::QuadRole::HeaderBar;
                } else if (w >= vpW * 0.45f && h >= vpH * 0.45f) {
                    role = phoenix_theme::QuadRole::MainPane;
                }
            }
            uint32_t tag = 0;
            memcpy(&tag, q + ql.offBgTag, sizeof(tag));
            if (isLateFullWindow) {
                // Anything but a dark scrim is part of the window's background, so a wallpaper
                // shows through it the same way.
                bool darkScrim = false;
                if (tag == 0) {
                    phoenix_theme::Hsla solid{};
                    memcpy(&solid, q + ql.offBgSolid, sizeof(solid));
                    darkScrim = solid.a < 0.96f && solid.l <= 0.15f;
                    if (hasWallpaper) NoteLateWindowQuad(i, tag, solid, darkScrim);
                }
                if (!darkScrim) {
                    role = phoenix_theme::QuadRole::FullWindowRoot;
                    isLateFullWindow = false;
                }
            }
            const bool isFullWindowRoot = (role == phoenix_theme::QuadRole::FullWindowRoot);
            g_uploadRoles[i] = static_cast<uint8_t>(role);
            if (role == phoenix_theme::QuadRole::Sidebar && x <= 120.0f) {
                StructuralRect& sb = g_leftSidebar;
                if (sb.w > 0.0f && sb.serial == g_threadUpdateSerial) {
                    const float x1 = (std::max)(sb.x + sb.w, x + w);
                    const float y1 = (std::max)(sb.y + sb.h, y + h);
                    sb.x = (std::min)(sb.x, x);
                    sb.y = (std::min)(sb.y, y);
                    sb.w = x1 - sb.x;
                    sb.h = y1 - sb.y;
                } else {
                    sb = StructuralRect{x, y, w, h, g_threadUpdateSerial};
                }
                g_leftSidebarSeenMs = nowMs;
            }

            // Seamless server rail: when Discord's vertical server rail ends above the floating
            // bottom-left user dock, extend its background rect to the bottom of the viewport
            // so no bright un-tinted gap pokes out around the rounded user dock corners.
            if (hasWallpaper && role == phoenix_theme::QuadRole::ServerRail &&
                vpH >= 300.0f && (y + h) < vpH - 4.0f && (y + h) >= vpH * 0.65f) {
                bounds[3] = vpH - y;
                memcpy(q + ql.offBounds, bounds, sizeof(bounds));
                if (hasContentMask) {
                    float mask[4] = {};
                    memcpy(mask, q + ql.offContentMask, sizeof(mask));
                    if (mask[2] > 0.0f && mask[3] > 0.0f && (mask[1] + mask[3]) < vpH - 4.0f &&
                        (mask[1] + mask[3]) >= (y + h) - 8.0f) {
                        mask[3] = vpH - mask[1];
                        memcpy(q + ql.offContentMask, mask, sizeof(mask));
                    }
                }
            }

            if (tag == 0) {
                phoenix_theme::Hsla solid{};
                memcpy(&solid, q + ql.offBgSolid, sizeof(solid));
                if (solid.a > 0.005f && solid.a <= 1.001f) {
                    // A scrim is a dark, translucent solid; Discord's are near-black.
                    const bool darkTranslucent = solid.a < 0.96f && solid.l <= 0.15f;
                    const bool effectiveModalScrim = (isLateFullWindow || isFullWindowRoot) && darkTranslucent;
                    const bool effectiveFullRoot = isFullWindowRoot && !effectiveModalScrim;
                    if (effectiveModalScrim) {
                        if (hasWallpaper && i < liveCount && solid.a >= 0.3f) {
                            const bool acrossWindow = x <= 4.0f && w >= vpW * 0.98f;
                            NoteScrim(i, x, y, w, h, solid, acrossWindow);
                            if (acrossWindow) NoteBackdrop(batchSeq, i);
                        }
                        if (tracing) g_quadRules[i] = "window-sized dark layer";
                        touched++;
                        continue;
                    }
                    bool isPrimaryFullRoot = false;
                    if (effectiveFullRoot && !seenFullWindowRoot) {
                        seenFullWindowRoot = true;
                        isPrimaryFullRoot = true;
                    }
                    phoenix_theme::Hsla before = solid;
                    if (theme.active) {
                        phoenix_theme::RemapQuadColor(theme, solid, isLargePanel, false, hasWallpaper, effectiveFullRoot, role);
                        // Window-sized quads stay fully see-through. The first one per batch
                        // used to keep a tint, but GPUI uploads several batches per frame and
                        // those tints stacked into a solid cover; the wallpaper paint carries
                        // the tint now.
                        (void)isPrimaryFullRoot;
                    } else if (hasWallpaper) {
                        if (effectiveFullRoot) {
                            solid.a = 0.0f;
                        } else if (role == phoenix_theme::QuadRole::MainPane) {
                            solid.a = 0.0f;
                        } else if (role == phoenix_theme::QuadRole::ServerRail || role == phoenix_theme::QuadRole::Sidebar || role == phoenix_theme::QuadRole::HeaderBar) {
                            solid.a = (std::min)(solid.a, theme.panel_opacity * 0.42f);
                        } else if (isLargePanel && solid.a >= 0.35f) {
                            solid.a = (std::min)(solid.a, theme.panel_opacity);
                        }
                    }
                    if (hasWallpaper) {
                        float clip[4] = {};
                        if (hasContentMask) memcpy(clip, q + ql.offContentMask, sizeof(clip));
                        float radii[4] = {};
                        memcpy(radii, q + ql.offCornerRadii, sizeof(radii));
                        const float minRadius = (std::min)((std::min)(radii[0], radii[1]), (std::min)(radii[2], radii[3]));
                        const float maxRadius = (std::max)((std::max)(radii[0], radii[1]), (std::max)(radii[2], radii[3]));
                        const bool track = i < liveCount && InThreadUpdate(x, y, w, h);
                        AdjustFloatingSurface(theme, solid, before, role, x, y, w, h, vpW, vpH,
                                              hasContentMask ? clip : nullptr, minRadius, maxRadius, track,
                                              AfterBackdrop(batchSeq, i), nowMs);
                        if (tracing) g_quadRules[i] = g_lastRule;
                        if (i < liveCount) {
                            NoteRegionQuad(i, static_cast<int>(role), x, y, w, h, hasContentMask ? clip : nullptr,
                                           minRadius, maxRadius, before, solid, vpW, vpH);
                        }
                    }
                    if (before.h != solid.h || before.s != solid.s || before.l != solid.l || before.a != solid.a) {
                        changedColors++;
                    }
                    memcpy(q + ql.offBgSolid, &solid, sizeof(solid));
                    {
                        float clipv[4] = {};
                        if (hasContentMask) memcpy(clipv, q + ql.offContentMask, sizeof(clipv));
                        CensusQuad(census, i, static_cast<int>(role), bounds, hasContentMask ? clipv : nullptr, before, solid);
                    }
                    if (w * h >= 150000.0f && InterlockedCompareExchange(&g_diagLargeQuadLogs, 0, 0) < kDiagLargeQuadLogMax &&
                        InterlockedIncrement(&g_diagLargeQuadLogs) <= kDiagLargeQuadLogMax) {
                        char lbuf[256] = {};
                        snprintf(lbuf, sizeof(lbuf),
                                 "Diag: large solid quad #%u role=%d at %d,%d size %dx%d alpha %.2f->%.2f light %.2f->%.2f viewport %dx%d into %s",
                                 i, static_cast<int>(role), static_cast<int>(x), static_cast<int>(y),
                                 static_cast<int>(w), static_cast<int>(h), before.a, solid.a, before.l, solid.l,
                                 static_cast<int>(vpW), static_cast<int>(vpH), ClearKindName(g_lastClearKind));
                        Log(lbuf);
                    }
                    if (wantLog && touched < 4) {
                        char buf[160] = {};
                        snprintf(buf, sizeof(buf), " [q%u r%d %dx%d (%.2f,%.2f,%.2f,%.2f)->(%.2f,%.2f,%.2f,%.2f)]",
                                 i, static_cast<int>(role), static_cast<int>(w), static_cast<int>(h),
                                 before.h, before.s, before.l, before.a,
                                 solid.h, solid.s, solid.l, solid.a);
                        sampleDiag += buf;
                    }
                    touched++;
                }
            } else if (tag == 1 && hasGradientColors) {
                const bool isHugeGradient = (w >= 200.0f && h >= 100.0f) || (role != phoenix_theme::QuadRole::Default);
                phoenix_theme::Hsla c0{}, c1{};
                memcpy(&c0, q + ql.offBgColor0, sizeof(c0));
                memcpy(&c1, q + ql.offBgColor1, sizeof(c1));
                if (hasWallpaper && !isFullWindowRoot && IsFadeGradient(c0, c1)) {
                    if (i < liveCount) NoteHiddenFade(x, y, w, h, c0, c1);
                    if (tracing) g_quadRules[i] = "fade hidden";
                    c0.a = 0.0f;
                    c1.a = 0.0f;
                    memcpy(q + ql.offBgColor0, &c0, sizeof(c0));
                    memcpy(q + ql.offBgColor1, &c1, sizeof(c1));
                    touched++;
                    continue;
                }
                if (hasWallpaper && !isFullWindowRoot && i < liveCount) NoteKeptGradient(i, x, y, w, h, c0, c1);
                if (tracing) g_quadRules[i] = "gradient kept";
                bool isPrimaryFullRoot = false;
                if (isFullWindowRoot && !seenFullWindowRoot && (c0.a > 0.005f || c1.a > 0.005f)) {
                    seenFullWindowRoot = true;
                    isPrimaryFullRoot = true;
                }
                (void)isPrimaryFullRoot;  // no stacked tint, as for solid quads
                if (c0.a > 0.005f && c0.a <= 1.001f) {
                    phoenix_theme::Hsla before = c0;
                    if (theme.active) {
                        phoenix_theme::RemapQuadColor(theme, c0, isLargePanel, isHugeGradient, hasWallpaper, isFullWindowRoot, role);
                    } else if (hasWallpaper && isFullWindowRoot) {
                        c0.a = 0.0f;
                    }
                    if (before.h != c0.h || before.s != c0.s || before.l != c0.l || before.a != c0.a) changedColors++;
                    memcpy(q + ql.offBgColor0, &c0, sizeof(c0));
                    if (w * h >= 150000.0f && InterlockedCompareExchange(&g_diagLargeQuadLogs, 0, 0) < kDiagLargeQuadLogMax &&
                        InterlockedIncrement(&g_diagLargeQuadLogs) <= kDiagLargeQuadLogMax) {
                        char lbuf[256] = {};
                        snprintf(lbuf, sizeof(lbuf),
                                 "Diag: large GRADIENT quad #%u role=%d at %d,%d size %dx%d alpha %.2f->%.2f light %.2f->%.2f viewport %dx%d into %s",
                                 i, static_cast<int>(role), static_cast<int>(x), static_cast<int>(y),
                                 static_cast<int>(w), static_cast<int>(h), before.a, c0.a, before.l, c0.l,
                                 static_cast<int>(vpW), static_cast<int>(vpH), ClearKindName(g_lastClearKind));
                        Log(lbuf);
                    }
                    touched++;
                }
                if (c1.a > 0.005f && c1.a <= 1.001f) {
                    phoenix_theme::Hsla before = c1;
                    if (theme.active) {
                        phoenix_theme::RemapQuadColor(theme, c1, isLargePanel, isHugeGradient, hasWallpaper, isFullWindowRoot, role);
                    } else if (hasWallpaper && isFullWindowRoot) {
                        c1.a = 0.0f;
                    }
                    if (before.h != c1.h || before.s != c1.s || before.l != c1.l || before.a != c1.a) changedColors++;
                    memcpy(q + ql.offBgColor1, &c1, sizeof(c1));
                    touched++;
                }
            }

            if (theme.active) {
                phoenix_theme::Hsla border{};
                memcpy(&border, q + ql.offBorderColor, sizeof(border));
                if (border.a > 0.005f && border.a <= 1.001f) {
                    phoenix_theme::RemapBorderColor(theme, border);
                    memcpy(q + ql.offBorderColor, &border, sizeof(border));
                }

                if (theme.has_radius_scale) {
                    float radii[4] = {};
                    memcpy(radii, q + ql.offCornerRadii, sizeof(radii));
                    bool changed = false;
                    for (int r = 0; r < 4; ++r) {
                        if (radii[r] > 0.5f && radii[r] < 24.0f) {
                            radii[r] *= theme.radius_scale;
                            changed = true;
                        }
                    }
                    if (changed) {
                        memcpy(q + ql.offCornerRadii, radii, sizeof(radii));
                    }
                }
            }
        }
        CensusEnd(census, count);
        if (hasWallpaper && ql.hasOrder && vpW >= 400.0f) {
            HideStackedPanelGlass(data, liveCount < count ? liveCount : count, ql, hasContentMask, vpW, theme, tracing);
        }
        // How the usual repaints draw each quad: opaque ones without blending.
        // Only those made see-through look different drawn with blending.
        for (UINT i = 0; i < count; ++i) {
            const OrigQuad& o = g_origQuads[i];
            const uint8_t* q = data + static_cast<size_t>(i) * ql.stride;
            float b[4] = {};
            memcpy(b, q + ql.offBounds, sizeof(b));
            const phoenix_theme::Hsla& oc = o.tag == 0 ? o.solid : o.c0;
            uint64_t k = 1469598103934665603ULL;
            const float parts[9] = {b[0], b[1], b[2], b[3], static_cast<float>(o.tag), oc.h, oc.s, oc.l, oc.a};
            for (float v : parts) {
                k = (k ^ static_cast<uint64_t>(static_cast<uint32_t>(static_cast<int32_t>(v * 1024.0f)))) * 1099511628211ULL;
            }
            g_upload.key[i] = k;
            const bool opaque = o.tag == 0 ? (o.solid.a >= 0.999f && o.solid.a <= 1.001f)
                                           : (o.tag == 1 && o.c0.a >= 0.999f && o.c1.a >= 0.999f);
            g_upload.opaque[i] = opaque ? 1 : 0;
            if (o.tag != 0 || !opaque) continue;
            phoenix_theme::Hsla now{};
            memcpy(&now, q + ql.offBgSolid, sizeof(now));
            if (now.a < 0.999f) {
                g_upload.mode[i] = kQuadOverwrite;
                if (i < liveCount) ++g_uploadSeeThrough;
            } else {
                g_upload.mode[i] = kQuadEither;
            }
        }
        if (hasWallpaper && ql.hasOrder && vpW >= 400.0f) ClearSeeThroughCopies(data, count, liveCount, ql, vpW, theme, tracing);
        if (hasWallpaper && ql.hasOrder && hasContentMask && vpW >= 400.0f) TrimSidebarUnderDock(data, count, liveCount, ql, vpH);
        if (hasWallpaper) NoteTraceCover(data, count, ql, hasContentMask, vpW);
        if (tracing) TraceQuadPoints(data, count, liveCount, ql, batchSeq, hasContentMask);
        if (wantLog && touched > 0 && InterlockedDecrement(&g_diagQuadLogs) >= 0) {
            Log("D3D11 themed quads (slots=" + std::to_string(count) +
                ", touched=" + std::to_string(touched) +
                ", changed=" + std::to_string(changedColors) +
                ", wp=" + (hasWallpaper ? "1" : "0") + ")" + sampleDiag);
        }
    } else if (kind == BufferKind::Shadows) {
        if (!hasWallpaper) return;
        const ShadowLayout sl = GetShadowLayoutSnapshot();
        if (!sl.reflected || !InBounds(sl.stride, sl.offBounds, 16) || !InBounds(sl.stride, sl.offColor, 16)) return;
        AcquireSRWLockShared(&g_d3dLock);
        const float vpW = static_cast<float>(g_viewportW);
        const float vpH = static_cast<float>(g_viewportH);
        ReleaseSRWLockShared(&g_d3dLock);
        const UINT count = byteSize / sl.stride;
        UINT hidden = 0, kept = 0;
        for (UINT i = 0; i < count; ++i) {
            uint8_t* s = data + static_cast<size_t>(i) * sl.stride;
            float b[4] = {};
            memcpy(b, s + sl.offBounds, sizeof(b));
            phoenix_theme::Hsla col{};
            memcpy(&col, s + sl.offColor, sizeof(col));
            if (col.a <= 0.003f) continue;
            // Shadows of big floating panels (popouts, menus, modals) stay and
            // mark those panels; the rest showed as dark halos over the glass.
            const bool keepShadow = vpW >= 400.0f && vpH >= 300.0f && IsFloatingRect(b[0], b[1], b[2], b[3], vpW, vpH) &&
                                    IsElevatedSize(b[2], b[3]);
            if (g_diagnostics && InterlockedCompareExchange(&g_diagTracedShadows, 0, 0) < kDiagTracedShadowMax) {
                float blur = 0.0f;
                if (sl.hasBlur) memcpy(&blur, s + sl.offBlur, sizeof(blur));
                if (!(blur >= 0.0f && blur <= 400.0f)) blur = 0.0f;
                for (size_t p = 0; p < kTracePointCount; ++p) {
                    const float px = g_tracePoints[p].x, py = g_tracePoints[p].y;
                    const float e = blur * 2.0f;
                    if (px >= b[0] - e && px < b[0] + b[2] + e && py >= b[1] - e && py < b[1] + b[3] + e &&
                        DiagFreshRect(b[0], b[1], b[2], b[3] + static_cast<float>(p)) &&
                        DiagSlot(&g_diagTracedShadows, kDiagTracedShadowMax)) {
                        char sbuf[220] = {};
                        snprintf(sbuf, sizeof(sbuf), "Diag: shadow over %s at %d,%d %dx%d blur %.1f hsla %.2f,%.2f,%.2f,%.2f %s",
                                 g_tracePoints[p].name, static_cast<int>(b[0]), static_cast<int>(b[1]),
                                 static_cast<int>(b[2]), static_cast<int>(b[3]), blur, col.h, col.s, col.l, col.a,
                                 keepShadow ? "kept" : "hidden");
                        Log(sbuf);
                    }
                }
            }
            if (keepShadow) {
                RememberShadow(b);
                kept++;
                if (DiagSlot(&g_diagShadowsKept, kDiagShadowKeptMax)) {
                    char sbuf[160] = {};
                    snprintf(sbuf, sizeof(sbuf), "Diag: shadow kept at %d,%d %dx%d hsla %.2f,%.2f,%.2f,%.2f",
                             static_cast<int>(b[0]), static_cast<int>(b[1]), static_cast<int>(b[2]),
                             static_cast<int>(b[3]), col.h, col.s, col.l, col.a);
                    Log(sbuf);
                }
                continue;
            }
            col.a = 0.0f;
            memcpy(s + sl.offColor, &col, sizeof(col));
            hidden++;
        }
        if ((hidden || kept) && DiagSlot(&g_diagShadowBatches, kDiagShadowBatchMax)) {
            char buf[96] = {};
            snprintf(buf, sizeof(buf), "Diag: shadow batch: %u hidden, %u kept", hidden, kept);
            Log(buf);
        }
    } else if (kind == BufferKind::MonoSprites && theme.active) {
        const MonoLayout ml = GetMonoLayoutSnapshot();
        if (ml.stride < 88 || !InBounds(ml.stride, ml.offColor, 16)) return;
        const UINT count = byteSize / ml.stride;
        for (UINT i = 0; i < count; ++i) {
            uint8_t* m = data + static_cast<size_t>(i) * ml.stride;
            phoenix_theme::Hsla col{};
            memcpy(&col, m + ml.offColor, sizeof(col));
            if (col.a > 0.005f && col.a <= 1.001f) {
                phoenix_theme::RemapMonoColor(theme, col);
                memcpy(m + ml.offColor, &col, sizeof(col));
            }
        }
    } else if (kind == BufferKind::PolySprites && hasWallpaper) {
        HidePageBackgroundImages(data, byteSize);
    }
}

inline bool ClassifyBufferLive(ID3D11Resource* res, BufferKind& outKind, UINT& outByteWidth) {
    outKind = BufferKind::Unknown;
    outByteWidth = 0;
    if (!res) return false;

    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return false;

    ID3D11Buffer* buf = nullptr;
    if (FAILED(res->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buf))) || !buf) {
        return false;
    }
    D3D11_BUFFER_DESC d{};
    buf->GetDesc(&d);
    buf->Release();

    // GPUI's per-batch constants: which quads a draw takes
    if ((d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) && d.ByteWidth > 0 && d.ByteWidth <= kMaxCapturedConstants) {
        outKind = BufferKind::Constants;
        outByteWidth = d.ByteWidth;
        return true;
    }

    if (!(d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)) return false;
    if (d.ByteWidth == 0 || d.ByteWidth > 64 * 1024 * 1024) return false;

    const QuadLayout ql = GetQuadLayoutSnapshot();
    const MonoLayout ml = GetMonoLayoutSnapshot();

    if (d.StructureByteStride == ql.stride) {
        outKind = BufferKind::Quads;
        outByteWidth = d.ByteWidth;
        return true;
    }

    if (d.StructureByteStride == ml.stride) {
        AcquireSRWLockShared(&g_d3dLock);
        auto it = g_monoBufferByteWidths.find(res);
        bool isMono = (it != g_monoBufferByteWidths.end() && it->second == d.ByteWidth);
        ReleaseSRWLockShared(&g_d3dLock);
        if (isMono) {
            outKind = BufferKind::MonoSprites;
            outByteWidth = d.ByteWidth;
            return true;
        }
    }

    const ShadowLayout sl = GetShadowLayoutSnapshot();
    if (sl.reflected && d.StructureByteStride == sl.stride) {
        AcquireSRWLockShared(&g_d3dLock);
        auto it = g_shadowBufferByteWidths.find(res);
        const bool isShadow = (it != g_shadowBufferByteWidths.end() && it->second == d.ByteWidth);
        ReleaseSRWLockShared(&g_d3dLock);
        if (isShadow) {
            outKind = BufferKind::Shadows;
            outByteWidth = d.ByteWidth;
            return true;
        }
    }

    const PolyLayout pl = GetPolyLayoutSnapshot();
    if (pl.reflected && d.StructureByteStride == pl.stride) {
        AcquireSRWLockShared(&g_d3dLock);
        auto it = g_polyBufferByteWidths.find(res);
        const bool isPoly = (it != g_polyBufferByteWidths.end() && it->second == d.ByteWidth);
        ReleaseSRWLockShared(&g_d3dLock);
        if (isPoly) {
            outKind = BufferKind::PolySprites;
            outByteWidth = d.ByteWidth;
            return true;
        }
    }

    return false;
}

// ============================================================================
// Re-entrancy-safe MinHook detours for d3d11.dll CContext methods
// ============================================================================

// Defined with the DirectComposition update tracking below.
inline void FlushPendingPaints(ID3D11DeviceContext* ctx, ID3D11Resource* skipRes);

inline HRESULT HandleMapCommon(
    PFN_Map origFn,
    ID3D11DeviceContext* self,
    ID3D11Resource* pResource,
    UINT subresource,
    D3D11_MAP mapType,
    UINT mapFlags,
    D3D11_MAPPED_SUBRESOURCE* pMappedResource) {
    if (!origFn) return E_FAIL;
    if (g_hookDepth > 0) {
        return origFn(self, pResource, subresource, mapType, mapFlags, pMappedResource);
    }
    HookDepthGuard guard;
    FlushPendingPaints(self, nullptr);
    HRESULT hr = origFn(self, pResource, subresource, mapType, mapFlags, pMappedResource);
    if (SUCCEEDED(hr) && pResource && pMappedResource && pMappedResource->pData && subresource == 0 &&
        (mapType == D3D11_MAP_WRITE_NO_OVERWRITE || mapType == D3D11_MAP_WRITE)) {
        // a constant buffer GPUI keeps batch offsets in, written in place
        AcquireSRWLockShared(&g_d3dLock);
        const bool batchCb = g_batchCbsDirect.count(pResource) != 0;
        ReleaseSRWLockShared(&g_d3dLock);
        if (batchCb) {
            ID3D11Buffer* buf = nullptr;
            if (SUCCEEDED(pResource->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buf))) && buf) {
                D3D11_BUFFER_DESC d{};
                buf->GetDesc(&d);
                buf->Release();
                if (d.ByteWidth > 0 && d.ByteWidth <= kMaxCapturedConstants) {
                    InterlockedIncrement(&g_cbDirectMaps);
                    DirectMap* slot = &g_directMaps[0];
                    for (DirectMap& m : g_directMaps) {
                        if (!m.res || (m.ctx == self && m.res == pResource)) {
                            slot = &m;
                            break;
                        }
                    }
                    *slot = DirectMap{self, pResource, pMappedResource->pData, d.ByteWidth};
                }
            }
        }
    }
    if (SUCCEEDED(hr) && pResource && pMappedResource && mapType == D3D11_MAP_WRITE_DISCARD) {
        phoenix_theme::Theme theme = GetActiveThemeSnapshot();
        bool hasWp = phoenix_wallpaper::HasLoadedWallpaper();
        if (theme.active || hasWp) {
            BufferKind kind = BufferKind::Unknown;
            UINT byteWidth = 0;
            if (ClassifyBufferLive(pResource, kind, byteWidth)) {
                try {
                    ActiveMap am{};
                    am.realMapped = *pMappedResource;
                    am.kind = kind;
                    am.byteWidth = byteWidth;
                    am.staging.assign(byteWidth, 0);

                    ActiveMapKey key{self, pResource, subresource};
                    AcquireSRWLockExclusive(&g_d3dLock);
                    auto& slot = g_activeMaps[key];
                    slot = std::move(am);
                    pMappedResource->pData = slot.staging.data();
                    ReleaseSRWLockExclusive(&g_d3dLock);
                } catch (...) {
                    // Never allow C++ exceptions to cross COM boundary; fall back to un-staged mapping.
                }
            }
        }
    }
    return hr;
}

inline void HandleUnmapCommon(
    PFN_Unmap origFn,
    ID3D11DeviceContext* self,
    ID3D11Resource* pResource,
    UINT subresource) {
    if (!origFn) return;
    if (g_hookDepth > 0) {
        origFn(self, pResource, subresource);
        return;
    }
    HookDepthGuard guard;
    if (pResource && subresource == 0) {
        for (DirectMap& m : g_directMaps) {
            if (m.res == pResource && m.ctx == self) {
                // GPUI has written its batch offsets; the memory is still mapped
                if (m.data) RememberConstants(pResource, m.data, m.size);
                m = DirectMap{};
            }
        }
    }
    if (pResource) {
        ActiveMap am{};
        bool found = false;
        ActiveMapKey key{self, pResource, subresource};
        AcquireSRWLockExclusive(&g_d3dLock);
        auto it = g_activeMaps.find(key);
        if (it != g_activeMaps.end()) {
            am = std::move(it->second);
            g_activeMaps.erase(it);
            found = true;
        }
        ReleaseSRWLockExclusive(&g_d3dLock);

        if (found && am.realMapped.pData && !am.staging.empty()) {
            phoenix_theme::Theme theme = GetActiveThemeSnapshot();
            bool hasWp = phoenix_wallpaper::HasLoadedWallpaper();
            TransformBufferData(am.kind, am.staging.data(), am.byteWidth, theme, hasWp);
            if (am.kind == BufferKind::Quads) RememberQuadModes(pResource);
            if (am.kind == BufferKind::Constants) {
                InterlockedIncrement(&g_cbDiscardMaps);
                RememberConstants(pResource, am.staging.data(), am.byteWidth);
            }
            memcpy(am.realMapped.pData, am.staging.data(), am.byteWidth);
        }
    }
    origFn(self, pResource, subresource);
}

inline void HandleVSSetShaderCommon(
    PFN_VSSetShader origFn,
    ID3D11DeviceContext* self,
    ID3D11VertexShader* pVertexShader,
    ID3D11ClassInstance* const* ppClassInstances,
    UINT numClassInstances) {
    if (!origFn) return;
    if (g_hookDepth > 0) {
        origFn(self, pVertexShader, ppClassInstances, numClassInstances);
        return;
    }
    HookDepthGuard guard;
    FlushPendingPaints(self, nullptr);
    origFn(self, pVertexShader, ppClassInstances, numClassInstances);
    BufferKind kind = BufferKind::Unknown;
    if (pVertexShader) {
        AcquireSRWLockShared(&g_d3dLock);
        auto it = g_vsKinds.find(pVertexShader);
        if (it != g_vsKinds.end()) kind = it->second;
        ReleaseSRWLockShared(&g_d3dLock);
    }
    AcquireSRWLockExclusive(&g_d3dLock);
    g_boundVsKind[self] = kind;
    ReleaseSRWLockExclusive(&g_d3dLock);
}

// Diagnostics: the blend state bound while GPUI's quad shader is (first four
// distinct ones). A null state means blending is off.
constexpr LONG kDiagBlendLogMax = 0;  // up to 4 for diagnostics
inline volatile LONG g_blendChecks = 0;
inline volatile LONG g_blendLogs = 0;
inline void* g_loggedBlendStates[4] = {};

inline void NoteQuadBlendState(ID3D11DeviceContext* ctx) {
    if (kDiagBlendLogMax <= 0) return;
    if (InterlockedCompareExchange(&g_blendLogs, 0, 0) >= kDiagBlendLogMax || InterlockedIncrement(&g_blendChecks) > 4000) return;
    BufferKind bound = BufferKind::Unknown;
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_boundVsKind.find(ctx);
    if (it != g_boundVsKind.end()) bound = it->second;
    ReleaseSRWLockShared(&g_d3dLock);
    if (bound != BufferKind::Quads) return;
    ID3D11BlendState* bs = nullptr;
    FLOAT factor[4] = {};
    UINT sampleMask = 0;
    ctx->OMGetBlendState(&bs, factor, &sampleMask);
    bool fresh = false;
    AcquireSRWLockExclusive(&g_d3dLock);
    const LONG n = g_blendLogs;
    bool seen = false;
    for (LONG k = 0; k < n && k < 4; ++k) seen = seen || g_loggedBlendStates[k] == static_cast<void*>(bs);
    if (!seen && n >= 0 && n < kDiagBlendLogMax) {
        g_loggedBlendStates[n] = bs;
        InterlockedIncrement(&g_blendLogs);
        fresh = true;
    }
    ReleaseSRWLockExclusive(&g_d3dLock);
    if (fresh) {
        char buf[200] = {};
        if (!bs) {
            snprintf(buf, sizeof(buf), "Diag: GPUI quads drawn with no blend state (blending off)");
        } else {
            D3D11_BLEND_DESC d{};
            bs->GetDesc(&d);
            const auto& r = d.RenderTarget[0];
            snprintf(buf, sizeof(buf), "Diag: GPUI quads drawn with blending %s: color src %d dst %d op %d, alpha src %d dst %d op %d, write mask 0x%x",
                     r.BlendEnable ? "on" : "OFF", static_cast<int>(r.SrcBlend), static_cast<int>(r.DestBlend),
                     static_cast<int>(r.BlendOp), static_cast<int>(r.SrcBlendAlpha), static_cast<int>(r.DestBlendAlpha),
                     static_cast<int>(r.BlendOpAlpha), static_cast<unsigned>(r.RenderTargetWriteMask));
        }
        Log(buf);
    }
    if (bs) bs->Release();
}

// Remembers a structured buffer bound for GPUI's shadow shader, so its next
// upload is recognised as shadows.
inline void RegisterShadowBuffer(ID3D11ShaderResourceView* srv) {
    const ShadowLayout sl = GetShadowLayoutSnapshot();
    if (!srv || !sl.reflected) return;
    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    if (!res) return;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&dim);
    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
        ID3D11Buffer* buf = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buf))) && buf) {
            D3D11_BUFFER_DESC d{};
            buf->GetDesc(&d);
            buf->Release();
            if ((d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) && d.StructureByteStride == sl.stride) {
                AcquireSRWLockExclusive(&g_d3dLock);
                g_shadowBufferByteWidths[res] = d.ByteWidth;
                ReleaseSRWLockExclusive(&g_d3dLock);
            }
        }
    }
    res->Release();
}

inline void HandleVSSetSRVsCommon(
    PFN_VSSetShaderResources origFn,
    ID3D11DeviceContext* self,
    UINT startSlot,
    UINT numViews,
    ID3D11ShaderResourceView* const* ppShaderResourceViews) {
    if (!origFn) return;
    if (g_hookDepth > 0) {
        origFn(self, startSlot, numViews, ppShaderResourceViews);
        return;
    }
    HookDepthGuard guard;
    FlushPendingPaints(self, nullptr);
    origFn(self, startSlot, numViews, ppShaderResourceViews);
    NoteQuadBlendState(self);
    if (ppShaderResourceViews && numViews > 0 && startSlot <= 1 && (startSlot + numViews) > 1) {
        ID3D11ShaderResourceView* srv = ppShaderResourceViews[1 - startSlot];
        if (srv) {
            BufferKind bound = BufferKind::Unknown;
            AcquireSRWLockShared(&g_d3dLock);
            auto it = g_boundVsKind.find(self);
            if (it != g_boundVsKind.end()) bound = it->second;
            ReleaseSRWLockShared(&g_d3dLock);

            if (bound == BufferKind::Shadows) {
                RegisterShadowBuffer(srv);
            }
            if (bound == BufferKind::PolySprites) {
                const PolyLayout pl = GetPolyLayoutSnapshot();
                ID3D11Resource* res = nullptr;
                srv->GetResource(&res);
                if (res) {
                    ID3D11Buffer* buf = nullptr;
                    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buf))) && buf) {
                        D3D11_BUFFER_DESC d{};
                        buf->GetDesc(&d);
                        buf->Release();
                        if (pl.reflected && (d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) &&
                            d.StructureByteStride == pl.stride) {
                            AcquireSRWLockExclusive(&g_d3dLock);
                            g_polyBufferByteWidths[res] = d.ByteWidth;
                            ReleaseSRWLockExclusive(&g_d3dLock);
                        }
                    }
                    res->Release();
                }
            }
            if (bound == BufferKind::MonoSprites) {
                const MonoLayout ml = GetMonoLayoutSnapshot();
                ID3D11Resource* res = nullptr;
                srv->GetResource(&res);
                if (res) {
                    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
                    res->GetType(&dim);
                    if (dim == D3D11_RESOURCE_DIMENSION_BUFFER) {
                        ID3D11Buffer* buf = nullptr;
                        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buf))) && buf) {
                            D3D11_BUFFER_DESC d{};
                            buf->GetDesc(&d);
                            buf->Release();
                            if ((d.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) &&
                                d.StructureByteStride == ml.stride) {
                                AcquireSRWLockExclusive(&g_d3dLock);
                                g_monoBufferByteWidths[res] = d.ByteWidth;
                                ReleaseSRWLockExclusive(&g_d3dLock);
                            }
                        }
                    }
                    res->Release();
                }
            }
        }
    }
}

// --- Drawing a batch of quads in parts ----------------------------------------
// See "Consistent blending" above TransformBufferData.
struct DrawStats {
    UINT serial = 0;
    UINT unblended = 0;  // quad draws without blending
    UINT blended = 0;    // quad draws with blending
    UINT redrawn = 0;    // blended draws redrawn in parts
    UINT parts = 0;
    UINT left = 0;       // blended draws with see-through opaque quads left as they were
};
inline thread_local DrawStats g_drawStats;
inline DrawStats& CurrentDrawStats() {
    if (g_drawStats.serial != g_threadUpdateSerial) {
        g_drawStats = DrawStats{};
        g_drawStats.serial = g_threadUpdateSerial;
    }
    return g_drawStats;
}

struct SubrangeSrv {
    ID3D11Resource* res = nullptr;
    UINT first = 0;
    UINT num = 0;
    ID3D11ShaderResourceView* srv = nullptr;
    ULONGLONG use = 0;
};
constexpr size_t kSubrangeSrvs = 128;
inline thread_local SubrangeSrv g_subrangeSrvs[kSubrangeSrvs];
inline thread_local ULONGLONG g_subrangeClock = 0;

// A view of `num` elements of `res` from `first`, shaped like `base`; cached.
inline ID3D11ShaderResourceView* GetSubrangeSrv(ID3D11Device* dev, ID3D11Resource* res,
                                                const D3D11_SHADER_RESOURCE_VIEW_DESC& base, UINT first, UINT num) {
    SubrangeSrv* victim = nullptr;
    for (SubrangeSrv& s : g_subrangeSrvs) {
        if (s.srv && s.res == res && s.first == first && s.num == num) {
            s.use = ++g_subrangeClock;
            return s.srv;
        }
        if (!victim || (!s.srv && victim->srv) || (s.srv && victim->srv && s.use < victim->use)) victim = &s;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC d = base;
    if (d.ViewDimension == D3D11_SRV_DIMENSION_BUFFER) {
        d.Buffer.FirstElement = first;
        d.Buffer.NumElements = num;
    } else if (d.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX) {
        d.BufferEx.FirstElement = first;
        d.BufferEx.NumElements = num;
    } else {
        return nullptr;
    }
    ID3D11ShaderResourceView* srv = nullptr;
    if (FAILED(dev->CreateShaderResourceView(res, &d, &srv)) || !srv) return nullptr;
    if (victim->srv) victim->srv->Release();
    *victim = SubrangeSrv{res, first, num, srv, ++g_subrangeClock};
    return srv;
}

struct UnblendedState {
    ID3D11Device* dev = nullptr;
    UINT8 mask = 0;
    ID3D11BlendState* state = nullptr;
};
inline thread_local UnblendedState g_unblendedStates[4];

// The blend state the usual repaints draw opaque quads with: blending off.
inline ID3D11BlendState* GetUnblendedState(ID3D11Device* dev, UINT8 writeMask) {
    for (const UnblendedState& u : g_unblendedStates) {
        if (u.state && u.dev == dev && u.mask == writeMask) return u.state;
    }
    D3D11_BLEND_DESC d{};
    d.AlphaToCoverageEnable = FALSE;
    d.IndependentBlendEnable = FALSE;
    d.RenderTarget[0].BlendEnable = FALSE;
    d.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    d.RenderTarget[0].DestBlend = D3D11_BLEND_ZERO;
    d.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    d.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    d.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    d.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    d.RenderTarget[0].RenderTargetWriteMask = writeMask;
    ID3D11BlendState* bs = nullptr;
    if (FAILED(dev->CreateBlendState(&d, &bs)) || !bs) return nullptr;
    UnblendedState* slot = &g_unblendedStates[0];
    for (UnblendedState& u : g_unblendedStates) {
        if (!u.state) {
            slot = &u;
            break;
        }
    }
    if (slot->state) slot->state->Release();
    *slot = UnblendedState{dev, writeMask, bs};
    return bs;
}

constexpr LONG kDiagDrawLogMax = 40;
constexpr LONG kDiagDrawPlainMax = 30;
constexpr UINT kMaxDrawParts = 256;
inline volatile LONG g_diagDraws = 0;
inline volatile LONG g_diagPlainDraws = 0;
inline volatile LONG g_loggedSplitUnsafe = 0;
inline volatile LONG g_loggedTooManyParts = 0;

// Whether batches are read right. Each draw is checked on its own: the batch
// constants must have been written since the last draw that used them, and
// the draw must take the quads that follow the ones drawn before it in the
// same repaint (GPUI draws them in order; the pass over the opaque copies
// after the live quads goes first, also in order). A draw without blending
// must take only quads Discord drew opaque. A draw that fails is drawn as GPUI
// drew it and teaches nothing. Batches are redrawn in parts once a few draws
// without blending checked out.
inline volatile LONG g_batchChecksOk = 0;
inline volatile LONG g_batchChecksBad = 0;
constexpr LONG kBatchChecksNeeded = 3;
constexpr LONG kDiagBatchBadMax = 6;
inline volatile LONG g_loggedBatchUnread = 0;

// Quads drawn without blending in earlier repaints (their keys), and when last.
// Kept for good: a panel can sit still for a long while between repaints.
inline thread_local std::unordered_map<uint64_t, ULONGLONG> g_unblendedSeen;

inline void NoteUnblended(uint64_t key, ULONGLONG now) {
    if (g_unblendedSeen.size() > 16384) {
        for (auto it = g_unblendedSeen.begin(); it != g_unblendedSeen.end();) {
            it = now - it->second > 600000 ? g_unblendedSeen.erase(it) : std::next(it);
        }
        if (g_unblendedSeen.size() > 16384) g_unblendedSeen.clear();
    }
    g_unblendedSeen[key] = now;
}

// The batch constants as one draw found them.
struct BatchRead {
    bool known = false;  // a start was read (or the shader has no batch constants)
    bool fresh = true;   // written since the last draw that used them
    UINT start = 0;
};
struct CbUse {
    ID3D11Resource* cb = nullptr;
    uint64_t gen = 0;
};
inline thread_local CbUse g_cbUses[8];
inline thread_local UINT g_cbUsesNext = 0;

// The first quad a draw takes, from the batch constants bound for it.
inline BatchRead ReadBatchStart(ID3D11DeviceContext* self) {
    BatchRead r{};
    const int slot = g_quadBatchSlot.load();
    const int off = g_quadBatchOffset.load();
    if (slot < 0 || off < 0) {
        r.known = g_quadVsSplitSafe.load() == 1;  // no batch constants: draws start at 0
        return r;
    }
    ID3D11Buffer* cb = nullptr;
    UINT firstConst = 0, numConst = 0;
    ID3D11DeviceContext1* ctx1 = nullptr;
    if (SUCCEEDED(self->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1))) && ctx1) {
        ctx1->VSGetConstantBuffers1(static_cast<UINT>(slot), 1, &cb, &firstConst, &numConst);
        ctx1->Release();
    } else {
        self->VSGetConstantBuffers(static_cast<UINT>(slot), 1, &cb);
    }
    if (!cb) return r;
    uint32_t v = 0;
    uint64_t gen = 0;
    if (ReadConstantU32(cb, static_cast<size_t>(firstConst) * 16 + static_cast<size_t>(off), v, gen)) {
        r.known = true;
        r.start = v;
        CbUse* use = nullptr;
        for (CbUse& u : g_cbUses) {
            if (u.cb == cb) {
                use = &u;
                break;
            }
        }
        if (use) {
            r.fresh = use->gen != gen;
        } else {
            use = &g_cbUses[g_cbUsesNext++ % 8];
            use->cb = cb;
        }
        use->gen = gen;
    } else {
        // filled in place: copy it at the next unmap
        AcquireSRWLockExclusive(&g_d3dLock);
        if (g_batchCbsDirect.size() < 64) g_batchCbsDirect.insert(cb);
        ReleaseSRWLockExclusive(&g_d3dLock);
        if (InterlockedCompareExchange(&g_loggedBatchUnread, 1, 0) == 0) {
            D3D11_BUFFER_DESC d{};
            cb->GetDesc(&d);
            char buf[320] = {};
            snprintf(buf, sizeof(buf),
                     "Diag: batch constants not read yet: %u bytes, usage %u, cpu access %u, from constant %u; constant buffers seen filled by %ld discarding maps, %ld in-place maps, %ld updates, %ld at creation",
                     d.ByteWidth, static_cast<unsigned>(d.Usage), d.CPUAccessFlags, firstConst,
                     InterlockedCompareExchange(&g_cbDiscardMaps, 0, 0), InterlockedCompareExchange(&g_cbDirectMaps, 0, 0),
                     InterlockedCompareExchange(&g_cbUpdates, 0, 0), InterlockedCompareExchange(&g_cbCreated, 0, 0));
            Log(buf);
        }
    }
    cb->Release();
    return r;
}

// Where the next draw of an upload should start, per repaint.
struct DrawCursor {
    ID3D11Resource* res = nullptr;
    UINT serial = 0;
    size_t nextLive = 0;
    size_t nextCopy = 0;
};
inline thread_local DrawCursor g_drawCursors[4];
inline thread_local UINT g_drawCursorsNext = 0;

// Whether this draw starts where GPUI's order says it should, and moves the cursor.
inline bool DrawInSequence(ID3D11Resource* res, const QuadModes& qm, size_t start, UINT inst) {
    DrawCursor* c = nullptr;
    for (DrawCursor& d : g_drawCursors) {
        if (d.res == res) {
            c = &d;
            break;
        }
    }
    if (!c) c = &g_drawCursors[g_drawCursorsNext++ % 4];
    if (c->res != res || c->serial != g_threadUpdateSerial) {
        *c = DrawCursor{res, g_threadUpdateSerial, 0, qm.live};
    }
    bool ok = false;
    if (start >= qm.live) {
        ok = start == c->nextCopy || start == qm.live;
        c->nextCopy = (ok ? start : c->nextCopy) + inst;
    } else {
        ok = start == c->nextLive || start == 0;
        c->nextLive = (ok ? start : c->nextLive) + inst;
    }
    return ok;
}

inline void LogQuadDraw(const char* what, UINT inst, size_t rangeStart, UINT batchStart, bool batchKnown,
                        UINT startInst, UINT vtx, const QuadModes* qm, UINT parts, UINT forced) {
    if (!g_diagnostics) return;
    UINT nBlend = 0, nOver = 0, nEither = 0;
    if (qm && batchKnown && startInst == 0 && rangeStart + inst <= qm->mode.size()) {
        for (UINT k = 0; k < inst; ++k) {
            const uint8_t m = qm->mode[rangeStart + k];
            nBlend += m == kQuadBlend ? 1u : 0u;
            nOver += m == kQuadOverwrite ? 1u : 0u;
            nEither += m == kQuadEither ? 1u : 0u;
        }
    }
    char buf[460] = {};
    snprintf(buf, sizeof(buf),
             "Diag: quad draw in update #%u: %u quads from %u (batch start %s, instance start %u, %u vertices), %s; upload %u has %u live; drawn: %u see-through, %u opaque made see-through (%u drawn without blending as usual), %u opaque%s",
             g_threadUpdateSerial, inst, static_cast<unsigned>(rangeStart),
             batchKnown ? std::to_string(batchStart).c_str() : "unknown", startInst, vtx, what, qm ? qm->seq : 0u,
             qm ? qm->live : 0u, nBlend, nOver, forced, nEither,
             parts ? (", in " + std::to_string(parts) + " parts").c_str() : "");
    Log(buf);
}

// --- Diagnostics: the trace points' pixels after every draw of a repaint ------
// A few repaints over the thread header (and over the dock) are followed draw
// by draw: what each draw took there and the pixels after it.
struct DrawLogPoint {
    const char* name;
    LONG x, y;
    int trace;  // index into g_tracePoints, or -1
};
inline const DrawLogPoint g_drawLogThread[] = {{"thread-top", 1700, 36, 0},  {"thread-band", 1700, 42, 1},
                                               {"thread-body", 1700, 60, 2}, {"thread-right", 1918, 60, 3},
                                               {"thread-left", 1441, 60, 4}};
inline const DrawLogPoint g_drawLogDock[] = {{"voice", 251, 990, -1},  {"voice-low", 100, 1010, -1},
                                             {"row", 252, 1045, -1},   {"dock-box", 150, 1000, 5},
                                             {"dock-left", 55, 1010, 6}};
constexpr LONG kDiagDrawLogThread = 4;
constexpr LONG kDiagDrawLogDock = 3;
inline volatile LONG g_diagDrawLogThread = 0;
inline volatile LONG g_diagDrawLogDock = 0;
struct DrawLogState {
    UINT serial = 0;
    bool decided = false;
    bool on = false;
    bool thread = false;
    UINT draws = 0;
};
inline thread_local DrawLogState g_drawLog;
inline thread_local LONG g_threadToTex[2] = {0, 0};           // texture x,y = window x,y + these
inline thread_local ID3D11Resource* g_threadUpdateRes = nullptr;  // identity only

struct StagingPixel {
    ID3D11Device* dev = nullptr;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    ID3D11Texture2D* tex = nullptr;
};
inline thread_local StagingPixel g_stagingPixel;

inline bool InThreadUpdateRect(LONG px, LONG py) {
    const float* u = g_threadUpdateRect;
    if (u[2] <= 0.0f || u[3] <= 0.0f) return true;
    const float x = static_cast<float>(px), y = static_cast<float>(py);
    return x >= u[0] && x < u[0] + u[2] && y >= u[1] && y < u[1] + u[3];
}

inline std::string ReadDrawLogPixels(ID3D11DeviceContext* ctx, bool thread) {
    ID3D11RenderTargetView* rtv = nullptr;
    ctx->OMGetRenderTargets(1, &rtv, nullptr);
    if (!rtv) return " (no render target)";
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    rtv->Release();
    if (!r) return " (no render target)";
    std::string out;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) || !tex) {
        r->Release();
        return " (render target is not a texture)";
    }
    D3D11_TEXTURE2D_DESC td{};
    tex->GetDesc(&td);
    const bool same = r == g_threadUpdateRes;
    const LONG ox = same ? g_threadToTex[0] : 0;
    const LONG oy = same ? g_threadToTex[1] : 0;
    if (!same) out += " (drawing into another texture " + std::to_string(td.Width) + "x" + std::to_string(td.Height) + ")";
    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (dev && td.SampleDesc.Count == 1) {
        if (g_stagingPixel.dev != dev || g_stagingPixel.fmt != td.Format || !g_stagingPixel.tex) {
            if (g_stagingPixel.tex) g_stagingPixel.tex->Release();
            g_stagingPixel = StagingPixel{};
            D3D11_TEXTURE2D_DESC sd{};
            sd.Width = 1;
            sd.Height = 1;
            sd.MipLevels = 1;
            sd.ArraySize = 1;
            sd.Format = td.Format;
            sd.SampleDesc.Count = 1;
            sd.Usage = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            ID3D11Texture2D* st = nullptr;
            if (SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &st)) && st) g_stagingPixel = StagingPixel{dev, td.Format, st};
        }
        const bool rgbaOrder = (td.Format == DXGI_FORMAT_R8G8B8A8_UNORM || td.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
        const DrawLogPoint* pts = thread ? g_drawLogThread : g_drawLogDock;
        const size_t n = thread ? sizeof(g_drawLogThread) / sizeof(g_drawLogThread[0])
                                : sizeof(g_drawLogDock) / sizeof(g_drawLogDock[0]);
        for (size_t i = 0; i < n && g_stagingPixel.tex; ++i) {
            const DrawLogPoint& p = pts[i];
            if (same && !InThreadUpdateRect(p.x, p.y)) continue;
            const LONG tx = p.x + ox, ty = p.y + oy;
            if (tx < 0 || ty < 0 || tx >= static_cast<LONG>(td.Width) || ty >= static_cast<LONG>(td.Height)) continue;
            D3D11_BOX box{static_cast<UINT>(tx), static_cast<UINT>(ty), 0, static_cast<UINT>(tx + 1), static_cast<UINT>(ty + 1), 1};
            ctx->CopySubresourceRegion(g_stagingPixel.tex, 0, 0, 0, 0, tex, 0, &box);
            D3D11_MAPPED_SUBRESOURCE m{};
            char buf[64] = {};
            if (SUCCEEDED(ctx->Map(g_stagingPixel.tex, 0, D3D11_MAP_READ, 0, &m)) && m.pData) {
                const uint8_t* px = static_cast<const uint8_t*>(m.pData);
                snprintf(buf, sizeof(buf), " %s %02x%02x%02x/%02x", p.name, rgbaOrder ? px[0] : px[2], px[1],
                         rgbaOrder ? px[2] : px[0], px[3]);
                ctx->Unmap(g_stagingPixel.tex, 0);
            } else {
                snprintf(buf, sizeof(buf), " %s unreadable", p.name);
            }
            out += buf;
        }
    }
    if (dev) dev->Release();
    tex->Release();
    r->Release();
    return out;
}

// What one draw did, for the draw log.
struct DrawNote {
    BufferKind kind = BufferKind::Unknown;
    UINT inst = 0;
    bool blended = false;
    bool batchKnown = false;
    bool inRange = false;
    size_t rangeStart = 0;
    const QuadModes* qm = nullptr;
    UINT parts = 0;
    const std::vector<uint8_t>* forced = nullptr;  // per instance: drawn without blending here
};

inline const char* KindName(BufferKind k) {
    switch (k) {
        case BufferKind::Quads: return "quads";
        case BufferKind::Shadows: return "shadows";
        case BufferKind::MonoSprites: return "sprites";
        default: return "other";
    }
}

// Decides, at a repaint's first quad draw, whether to follow it.
inline void MaybeStartDrawLog(ID3D11DeviceContext* ctx, const QuadModes* qm) {
    if (g_drawLog.serial != g_threadUpdateSerial) g_drawLog = DrawLogState{g_threadUpdateSerial};
    if (g_drawLog.decided) return;
    g_drawLog.decided = true;
    UINT threadIn = 0, dockIn = 0;
    for (const DrawLogPoint& p : g_drawLogThread) threadIn += InThreadUpdateRect(p.x, p.y) ? 1u : 0u;
    for (const DrawLogPoint& p : g_drawLogDock) dockIn += InThreadUpdateRect(p.x, p.y) ? 1u : 0u;
    const float* u = g_threadUpdateRect;
    const bool whole = u[2] >= 1600.0f && u[3] >= 900.0f;
    if (qm && qm->thread > 0.0f && threadIn >= 3 &&
        InterlockedCompareExchange(&g_diagDrawLogThread, 0, 0) < kDiagDrawLogThread &&
        DiagSlot(&g_diagDrawLogThread, kDiagDrawLogThread)) {
        g_drawLog.on = true;
        g_drawLog.thread = true;
    } else if (!whole && dockIn >= 3 && InterlockedCompareExchange(&g_diagDrawLogDock, 0, 0) < kDiagDrawLogDock &&
               DiagSlot(&g_diagDrawLogDock, kDiagDrawLogDock)) {
        g_drawLog.on = true;
        g_drawLog.thread = false;
    }
    if (!g_drawLog.on) return;
    char head[200] = {};
    snprintf(head, sizeof(head), "Diag: draw log of update #%u at %d,%d %dx%d, before its first quad draw:", g_threadUpdateSerial,
             static_cast<int>(u[0]), static_cast<int>(u[1]), static_cast<int>(u[2]), static_cast<int>(u[3]));
    Log(std::string(head) + ReadDrawLogPixels(ctx, g_drawLog.thread));
}

inline void LogDrawStep(ID3D11DeviceContext* ctx, const DrawNote& n) {
    if (!g_drawLog.on || g_drawLog.serial != g_threadUpdateSerial || g_drawLog.draws >= 48) return;
    ++g_drawLog.draws;
    std::string line = "Diag: draw log of update #" + std::to_string(g_threadUpdateSerial) + ", draw " +
                       std::to_string(g_drawLog.draws) + ": " + std::to_string(n.inst) + " " + KindName(n.kind) +
                       (n.blended ? " with blending" : " without blending");
    if (n.kind == BufferKind::Quads) {
        line += n.batchKnown ? " from " + std::to_string(n.rangeStart) : std::string(" from an unknown quad");
        if (n.parts) line += " in " + std::to_string(n.parts) + " parts";
        if (n.qm && n.inRange) {
            const DrawLogPoint* pts = g_drawLog.thread ? g_drawLogThread : g_drawLogDock;
            const size_t np = g_drawLog.thread ? sizeof(g_drawLogThread) / sizeof(g_drawLogThread[0])
                                               : sizeof(g_drawLogDock) / sizeof(g_drawLogDock[0]);
            std::string over;
            for (size_t i = 0; i < np; ++i) {
                if (pts[i].trace < 0 || static_cast<size_t>(pts[i].trace) >= kMaxTracePoints) continue;
                std::string ids;
                for (uint32_t q : n.qm->cover[pts[i].trace]) {
                    if (q < n.rangeStart || q >= n.rangeStart + n.inst) continue;
                    const uint8_t m = q < n.qm->mode.size() ? n.qm->mode[q] : static_cast<uint8_t>(kQuadBlend);
                    const bool f = n.forced && (q - n.rangeStart) < n.forced->size() && (*n.forced)[q - n.rangeStart];
                    ids += " #" + std::to_string(q) + (m == kQuadOverwrite ? "O" : m == kQuadEither ? "E" : "B") +
                           (f ? "!" : "");
                }
                if (!ids.empty()) over += std::string("; ") + pts[i].name + ids;
            }
            if (!over.empty()) line += " (over" + over.substr(1) + ")";
        }
    }
    line += ", after:" + ReadDrawLogPixels(ctx, g_drawLog.thread);
    Log(line);
}

inline void DrawQuadsTheUsualWay(PFN_DrawInstanced origFn, ID3D11DeviceContext* self, UINT vtx, UINT inst,
                                 UINT startVtx, UINT startInst, DrawNote& note) {
    DrawStats& stats = CurrentDrawStats();

    ID3D11BlendState* blend = nullptr;
    FLOAT factor[4] = {};
    UINT sampleMask = 0xffffffffu;
    self->OMGetBlendState(&blend, factor, &sampleMask);
    bool blended = false;
    UINT8 writeMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (blend) {
        D3D11_BLEND_DESC bd{};
        blend->GetDesc(&bd);
        blended = bd.RenderTarget[0].BlendEnable != FALSE;
        writeMask = bd.RenderTarget[0].RenderTargetWriteMask;
    }
    note.blended = blended;

    ID3D11ShaderResourceView* vsViews[8] = {};
    ID3D11ShaderResourceView* psViews[8] = {};
    self->VSGetShaderResources(0, 8, vsViews);
    self->PSGetShaderResources(0, 8, psViews);
    ID3D11Resource* res = nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC viewDesc{};
    UINT first = 0, viewNum = 0;
    bool viewOk = false;
    if (vsViews[1]) {
        vsViews[1]->GetResource(&res);
        vsViews[1]->GetDesc(&viewDesc);
        if (viewDesc.ViewDimension == D3D11_SRV_DIMENSION_BUFFER) {
            first = viewDesc.Buffer.FirstElement;
            viewNum = viewDesc.Buffer.NumElements;
            viewOk = true;
        } else if (viewDesc.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX) {
            first = viewDesc.BufferEx.FirstElement;
            viewNum = viewDesc.BufferEx.NumElements;
            viewOk = true;
        }
    }
    const BatchRead br = ReadBatchStart(self);
    const UINT batchStart = br.start;
    const bool batchKnown = br.known;
    const QuadModes* qm = res ? FindQuadModes(res) : nullptr;
    const size_t rangeStart = static_cast<size_t>(first) + batchStart;
    bool inRange = qm && viewOk && batchKnown && startInst == 0 && rangeStart + inst <= qm->mode.size() &&
                   qm->key.size() == qm->mode.size() && qm->opaque.size() == qm->mode.size() &&
                   static_cast<size_t>(batchStart) + inst <= viewNum;
    // this draw's own checks: fresh constants, the next quads in GPUI's order
    const bool inSequence = inRange && DrawInSequence(res, *qm, rangeStart, inst);
    const char* doubt = !inRange ? nullptr : !br.fresh ? "batch constants not written since the last draw"
                                         : !inSequence ? "not the quads that follow the last draw" : nullptr;
    if (doubt) inRange = false;
    note.batchKnown = batchKnown;
    note.rangeStart = rangeStart;
    note.qm = qm;
    note.inRange = inRange;
    MaybeStartDrawLog(self, qm);

    auto release = [&]() {
        for (auto* v : vsViews) {
            if (v) v->Release();
        }
        for (auto* v : psViews) {
            if (v) v->Release();
        }
        if (res) res->Release();
        if (blend) blend->Release();
    };

    const ULONGLONG now = GetTickCount64();
    if (!blended) {
        stats.unblended++;
        if (inRange) {
            UINT notOpaque = 0, firstNotOpaque = 0;
            for (UINT k = 0; k < inst; ++k) {
                if (!qm->opaque[rangeStart + k]) {
                    if (!notOpaque) firstNotOpaque = static_cast<UINT>(rangeStart + k);
                    ++notOpaque;
                }
            }
            if (notOpaque == 0) {
                InterlockedIncrement(&g_batchChecksOk);
                // the copies drawn first are not how a quad is drawn in the scene itself
                if (rangeStart + inst <= qm->live) {
                    for (UINT k = 0; k < inst; ++k) NoteUnblended(qm->key[rangeStart + k], now);
                }
            } else if (InterlockedIncrement(&g_batchChecksBad) <= kDiagBatchBadMax) {
                char what[220] = {};
                snprintf(what, sizeof(what),
                         "without blending but with %u quads Discord drew see-through (first #%u), so this draw teaches nothing",
                         notOpaque, firstNotOpaque);
                LogQuadDraw(what, inst, rangeStart, batchStart, batchKnown, startInst, vtx, qm, 0, 0);
            }
        } else if (doubt && InterlockedIncrement(&g_batchChecksBad) <= kDiagBatchBadMax) {
            LogQuadDraw((std::string("without blending, ") + doubt + ", so this draw teaches nothing").c_str(), inst,
                        rangeStart, batchStart, batchKnown, startInst, vtx, qm, 0, 0);
        }
        if (InterlockedCompareExchange(&g_diagPlainDraws, 0, 0) < kDiagDrawPlainMax &&
            DiagSlot(&g_diagPlainDraws, kDiagDrawPlainMax)) {
            LogQuadDraw("without blending", inst, rangeStart, batchStart, batchKnown, startInst, vtx, qm, 0, 0);
        }
        origFn(self, vtx, inst, startVtx, startInst);
        release();
        return;
    }
    stats.blended++;

    // Opaque quads made see-through that the usual repaints draw without
    // blending are drawn that way here too.
    static thread_local std::vector<uint8_t> forced;
    forced.assign(inst, 0);
    UINT nForced = 0;
    if (inRange) {
        for (UINT k = 0; k < inst; ++k) {
            if (qm->mode[rangeStart + k] != kQuadOverwrite) continue;
            if (g_unblendedSeen.count(qm->key[rangeStart + k]) != 0) {
                forced[k] = 1;
                ++nForced;
            }
        }
    }
    if (nForced == 0) {
        if (InterlockedCompareExchange(&g_diagPlainDraws, 0, 0) < kDiagDrawPlainMax &&
            DiagSlot(&g_diagPlainDraws, kDiagDrawPlainMax)) {
            LogQuadDraw(inRange ? "with blending, as drawn" : "with blending, quads not known", inst, rangeStart,
                        batchStart, batchKnown, startInst, vtx, qm, 0, 0);
        }
        origFn(self, vtx, inst, startVtx, startInst);
        release();
        return;
    }
    const bool trusted = g_quadVsSplitSafe.load() == 1 &&
                         InterlockedCompareExchange(&g_batchChecksOk, 0, 0) >= kBatchChecksNeeded;
    if (!trusted) {
        stats.left++;
        if (InterlockedCompareExchange(&g_loggedSplitUnsafe, 1, 0) == 0) {
            LogQuadDraw(g_quadVsSplitSafe.load() != 1 ? "with blending, left as drawn (the quad shader cannot draw parts)"
                                                      : "with blending, left as drawn (batches not checked yet)",
                        inst, rangeStart, batchStart, batchKnown, startInst, vtx, qm, 0, nForced);
        }
        origFn(self, vtx, inst, startVtx, startInst);
        release();
        return;
    }
    note.forced = &forced;

    struct Part {
        UINT start, len;
        bool overwrite;
    };
    static thread_local std::vector<Part> parts;
    parts.clear();
    UINT start = 0;
    for (UINT k = 1; k <= inst; ++k) {
        if (k == inst || forced[k] != forced[start]) {
            parts.push_back(Part{start, k - start, forced[start] != 0});
            start = k;
        }
    }

    ID3D11Device* dev = nullptr;
    self->GetDevice(&dev);
    ID3D11BlendState* unblended = dev ? GetUnblendedState(dev, writeMask) : nullptr;
    if (!dev || !unblended || parts.size() > kMaxDrawParts) {
        stats.left++;
        if (parts.size() > kMaxDrawParts && InterlockedCompareExchange(&g_loggedTooManyParts, 1, 0) == 0) {
            LogQuadDraw("with blending, left as drawn (too many parts)", inst, rangeStart, batchStart, batchKnown,
                        startInst, vtx, qm, static_cast<UINT>(parts.size()), nForced);
        }
        note.forced = nullptr;
        origFn(self, vtx, inst, startVtx, startInst);
        if (dev) dev->Release();
        release();
        return;
    }

    if (parts.size() == 1) {
        // all of it is drawn without blending
        self->OMSetBlendState(unblended, factor, sampleMask);
        origFn(self, vtx, inst, startVtx, startInst);
        self->OMSetBlendState(blend, factor, sampleMask);
    } else {
        // the slots that show this buffer to the vertex and pixel shaders
        bool vsSlot[8] = {}, psSlot[8] = {};
        for (UINT s = 0; s < 8; ++s) {
            ID3D11Resource* r = nullptr;
            if (vsViews[s]) {
                vsViews[s]->GetResource(&r);
                vsSlot[s] = r == res;
                if (r) r->Release();
            }
            r = nullptr;
            if (psViews[s]) {
                psViews[s]->GetResource(&r);
                psSlot[s] = r == res;
                if (r) r->Release();
            }
        }
        // Every view first, so a failure leaves the batch drawn as GPUI drew
        // it. A part's view starts that many quads later; the shader still adds
        // the batch start to each instance.
        static thread_local std::vector<ID3D11ShaderResourceView*> views;
        views.clear();
        bool ok = true;
        for (const Part& p : parts) {
            ID3D11ShaderResourceView* sub =
                p.start < viewNum ? GetSubrangeSrv(dev, res, viewDesc, first + p.start, viewNum - p.start) : nullptr;
            if (!sub) {
                ok = false;
                break;
            }
            sub->AddRef();  // the cache may let go of it while the later parts are made
            views.push_back(sub);
        }
        if (ok) {
            for (size_t k = 0; k < parts.size(); ++k) {
                ID3D11ShaderResourceView* sub = views[k];
                for (UINT s = 0; s < 8; ++s) {
                    if (vsSlot[s]) self->VSSetShaderResources(s, 1, &sub);
                    if (psSlot[s]) self->PSSetShaderResources(s, 1, &sub);
                }
                self->OMSetBlendState(parts[k].overwrite ? unblended : blend, factor, sampleMask);
                origFn(self, vtx, parts[k].len, startVtx, startInst);
            }
            for (UINT s = 0; s < 8; ++s) {
                if (vsSlot[s]) self->VSSetShaderResources(s, 1, &vsViews[s]);
                if (psSlot[s]) self->PSSetShaderResources(s, 1, &psViews[s]);
            }
            self->OMSetBlendState(blend, factor, sampleMask);
        } else {
            note.forced = nullptr;
            origFn(self, vtx, inst, startVtx, startInst);
        }
        for (auto* v : views) v->Release();
        views.clear();
        if (!ok) {
            stats.left++;
            dev->Release();
            release();
            return;
        }
    }
    stats.redrawn++;
    stats.parts += static_cast<UINT>(parts.size());
    note.parts = static_cast<UINT>(parts.size());
    if (InterlockedCompareExchange(&g_diagDraws, 0, 0) < kDiagDrawLogMax && DiagSlot(&g_diagDraws, kDiagDrawLogMax)) {
        LogQuadDraw("with blending, redrawn the usual way", inst, rangeStart, batchStart, batchKnown, startInst, vtx, qm,
                    static_cast<UINT>(parts.size()), nForced);
    }
    dev->Release();
    release();
}

inline void HandleDrawInstancedCommon(PFN_DrawInstanced origFn, ID3D11DeviceContext* self, UINT vtx, UINT inst,
                                      UINT startVtx, UINT startInst) {
    if (!origFn) return;
    if (g_hookDepth > 0) {
        origFn(self, vtx, inst, startVtx, startInst);
        return;
    }
    HookDepthGuard guard;
    FlushPendingPaints(self, nullptr);
    BufferKind bound = BufferKind::Unknown;
    AcquireSRWLockShared(&g_d3dLock);
    auto bit = g_boundVsKind.find(self);
    if (bit != g_boundVsKind.end()) bound = bit->second;
    ReleaseSRWLockShared(&g_d3dLock);
    DrawNote note{};
    note.kind = bound;
    note.inst = inst;
    if (bound != BufferKind::Quads || inst == 0 || !phoenix_wallpaper::HasLoadedWallpaper()) {
        origFn(self, vtx, inst, startVtx, startInst);
        if (g_drawLog.on && g_drawLog.serial == g_threadUpdateSerial) {
            ID3D11BlendState* b = nullptr;
            FLOAT f[4] = {};
            UINT mask = 0;
            self->OMGetBlendState(&b, f, &mask);
            if (b) {
                D3D11_BLEND_DESC bd{};
                b->GetDesc(&bd);
                note.blended = bd.RenderTarget[0].BlendEnable != FALSE;
                b->Release();
            }
            LogDrawStep(self, note);
        }
        return;
    }
    DrawQuadsTheUsualWay(origFn, self, vtx, inst, startVtx, startInst, note);
    if (g_drawLog.on && g_drawLog.serial == g_threadUpdateSerial) LogDrawStep(self, note);
}

// Records what GPUI writes into its constant buffers with UpdateSubresource.
inline void HandleUpdateSubresourceCommon(PFN_UpdateSubresource origFn, ID3D11DeviceContext* self, ID3D11Resource* res,
                                          UINT sub, const D3D11_BOX* box, const void* data, UINT rowPitch,
                                          UINT depthPitch) {
    if (!origFn) return;
    origFn(self, res, sub, box, data, rowPitch, depthPitch);
    if (g_hookDepth > 0 || !res || !data || box || sub != 0) return;
    HookDepthGuard guard;
    D3D11_RESOURCE_DIMENSION dim = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&dim);
    if (dim != D3D11_RESOURCE_DIMENSION_BUFFER) return;
    ID3D11Buffer* buf = nullptr;
    if (FAILED(res->QueryInterface(__uuidof(ID3D11Buffer), reinterpret_cast<void**>(&buf))) || !buf) return;
    D3D11_BUFFER_DESC d{};
    buf->GetDesc(&d);
    buf->Release();
    if ((d.BindFlags & D3D11_BIND_CONSTANT_BUFFER) && d.ByteWidth > 0 && d.ByteWidth <= kMaxCapturedConstants) {
        InterlockedIncrement(&g_cbUpdates);
        RememberConstants(res, data, d.ByteWidth);
    }
}

// Whether a cleared texture is a window's own surface. This Discord build draws
// into DirectComposition surfaces rather than a swap chain, so besides tracked
// back buffers this takes any texture GPUI renders to but never samples:
// render-target only (its offscreen layers are render target + shader
// resource, since they get sampled later), single-sample, 8-bit color, and at
// least 400x300. Fills `out` with the texture's description.
inline bool IsWindowTarget(ID3D11Resource* res, D3D11_TEXTURE2D_DESC& out) {
    out = D3D11_TEXTURE2D_DESC{};
    if (!res) return false;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) || !tex) {
        return false;
    }
    tex->GetDesc(&out);
    tex->Release();
    AcquireSRWLockShared(&g_d3dLock);
    const bool tracked = g_swapChainBackBuffers.count(res) != 0;
    ReleaseSRWLockShared(&g_d3dLock);
    if (tracked) return true;
    const bool colorFormat = out.Format == DXGI_FORMAT_B8G8R8A8_UNORM ||
                             out.Format == DXGI_FORMAT_R8G8B8A8_UNORM ||
                             out.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                             out.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                             out.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
                             out.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS;
    return (out.BindFlags & D3D11_BIND_RENDER_TARGET) != 0 &&
           (out.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0 &&
           out.SampleDesc.Count == 1 && out.ArraySize == 1 &&
           out.Width >= 400 && out.Height >= 300 && colorFormat;
}

// Discord's main window: its largest visible, unowned top-level window, looked
// up again every 2 s in case the window is recreated.
struct FindWindowCtx {
    DWORD pid = 0;
    HWND best = nullptr;
    LONGLONG bestArea = 0;
};

inline BOOL CALLBACK FindPrimaryWindowProc(HWND hwnd, LPARAM lp) {
    auto* c = reinterpret_cast<FindWindowCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != c->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return TRUE;
    const LONGLONG area = static_cast<LONGLONG>(rc.right - rc.left) * static_cast<LONGLONG>(rc.bottom - rc.top);
    if (area > c->bestArea) {
        c->bestArea = area;
        c->best = hwnd;
    }
    return TRUE;
}

inline std::atomic<HWND> g_primaryHwnd{nullptr};
inline std::atomic<ULONGLONG> g_primaryScannedAt{0};

// The main window's client size in physical pixels, or false when it isn't
// known (not found yet, or minimized).
inline bool PrimaryClientSize(UINT& w, UINT& h) {
    const ULONGLONG now = GetTickCount64();
    HWND hwnd = g_primaryHwnd.load(std::memory_order_acquire);
    if (!hwnd || !IsWindow(hwnd) || now - g_primaryScannedAt.load(std::memory_order_relaxed) > 2000) {
        FindWindowCtx c{};
        c.pid = GetCurrentProcessId();
        EnumWindows(FindPrimaryWindowProc, reinterpret_cast<LPARAM>(&c));
        hwnd = c.best;
        g_primaryHwnd.store(hwnd, std::memory_order_release);
        g_primaryScannedAt.store(now, std::memory_order_relaxed);
    }
    if (!hwnd) return false;
    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return false;
    w = static_cast<UINT>(rc.right - rc.left);
    h = static_cast<UINT>(rc.bottom - rc.top);
    return w >= 400 && h >= 300;
}

// The main window's own surface is its client size, rounded up by at most 64
// pixels per side (or up to 32 smaller, where a maximized custom-frame window
// reports a client area that spills past the monitor). Layers (lists, panels, pages) are drawn into shared atlas
// textures of other sizes and stacked on top by DirectComposition: painting a
// stretched wallpaper into them misaligns it, while leaving them alone lets
// their see-through parts show the one wallpaper on the window underneath.
inline bool IsRootSurface(const D3D11_TEXTURE2D_DESC& td, UINT clientW, UINT clientH) {
    return td.Width + 32 >= clientW && td.Width <= clientW + 64 &&
           td.Height + 32 >= clientH && td.Height <= clientH + 64;
}

inline void NoteViewport(UINT w, UINT h) {
    if (w < 600 || h < 400) return;
    AcquireSRWLockExclusive(&g_d3dLock);
    g_viewportW = w;
    g_viewportH = h;
    ReleaseSRWLockExclusive(&g_d3dLock);
}

// Decides whether a cleared target gets the wallpaper: a window surface that
// is the main window's own one (or any window surface while the main window
// is unknown). Notes the window size for panel roles when it does.
inline bool WallpaperTarget(ID3D11Resource* res, D3D11_TEXTURE2D_DESC& td, bool& isSurface,
                            UINT& clientW, UINT& clientH) {
    clientW = clientH = 0;
    isSurface = IsWindowTarget(res, td);
    if (!isSurface) return false;
    if (PrimaryClientSize(clientW, clientH)) {
        if (!IsRootSurface(td, clientW, clientH)) return false;
        NoteViewport(clientW, clientH);
        return true;
    }
    clientW = clientH = 0;
    NoteViewport(td.Width, td.Height);
    return true;
}

// Panel roles compare quads against the window size. Partial repaints only
// upload the quads they redraw, so guessing the size from them gave the same
// panel different roles, and different opacity, from one repaint to the next.
inline void NoteWindowSize(const D3D11_TEXTURE2D_DESC& td) {
    if (td.Width < 600 || td.Height < 400) return;
    AcquireSRWLockExclusive(&g_d3dLock);
    g_viewportW = td.Width;
    g_viewportH = td.Height;
    ReleaseSRWLockExclusive(&g_d3dLock);
}

// Logs the first kDiagClearLogMax distinct render targets that get cleared.
inline void DiagLogClearTarget(const char* how, ID3D11Resource* res, bool isWindow, UINT numRects,
                               bool isRoot = false, UINT clientW = 0, UINT clientH = 0,
                               const FLOAT* color = nullptr) {
    if (!res || InterlockedCompareExchange(&g_diagClearLogs, 0, 0) >= kDiagClearLogMax) return;
    bool fresh = false;
    size_t tracked = 0;
    AcquireSRWLockExclusive(&g_d3dLock);
    if (g_diagLoggedTargets.size() < static_cast<size_t>(kDiagClearLogMax)) {
        fresh = g_diagLoggedTargets.insert(res).second;
    }
    tracked = g_swapChainBackBuffers.size();
    ReleaseSRWLockExclusive(&g_d3dLock);
    if (!fresh) return;
    InterlockedIncrement(&g_diagClearLogs);
    D3D11_TEXTURE2D_DESC td{};
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
        tex->GetDesc(&td);
        tex->Release();
    }
    char buf[320] = {};
    snprintf(buf, sizeof(buf),
             "Diag: %s target %ux%u fmt=%u bind=0x%x misc=0x%x rects=%u surface=%s wallpaper-here=%s client=%ux%u clear=(%.2f,%.2f,%.2f,%.2f) backbuffers=%zu",
             how, td.Width, td.Height, static_cast<unsigned>(td.Format),
             td.BindFlags, td.MiscFlags, numRects, isWindow ? "yes" : "no", isRoot ? "yes" : "no",
             clientW, clientH,
             color ? color[0] : -1.0f, color ? color[1] : -1.0f, color ? color[2] : -1.0f, color ? color[3] : -1.0f,
             tracked);
    Log(buf);
}

// --- DirectComposition: where each repaint lies in the window -------------
// Discord's window is a DirectComposition virtual surface. Each repaint calls
// BeginDraw(updateRect), which hands back a texture (often an atlas shared by
// several updates) and where in it the update goes; GPUI draws there and then
// calls EndDraw. An update starts with undefined pixels, and GPUI clears only
// some updates (its background quads cover the rest, which was enough while
// they were opaque), so every update of the window gets the wallpaper at its
// real window position before GPUI draws there, and again over any clear.
using PFN_SurfaceBeginDraw = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, const RECT*, REFIID, void**, POINT*);
using PFN_SurfaceEndDraw = HRESULT(STDMETHODCALLTYPE*)(IUnknown*);
using PFN_SurfaceScroll = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, const RECT*, const RECT*, int, int);
inline std::atomic<PFN_SurfaceBeginDraw> g_beginDrawOrigs[kMaxDetourSlots] = {};
inline size_t g_beginDrawCount = 0;
inline std::unordered_set<void*> g_hookedBeginDrawFns;
inline std::atomic<PFN_SurfaceEndDraw> g_endDrawOrigs[kMaxDetourSlots] = {};
inline size_t g_endDrawCount = 0;
inline std::unordered_set<void*> g_hookedEndDrawFns;
inline std::atomic<PFN_SurfaceScroll> g_scrollOrigs[kMaxDetourSlots] = {};
inline size_t g_scrollCount = 0;
inline std::unordered_set<void*> g_hookedScrollFns;

struct SurfaceUpdate {
    IUnknown* surface = nullptr;     // identity only
    ID3D11Texture2D* tex = nullptr;  // a reference held while the update is open
    ID3D11Resource* res = nullptr;   // identity, as a view's GetResource reports it
    void* device = nullptr;          // identity only
    UINT texW = 0, texH = 0;
    LONG windowToTexX = 0;           // texture x = window x + windowToTexX
    LONG windowToTexY = 0;
    D3D11_RECT area{};               // the update, in texture pixels
    DWORD thread = 0;
    UINT serial = 0, surfaceId = 0;
    bool window = false;             // part of the main window, not a popup or other small surface
    bool pending = false;            // the wallpaper is still to be painted before GPUI draws
    bool prePainted = false;         // diag
    UINT clears = 0;                 // diag
};
constexpr size_t kMaxOpenUpdates = 16;
inline SurfaceUpdate g_openUpdates[kMaxOpenUpdates];
inline size_t g_openCount = 0;
inline SRWLOCK g_updateLock = SRWLOCK_INIT;
inline volatile LONG g_pendingPaints = 0;  // read without the lock by the hot hooks

struct SurfaceExtent {
    IUnknown* surface = nullptr;
    LONG right = 0, bottom = 0;
    UINT id = 0;
    ULONGLONG lastUse = 0;
};
constexpr size_t kMaxSurfaceExtents = 32;
inline SurfaceExtent g_surfaceExtents[kMaxSurfaceExtents];
inline UINT g_nextSurfaceId = 1;
inline ULONGLONG g_extentClock = 0;

constexpr LONG kDiagUpdateLogMax = 0;  // 40 for diagnostics
constexpr bool kDiagSummaries = false;  // update counts after 300 and 3000 updates
inline volatile LONG g_diagUpdateLogs = 0;
inline volatile LONG g_updateSerial = 0;
inline volatile LONG g_statEnded = 0;
inline volatile LONG g_statWindow = 0;
inline volatile LONG g_statPrePainted = 0;
inline volatile LONG g_statCleared = 0;
inline volatile LONG g_statEndedPending = 0;
inline volatile LONG g_statUnmappedClears = 0;
inline volatile LONG g_statScrolls = 0;
constexpr LONG kDiagUnmappedLogMax = 8;
inline volatile LONG g_diagUnmappedLogs = 0;
inline volatile LONG g_loggedMappedDraw = 0;
inline volatile LONG g_loggedDeviceMismatch = 0;

inline LONG MaxL(LONG a, LONG b) { return a > b ? a : b; }
inline LONG MinL(LONG a, LONG b) { return a < b ? a : b; }

inline bool RectsOverlap(const D3D11_RECT& a, const D3D11_RECT& b) {
    return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom;
}

// Caller holds g_updateLock.
inline void RecountPendingLocked() {
    LONG n = 0;
    for (size_t i = 0; i < g_openCount; ++i) n += g_openUpdates[i].pending ? 1 : 0;
    InterlockedExchange(&g_pendingPaints, n);
}

// Caller holds g_updateLock.
inline void RemoveUpdateLocked(size_t i) {
    if (i >= g_openCount) return;
    if (g_openUpdates[i].tex) g_openUpdates[i].tex->Release();
    for (size_t j = i + 1; j < g_openCount; ++j) g_openUpdates[j - 1] = g_openUpdates[j];
    --g_openCount;
    g_openUpdates[g_openCount] = SurfaceUpdate{};
}

// Whether `surface` belongs to the main window: its updates have reached
// across most of it. Popups, tooltips and other small surfaces keep their own
// colours. Caller holds g_updateLock.
inline bool NoteSurfaceExtentLocked(IUnknown* surface, LONG right, LONG bottom,
                                    bool clientKnown, UINT cw, UINT ch, UINT& idOut) {
    SurfaceExtent* e = nullptr;
    SurfaceExtent* victim = &g_surfaceExtents[0];
    for (auto& s : g_surfaceExtents) {
        if (s.surface == surface) {
            e = &s;
            break;
        }
        if (s.lastUse < victim->lastUse) victim = &s;
    }
    if (!e) {
        e = victim;
        *e = SurfaceExtent{};
        e->surface = surface;
        e->id = g_nextSurfaceId++;
    }
    e->lastUse = ++g_extentClock;
    if (right > e->right) e->right = right;
    if (bottom > e->bottom) e->bottom = bottom;
    idOut = e->id;
    if (clientKnown) {
        return e->right * 10 >= static_cast<LONG>(cw) * 6 && e->bottom * 10 >= static_cast<LONG>(ch) * 6;
    }
    return e->right >= 400 && e->bottom >= 300;
}

inline void NoteSurfaceUpdate(IUnknown* surface, HRESULT hr, const RECT* updateRect, void** updateObject, const POINT* offset) {
    if (FAILED(hr) || !updateObject || !*updateObject || !offset) return;
    ID3D11Texture2D* tex = nullptr;
    if (FAILED(reinterpret_cast<IUnknown*>(*updateObject)->QueryInterface(
            __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) || !tex) {
        return;
    }
    ID3D11Resource* res = nullptr;
    if (SUCCEEDED(tex->QueryInterface(__uuidof(ID3D11Resource), reinterpret_cast<void**>(&res))) && res) res->Release();
    ID3D11Device* dev = nullptr;
    tex->GetDevice(&dev);
    if (dev) dev->Release();
    D3D11_TEXTURE2D_DESC td{};
    tex->GetDesc(&td);
    const LONG ux = updateRect ? updateRect->left : 0;
    const LONG uy = updateRect ? updateRect->top : 0;
    const LONG uw = updateRect ? (updateRect->right - updateRect->left) : static_cast<LONG>(td.Width) - offset->x;
    const LONG uh = updateRect ? (updateRect->bottom - updateRect->top) : static_cast<LONG>(td.Height) - offset->y;
    UINT cw = 0, ch = 0;
    const bool clientKnown = PrimaryClientSize(cw, ch);
    const bool hasWallpaper = phoenix_wallpaper::HasLoadedWallpaper();

    SurfaceUpdate u{};
    u.surface = surface;
    u.tex = tex;  // keeps the reference QueryInterface gave
    u.res = res;
    u.device = dev;
    u.texW = td.Width;
    u.texH = td.Height;
    u.windowToTexX = offset->x - ux;
    u.windowToTexY = offset->y - uy;
    u.area = D3D11_RECT{offset->x, offset->y, offset->x + uw, offset->y + uh};
    u.thread = GetCurrentThreadId();
    u.serial = static_cast<UINT>(InterlockedIncrement(&g_updateSerial));
    g_threadUpdateSerial = u.serial;
    g_threadUpdateRect[0] = static_cast<float>(ux);
    g_threadUpdateRect[1] = static_cast<float>(uy);
    g_threadUpdateRect[2] = static_cast<float>(uw);
    g_threadUpdateRect[3] = static_cast<float>(uh);
    g_threadToTex[0] = u.windowToTexX;
    g_threadToTex[1] = u.windowToTexY;
    g_threadUpdateRes = res;

    AcquireSRWLockExclusive(&g_updateLock);
    u.window = NoteSurfaceExtentLocked(surface, ux + uw, uy + uh, clientKnown, cw, ch, u.surfaceId);
    u.pending = u.window && hasWallpaper;
    // A surface has one open update at a time, and DirectComposition never
    // hands out overlapping parts of a texture at once: older entries like
    // that missed their EndDraw.
    for (size_t i = g_openCount; i-- > 0;) {
        const SurfaceUpdate& e = g_openUpdates[i];
        if (e.surface == surface || (e.res == res && RectsOverlap(e.area, u.area))) RemoveUpdateLocked(i);
    }
    if (g_openCount == kMaxOpenUpdates) RemoveUpdateLocked(0);
    g_openUpdates[g_openCount++] = u;
    RecountPendingLocked();
    ReleaseSRWLockExclusive(&g_updateLock);
}

// Defined after PaintUpdateRects.
inline void FinishWindowUpdate(const SurfaceUpdate& u);

inline void CloseSurfaceUpdate(IUnknown* surface) {
    SurfaceUpdate done{};
    bool found = false;
    AcquireSRWLockExclusive(&g_updateLock);
    for (size_t i = 0; i < g_openCount; ++i) {
        if (g_openUpdates[i].surface == surface) {
            done = g_openUpdates[i];
            if (done.tex) done.tex->AddRef();
            RemoveUpdateLocked(i);
            found = true;
            break;
        }
    }
    RecountPendingLocked();
    ReleaseSRWLockExclusive(&g_updateLock);
    if (!found) return;
    if (done.window && done.tex && done.thread == GetCurrentThreadId() && phoenix_wallpaper::HasLoadedWallpaper()) {
        FinishWindowUpdate(done);
    }
    if (done.tex) {
        done.tex->Release();
        done.tex = nullptr;
    }
    const LONG ended = InterlockedIncrement(&g_statEnded);
    if (done.window) InterlockedIncrement(&g_statWindow);
    if (done.prePainted) InterlockedIncrement(&g_statPrePainted);
    if (done.clears) InterlockedIncrement(&g_statCleared);
    if (done.pending) InterlockedIncrement(&g_statEndedPending);
    if (InterlockedCompareExchange(&g_diagUpdateLogs, 0, 0) < kDiagUpdateLogMax &&
        InterlockedIncrement(&g_diagUpdateLogs) <= kDiagUpdateLogMax) {
        const char* what = done.prePainted ? "wallpaper painted before drawing"
                         : done.pending    ? "nothing drawn, wallpaper still pending"
                         : done.window     ? "wallpaper painted after a clear"
                                           : "left alone";
        char buf[256] = {};
        snprintf(buf, sizeof(buf), "Diag: update #%u surface %u (%s) at window (%ld,%ld) %ldx%ld, %ux%u texture at (%ld,%ld): %s, clears %u",
                 done.serial, done.surfaceId, done.window ? "window" : "other",
                 static_cast<long>(done.area.left - done.windowToTexX), static_cast<long>(done.area.top - done.windowToTexY),
                 static_cast<long>(done.area.right - done.area.left), static_cast<long>(done.area.bottom - done.area.top),
                 done.texW, done.texH, static_cast<long>(done.area.left), static_cast<long>(done.area.top), what, done.clears);
        Log(buf);
    }
    if (kDiagSummaries && (ended == 300 || ended == 3000)) {
        char buf[256] = {};
        snprintf(buf, sizeof(buf), "Diag: after %ld updates: %ld of the window (%ld painted before drawing, %ld cleared), %ld ended with nothing drawn, %ld clears outside any update, %ld scrolls",
                 static_cast<long>(ended), static_cast<long>(g_statWindow), static_cast<long>(g_statPrePainted),
                 static_cast<long>(g_statCleared), static_cast<long>(g_statEndedPending),
                 static_cast<long>(g_statUnmappedClears), static_cast<long>(g_statScrolls));
        Log(buf);
    }
}

template <size_t Slot>
HRESULT STDMETHODCALLTYPE BeginDrawDetour(IUnknown* self, const RECT* updateRect, REFIID iid, void** updateObject, POINT* updateOffset) {
    PFN_SurfaceBeginDraw orig = g_beginDrawOrigs[Slot].load(std::memory_order_acquire);
    if (!orig) return E_FAIL;
    HRESULT hr = orig(self, updateRect, iid, updateObject, updateOffset);
    NoteSurfaceUpdate(self, hr, updateRect, updateObject, updateOffset);
    return hr;
}

template <size_t Slot>
HRESULT STDMETHODCALLTYPE EndDrawDetour(IUnknown* self) {
    PFN_SurfaceEndDraw orig = g_endDrawOrigs[Slot].load(std::memory_order_acquire);
    if (!orig) return E_FAIL;
    CloseSurfaceUpdate(self);
    return orig(self);
}

// Diagnostic only: Scroll moves pixels already in the surface, wallpaper
// included, which would shift it against the window.
template <size_t Slot>
HRESULT STDMETHODCALLTYPE ScrollDetour(IUnknown* self, const RECT* scrollRect, const RECT* clipRect, int dx, int dy) {
    PFN_SurfaceScroll orig = g_scrollOrigs[Slot].load(std::memory_order_acquire);
    if (!orig) return E_FAIL;
    if (InterlockedIncrement(&g_statScrolls) <= 3) {
        char buf[128] = {};
        snprintf(buf, sizeof(buf), "Diag: DirectComposition Scroll by (%d,%d)%s", dx, dy, scrollRect ? "" : " (whole surface)");
        Log(buf);
    }
    return orig(self, scrollRect, clipRect, dx, dy);
}

inline PFN_SurfaceBeginDraw GetBeginDrawDetourFn(size_t i) {
    static constexpr PFN_SurfaceBeginDraw kTable[kMaxDetourSlots] = {
        &BeginDrawDetour<0>, &BeginDrawDetour<1>, &BeginDrawDetour<2>, &BeginDrawDetour<3>,
        &BeginDrawDetour<4>, &BeginDrawDetour<5>, &BeginDrawDetour<6>, &BeginDrawDetour<7>,
        &BeginDrawDetour<8>, &BeginDrawDetour<9>, &BeginDrawDetour<10>, &BeginDrawDetour<11>,
        &BeginDrawDetour<12>, &BeginDrawDetour<13>, &BeginDrawDetour<14>, &BeginDrawDetour<15>,
    };
    return i < kMaxDetourSlots ? kTable[i] : nullptr;
}

inline PFN_SurfaceEndDraw GetEndDrawDetourFn(size_t i) {
    static constexpr PFN_SurfaceEndDraw kTable[kMaxDetourSlots] = {
        &EndDrawDetour<0>, &EndDrawDetour<1>, &EndDrawDetour<2>, &EndDrawDetour<3>,
        &EndDrawDetour<4>, &EndDrawDetour<5>, &EndDrawDetour<6>, &EndDrawDetour<7>,
        &EndDrawDetour<8>, &EndDrawDetour<9>, &EndDrawDetour<10>, &EndDrawDetour<11>,
        &EndDrawDetour<12>, &EndDrawDetour<13>, &EndDrawDetour<14>, &EndDrawDetour<15>,
    };
    return i < kMaxDetourSlots ? kTable[i] : nullptr;
}

inline PFN_SurfaceScroll GetScrollDetourFn(size_t i) {
    static constexpr PFN_SurfaceScroll kTable[kMaxDetourSlots] = {
        &ScrollDetour<0>, &ScrollDetour<1>, &ScrollDetour<2>, &ScrollDetour<3>,
        &ScrollDetour<4>, &ScrollDetour<5>, &ScrollDetour<6>, &ScrollDetour<7>,
        &ScrollDetour<8>, &ScrollDetour<9>, &ScrollDetour<10>, &ScrollDetour<11>,
        &ScrollDetour<12>, &ScrollDetour<13>, &ScrollDetour<14>, &ScrollDetour<15>,
    };
    return i < kMaxDetourSlots ? kTable[i] : nullptr;
}

// Wallpaper opacity for the paint. The window's own background quads are fully
// see-through now (their tints stacked up, one per batch), so the paint
// carries the tint the first of them used to give.
inline float WallpaperPaintOpacity(const phoenix_theme::Theme& theme, float wpOpacity) {
    return phoenix_theme::Clamp01(wpOpacity * (1.0f - phoenix_theme::Clamp01(theme.panel_opacity * 0.38f)));
}

// Paints the wallpaper into `rects` (texture pixels) of one update, with the
// whole window placed where the update says it lies. `under` puts it beneath
// what the update already holds instead of over it.
inline void PaintUpdateRects(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv, const SurfaceUpdate& u,
                             const D3D11_RECT* rects, UINT numRects, bool under = false) {
    UINT cw = 0, ch = 0;
    if (PrimaryClientSize(cw, ch)) {
        NoteViewport(cw, ch);
    } else {
        AcquireSRWLockShared(&g_d3dLock);
        cw = g_viewportW;
        ch = g_viewportH;
        ReleaseSRWLockShared(&g_d3dLock);
        if (cw < 400 || ch < 300) return;
    }
    D3D11_VIEWPORT vp{};
    vp.TopLeftX = static_cast<float>(u.windowToTexX);
    vp.TopLeftY = static_cast<float>(u.windowToTexY);
    vp.Width = static_cast<float>(cw);
    vp.Height = static_cast<float>(ch);
    if (InterlockedCompareExchange(&g_loggedMappedDraw, 1, 0) == 0) {
        char buf[160] = {};
        snprintf(buf, sizeof(buf), "Wallpaper painted into DirectComposition updates (first: window placed at %ld,%ld in its texture, window %ux%u)",
                 static_cast<long>(u.windowToTexX), static_cast<long>(u.windowToTexY), cw, ch);
        Log(buf);
    }
    float wpOpacity = 0.35f;
    phoenix_theme::Theme theme = GetActiveThemeSnapshot(&wpOpacity);
    phoenix_wallpaper::RenderWallpaperToRtv(ctx, rtv, theme, WallpaperPaintOpacity(theme, wpOpacity), rects, numRects, &vp, under);
}

// The D3D10 multithread lock of a device (Enter/Leave are slots 3 and 4).
struct D3DDeviceLock {
    IUnknown* mt = nullptr;
    explicit D3DDeviceLock(IUnknown* obj) {
        static const GUID kIid = {0x9B7E4E00, 0x342C, 0x4106, {0xA1, 0x9F, 0x4F, 0x27, 0x04, 0xF6, 0x89, 0xF0}};
        if (obj && SUCCEEDED(obj->QueryInterface(kIid, reinterpret_cast<void**>(&mt))) && mt) {
            using PFN_Lock = void(STDMETHODCALLTYPE*)(IUnknown*);
            reinterpret_cast<PFN_Lock>((*reinterpret_cast<void***>(mt))[3])(mt);
        }
    }
    ~D3DDeviceLock() {
        if (!mt) return;
        using PFN_Lock = void(STDMETHODCALLTYPE*)(IUnknown*);
        reinterpret_cast<PFN_Lock>((*reinterpret_cast<void***>(mt))[4])(mt);
        mt->Release();
    }
    D3DDeviceLock(const D3DDeviceLock&) = delete;
    D3DDeviceLock& operator=(const D3DDeviceLock&) = delete;
};

constexpr LONG kDiagPixelLogMax = 0;  // 12 for diagnostics
inline volatile LONG g_diagPixelLogs = 0;

inline int CensusPointsIn(const SurfaceUpdate& u) {
    int n = 0;
    for (const CensusPoint& cp : g_censusPoints) {
        const LONG tx = static_cast<LONG>(cp.x) + u.windowToTexX;
        const LONG ty = static_cast<LONG>(cp.y) + u.windowToTexY;
        if (tx >= u.area.left && tx < u.area.right && ty >= u.area.top && ty < u.area.bottom) ++n;
    }
    return n;
}

// Diagnostics: what a big update holds at the census points, next to the
// wallpaper's own colour there.
inline void LogUpdatePixels(ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, const SurfaceUpdate& u, const char* when) {
    if (!ctx || !tex || CensusPointsIn(u) < 3) return;
    if (InterlockedCompareExchange(&g_diagPixelLogs, 0, 0) >= kDiagPixelLogMax ||
        InterlockedIncrement(&g_diagPixelLogs) > kDiagPixelLogMax) return;
    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (!dev) return;
    D3D11_TEXTURE2D_DESC sd{};
    tex->GetDesc(&sd);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = 1;
    td.Height = 1;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = sd.Format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    const HRESULT hr = dev->CreateTexture2D(&td, nullptr, &staging);
    UINT cw = 0, ch = 0;
    if (!PrimaryClientSize(cw, ch)) {
        AcquireSRWLockShared(&g_d3dLock);
        cw = g_viewportW;
        ch = g_viewportH;
        ReleaseSRWLockShared(&g_d3dLock);
    }
    std::string line = "Diag: pixels of update #" + std::to_string(u.serial) + " " + when + ":";
    if (FAILED(hr) || !staging) {
        line += " (no staging texture)";
    } else {
        const bool rgbaOrder = (sd.Format == DXGI_FORMAT_R8G8B8A8_UNORM || sd.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
        for (const CensusPoint& cp : g_censusPoints) {
            const LONG tx = static_cast<LONG>(cp.x) + u.windowToTexX;
            const LONG ty = static_cast<LONG>(cp.y) + u.windowToTexY;
            if (tx < u.area.left || tx >= u.area.right || ty < u.area.top || ty >= u.area.bottom) continue;
            D3D11_BOX box{static_cast<UINT>(tx), static_cast<UINT>(ty), 0, static_cast<UINT>(tx + 1), static_cast<UINT>(ty + 1), 1};
            ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, &box);
            D3D11_MAPPED_SUBRESOURCE m{};
            char buf[80] = {};
            if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m)) && m.pData) {
                const uint8_t* p = static_cast<const uint8_t*>(m.pData);
                const unsigned r = rgbaOrder ? p[0] : p[2];
                const unsigned g = p[1];
                const unsigned b = rgbaOrder ? p[2] : p[0];
                const unsigned a = p[3];
                ctx->Unmap(staging, 0);
                uint8_t wp[3] = {};
                const bool haveWp = phoenix_wallpaper::SampleWallpaperRgb(cp.x, cp.y, static_cast<float>(cw), static_cast<float>(ch), wp);
                snprintf(buf, sizeof(buf), " %s %02x%02x%02x/%02x (wallpaper %02x%02x%02x)", cp.name, r, g, b, a,
                         haveWp ? wp[0] : 0u, haveWp ? wp[1] : 0u, haveWp ? wp[2] : 0u);
            } else {
                snprintf(buf, sizeof(buf), " %s unreadable", cp.name);
            }
            line += buf;
        }
        staging->Release();
    }
    dev->Release();
    Log(line);
}

inline void LogPixelsForRtv(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv, const SurfaceUpdate& u, const char* when) {
    if (!rtv || CensusPointsIn(u) < 3 || InterlockedCompareExchange(&g_diagPixelLogs, 0, 0) >= kDiagPixelLogMax) return;
    ID3D11Resource* r = nullptr;
    rtv->GetResource(&r);
    if (!r) return;
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(r->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
        LogUpdatePixels(ctx, tex, u, when);
        tex->Release();
    }
    r->Release();
}

constexpr LONG kDiagDockProbeMax = 60;
constexpr LONG kDiagThreadProbeMax = 60;
inline volatile LONG g_diagDockProbes = 0;
inline volatile LONG g_diagThreadProbes = 0;
inline thread_local std::vector<uint64_t> g_probeSeen;  // pixel values already logged
struct ProbePoint {
    const char* name;
    LONG x, y;
};
inline const ProbePoint g_dockProbes[] = {{"voice", 251, 990},        {"voice-low", 100, 1010},
                                          {"row", 252, 1045},         {"dock-box", 150, 1000},
                                          {"dock-left", 55, 1010},    {"thread-top", 1700, 36},
                                          {"thread-band", 1700, 42},  {"thread-body", 1700, 60},
                                          {"thread-right", 1918, 60}, {"thread-left", 1441, 60}};

inline bool ProbeInUpdate(const ProbePoint& p, const SurfaceUpdate& u) {
    const LONG tx = p.x + u.windowToTexX;
    const LONG ty = p.y + u.windowToTexY;
    return tx >= u.area.left && tx < u.area.right && ty >= u.area.top && ty < u.area.bottom;
}

// Diagnostics: the docked panels' pixels in one update, as GPUI left them or
// with the wallpaper under them, with the update's rectangle in the window.
// Logged when they differ from every set logged before (`force` logs anyway,
// for the second look at an update). Returns whether it logged.
inline bool LogDockProbes(ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, const SurfaceUpdate& u, const char* when,
                          bool force) {
    if (!g_diagnostics || !ctx || !tex) return false;
    bool anyThread = false, anyDock = false;
    for (const ProbePoint& p : g_dockProbes) {
        if (!ProbeInUpdate(p, u)) continue;
        (strncmp(p.name, "thread", 6) == 0 ? anyThread : anyDock) = true;
    }
    if (!anyThread && !anyDock) return false;
    volatile LONG* counter = anyThread ? &g_diagThreadProbes : &g_diagDockProbes;
    const LONG max = anyThread ? kDiagThreadProbeMax : kDiagDockProbeMax;
    if (InterlockedCompareExchange(counter, 0, 0) >= max) return false;
    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (!dev) return false;
    D3D11_TEXTURE2D_DESC sd{};
    tex->GetDesc(&sd);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = 1;
    td.Height = 1;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = sd.Format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    std::string values;
    uint64_t sig = 1469598103934665603ULL;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &staging)) || !staging) {
        values = " (no staging texture)";
    } else {
        const bool rgbaOrder = (sd.Format == DXGI_FORMAT_R8G8B8A8_UNORM || sd.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);
        for (const ProbePoint& p : g_dockProbes) {
            if (!ProbeInUpdate(p, u)) continue;
            const LONG tx = p.x + u.windowToTexX;
            const LONG ty = p.y + u.windowToTexY;
            D3D11_BOX box{static_cast<UINT>(tx), static_cast<UINT>(ty), 0, static_cast<UINT>(tx + 1), static_cast<UINT>(ty + 1), 1};
            ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, &box);
            D3D11_MAPPED_SUBRESOURCE m{};
            char buf[64] = {};
            if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m)) && m.pData) {
                const uint8_t* px = static_cast<const uint8_t*>(m.pData);
                const uint32_t v = (static_cast<uint32_t>(rgbaOrder ? px[0] : px[2]) << 24) |
                                   (static_cast<uint32_t>(px[1]) << 16) |
                                   (static_cast<uint32_t>(rgbaOrder ? px[2] : px[0]) << 8) | px[3];
                sig = (sig ^ v) * 1099511628211ULL;
                sig = (sig ^ reinterpret_cast<uintptr_t>(p.name)) * 1099511628211ULL;
                snprintf(buf, sizeof(buf), " %s %02x%02x%02x/%02x", p.name, rgbaOrder ? px[0] : px[2], px[1],
                         rgbaOrder ? px[2] : px[0], px[3]);
                ctx->Unmap(staging, 0);
            } else {
                snprintf(buf, sizeof(buf), " %s unreadable", p.name);
            }
            values += buf;
        }
        staging->Release();
    }
    dev->Release();
    if (!force) {
        if (std::find(g_probeSeen.begin(), g_probeSeen.end(), sig) != g_probeSeen.end()) return false;
        if (g_probeSeen.size() >= 256) g_probeSeen.erase(g_probeSeen.begin());
        g_probeSeen.push_back(sig);
    }
    if (!DiagSlot(counter, max)) return false;
    char head[320] = {};
    const bool statsHere = g_drawStats.serial == u.serial;
    snprintf(head, sizeof(head),
             "Diag: probe pixels of update #%u (surface %u%s, %s, %u clears; quad draws %u unblended, %u blended, %u redrawn in %u parts, %u left) at %ld,%ld %ldx%ld %s:",
             u.serial, u.surfaceId, u.window ? "" : ", not the window", u.prePainted ? "painted first" : "not painted first",
             u.clears, statsHere ? g_drawStats.unblended : 0u, statsHere ? g_drawStats.blended : 0u,
             statsHere ? g_drawStats.redrawn : 0u, statsHere ? g_drawStats.parts : 0u, statsHere ? g_drawStats.left : 0u,
             static_cast<long>(u.area.left - u.windowToTexX), static_cast<long>(u.area.top - u.windowToTexY),
             static_cast<long>(u.area.right - u.area.left), static_cast<long>(u.area.bottom - u.area.top), when);
    Log(std::string(head) + values);
    return true;
}

// At EndDraw: the wallpaper goes under whatever GPUI left see-through in the
// update, or into all of it when GPUI drew nothing there.
inline void FinishWindowUpdate(const SurfaceUpdate& u) {
    if (!u.tex) return;
    HookDepthGuard guard;
    ID3D11Device* dev = nullptr;
    u.tex->GetDevice(&dev);
    if (!dev) return;
    ID3D11DeviceContext* ctx = nullptr;
    dev->GetImmediateContext(&ctx);
    if (ctx) {
        D3DDeviceLock lock(dev);
        ID3D11RenderTargetView* rtv = nullptr;
        if (SUCCEEDED(dev->CreateRenderTargetView(u.tex, nullptr, &rtv)) && rtv) {
            LogUpdatePixels(ctx, u.tex, u, "as GPUI left it");
            const bool probed =
                LogDockProbes(ctx, u.tex, u, u.pending ? "before the wallpaper (GPUI drew nothing)" : "as GPUI left it", false);
            PaintUpdateRects(ctx, rtv, u, &u.area, 1, !u.pending);
            LogUpdatePixels(ctx, u.tex, u, "with the wallpaper under it");
            if (probed) LogDockProbes(ctx, u.tex, u, "with the wallpaper under it", true);
            rtv->Release();
        }
        ctx->Release();
    }
    dev->Release();
}

// Paints the wallpaper into this thread's open window updates that GPUI has
// not drawn into yet. Runs from the hooks GPUI calls before it draws (Map,
// VSSetShader, VSSetShaderResources, the clears), on its own thread and
// context. Updates in `skipRes` are left to the clear about to happen there.
inline void FlushPendingPaints(ID3D11DeviceContext* ctx, ID3D11Resource* skipRes) {
    if (!ctx || InterlockedCompareExchange(&g_pendingPaints, 0, 0) == 0) return;
    ID3D11Device* dev = nullptr;
    ctx->GetDevice(&dev);
    if (!dev) return;
    const DWORD me = GetCurrentThreadId();
    SurfaceUpdate todo[kMaxOpenUpdates];
    size_t n = 0;
    bool mismatch = false;
    AcquireSRWLockExclusive(&g_updateLock);
    for (size_t i = 0; i < g_openCount; ++i) {
        SurfaceUpdate& e = g_openUpdates[i];
        if (!e.pending || e.thread != me || (skipRes && e.res == skipRes)) continue;
        if (e.device != static_cast<void*>(dev)) {
            mismatch = true;
            continue;
        }
        e.pending = false;
        e.prePainted = true;
        e.tex->AddRef();
        todo[n++] = e;
    }
    RecountPendingLocked();
    ReleaseSRWLockExclusive(&g_updateLock);
    if (mismatch && InterlockedCompareExchange(&g_loggedDeviceMismatch, 1, 0) == 0) {
        Log("Diag: a window update is waiting for its own device's context");
    }
    for (size_t i = 0; i < n; ++i) {
        ID3D11RenderTargetView* rtv = nullptr;
        if (SUCCEEDED(dev->CreateRenderTargetView(todo[i].tex, nullptr, &rtv)) && rtv) {
            PaintUpdateRects(ctx, rtv, todo[i], &todo[i].area, 1);
            rtv->Release();
        }
        todo[i].tex->Release();
    }
    dev->Release();
}

struct UpdateHit {
    SurfaceUpdate u;   // holds no reference
    bool wasPending;   // the wallpaper was not in it yet
};

// Open updates in `res` that a clear of `rects` touches (all of them for a
// whole-view clear). Their pending paint is taken over by the clear.
inline size_t TakeUpdatesFor(ID3D11Resource* res, const D3D11_RECT* rects, UINT numRects, UpdateHit* out, size_t max) {
    if (!res) return 0;
    size_t n = 0;
    AcquireSRWLockExclusive(&g_updateLock);
    for (size_t i = 0; i < g_openCount && n < max; ++i) {
        SurfaceUpdate& e = g_openUpdates[i];
        if (e.res != res) continue;
        bool touched = !rects || numRects == 0;
        for (UINT r = 0; !touched && r < numRects; ++r) touched = RectsOverlap(rects[r], e.area);
        if (!touched) continue;
        out[n].u = e;
        out[n].u.tex = nullptr;
        out[n].wasPending = e.pending;
        e.pending = false;
        e.clears++;
        ++n;
    }
    RecountPendingLocked();
    ReleaseSRWLockExclusive(&g_updateLock);
    return n;
}

// After GPUI cleared inside open updates: the wallpaper goes back over what
// the clear covered (all of an update that had none yet).
inline void PaintAfterClear(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* rtv, const UpdateHit* hits, size_t nHits,
                            const D3D11_RECT* rects, UINT numRects) {
    for (size_t i = 0; i < nHits; ++i) {
        const SurfaceUpdate& u = hits[i].u;
        if (!u.window) continue;
        if (hits[i].wasPending || !rects || numRects == 0 || numRects > 8) {
            PaintUpdateRects(ctx, rtv, u, &u.area, 1);
            LogPixelsForRtv(ctx, rtv, u, "right after the wallpaper paint");
            continue;
        }
        D3D11_RECT clipped[8];
        UINT m = 0;
        for (UINT r = 0; r < numRects; ++r) {
            D3D11_RECT c{MaxL(rects[r].left, u.area.left), MaxL(rects[r].top, u.area.top),
                         MinL(rects[r].right, u.area.right), MinL(rects[r].bottom, u.area.bottom)};
            if (c.left < c.right && c.top < c.bottom) clipped[m++] = c;
        }
        if (m) {
            PaintUpdateRects(ctx, rtv, u, clipped, m);
            LogPixelsForRtv(ctx, rtv, u, "right after the wallpaper paint");
        }
    }
}

inline void NoteUnmappedClear(const char* how, ID3D11Resource* res, bool isRoot) {
    InterlockedIncrement(&g_statUnmappedClears);
    if (!res || InterlockedIncrement(&g_diagUnmappedLogs) > kDiagUnmappedLogMax) return;
    D3D11_TEXTURE2D_DESC td{};
    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex) {
        tex->GetDesc(&td);
        tex->Release();
    }
    char buf[200] = {};
    snprintf(buf, sizeof(buf), "Diag: %s on a %ux%u window texture outside any open update (%s)", how, td.Width, td.Height,
             isRoot ? "wallpaper drawn at its corner" : "cleared transparent");
    Log(buf);
}

inline void HandleClearRtvCommon(
    PFN_ClearRenderTargetView origFn,
    ID3D11DeviceContext* self,
    ID3D11RenderTargetView* pRtv,
    const FLOAT colorRGBA[4]) {
    if (!origFn) return;
    if (g_hookDepth > 0) {
        origFn(self, pRtv, colorRGBA);
        return;
    }
    HookDepthGuard guard;
    const bool hasWallpaper = phoenix_wallpaper::HasLoadedWallpaper();
    const bool wantDiag = InterlockedCompareExchange(&g_diagClearLogs, 0, 0) < kDiagClearLogMax;
    bool isRoot = false;
    bool isSurface = false;
    ID3D11Resource* target = nullptr;
    if (pRtv) pRtv->GetResource(&target);
    if (target && (hasWallpaper || wantDiag)) {
        D3D11_TEXTURE2D_DESC td{};
        UINT cw = 0, ch = 0;
        isRoot = WallpaperTarget(target, td, isSurface, cw, ch);
        if (wantDiag) DiagLogClearTarget("ClearRenderTargetView", target, isSurface, 0, isRoot, cw, ch, colorRGBA);
        g_lastClearKind = isRoot ? 3 : (isSurface ? 2 : 1);
    }
    FlushPendingPaints(self, target);
    UpdateHit hits[kMaxOpenUpdates];
    const size_t nHits = hasWallpaper ? TakeUpdatesFor(target, nullptr, 0, hits, kMaxOpenUpdates) : 0;
    const bool mapped = nHits > 0;
    if (hasWallpaper && !mapped && isSurface) NoteUnmappedClear("ClearRenderTargetView", target, isRoot);
    // Outside any known update (a surface whose BeginDraw is not hooked), fall
    // back to painting a window-sized surface and clearing others transparent.
    const bool clearLayer = hasWallpaper && !mapped && isSurface && !isRoot;
    origFn(self, pRtv, clearLayer ? g_transparentClear : colorRGBA);
    if (clearLayer && InterlockedCompareExchange(&g_loggedLayerClear, 1, 0) == 0) {
        Log("Layer surfaces now cleared transparent under the wallpaper");
    }
    if (mapped) {
        PaintAfterClear(self, pRtv, hits, nHits, nullptr, 0);
    } else if (isRoot && hasWallpaper) {
        float wpOpacity = 0.35f;
        phoenix_theme::Theme theme = GetActiveThemeSnapshot(&wpOpacity);
        phoenix_wallpaper::RenderWallpaperToRtv(self, pRtv, theme, WallpaperPaintOpacity(theme, wpOpacity));
    }
    if (target) target->Release();
}

inline void HandleClearViewCommon(
    PFN_ClearView origFn,
    ID3D11DeviceContext1* self,
    ID3D11View* pView,
    const FLOAT colorRGBA[4],
    const D3D11_RECT* pRects,
    UINT numRects) {
    if (!origFn) return;
    if (g_hookDepth > 0) {
        origFn(self, pView, colorRGBA, pRects, numRects);
        return;
    }
    HookDepthGuard guard;
    const bool hasWallpaper = phoenix_wallpaper::HasLoadedWallpaper();
    const bool wantDiag = InterlockedCompareExchange(&g_diagClearLogs, 0, 0) < kDiagClearLogMax;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Resource* target = nullptr;
    if (pView && SUCCEEDED(pView->QueryInterface(__uuidof(ID3D11RenderTargetView), reinterpret_cast<void**>(&rtv))) && rtv) {
        rtv->GetResource(&target);
    }
    bool isRoot = false;
    bool isSurface = false;
    if (target && (hasWallpaper || wantDiag)) {
        D3D11_TEXTURE2D_DESC td{};
        UINT cw = 0, ch = 0;
        isRoot = WallpaperTarget(target, td, isSurface, cw, ch);
        if (wantDiag) DiagLogClearTarget("ClearView", target, isSurface, numRects, isRoot, cw, ch, colorRGBA);
        g_lastClearKind = isRoot ? 3 : (isSurface ? 2 : 1);
    }
    FlushPendingPaints(self, target);
    UpdateHit hits[kMaxOpenUpdates];
    const size_t nHits = hasWallpaper ? TakeUpdatesFor(target, pRects, numRects, hits, kMaxOpenUpdates) : 0;
    const bool mapped = nHits > 0;
    if (hasWallpaper && !mapped && isSurface) NoteUnmappedClear("ClearView", target, isRoot);
    // See HandleClearRtvCommon.
    const bool clearLayer = hasWallpaper && !mapped && isSurface && !isRoot;
    origFn(self, pView, clearLayer ? g_transparentClear : colorRGBA, pRects, numRects);
    if (clearLayer && InterlockedCompareExchange(&g_loggedLayerClear, 1, 0) == 0) {
        Log("Layer surfaces now cleared transparent under the wallpaper");
    }
    if (rtv) {
        if (mapped) {
            PaintAfterClear(self, rtv, hits, nHits, pRects, numRects);
        } else if (isRoot && hasWallpaper) {
            if (InterlockedCompareExchange(&g_loggedClearView, 1, 0) == 0) {
                Log("ClearView dirty-rect wallpaper redraw active on the main window surface (numRects=" + std::to_string(numRects) + ")");
            }
            float wpOpacity = 0.35f;
            phoenix_theme::Theme theme = GetActiveThemeSnapshot(&wpOpacity);
            phoenix_wallpaper::RenderWallpaperToRtv(self, rtv, theme, WallpaperPaintOpacity(theme, wpOpacity), pRects, numRects);
        }
    }
    if (target) target->Release();
    if (rtv) rtv->Release();
}

template <size_t Slot>
HRESULT STDMETHODCALLTYPE MapDetour(
    ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub, D3D11_MAP mt, UINT flags, D3D11_MAPPED_SUBRESOURCE* mapped) {
    return HandleMapCommon(g_mapOrigs[Slot].load(std::memory_order_acquire), self, res, sub, mt, flags, mapped);
}
template <size_t Slot>
void STDMETHODCALLTYPE UnmapDetour(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub) {
    HandleUnmapCommon(g_unmapOrigs[Slot].load(std::memory_order_acquire), self, res, sub);
}
template <size_t Slot>
void STDMETHODCALLTYPE DrawInstancedDetour(ID3D11DeviceContext* self, UINT vtx, UINT inst, UINT startVtx, UINT startInst) {
    HandleDrawInstancedCommon(g_drawInstOrigs[Slot].load(std::memory_order_acquire), self, vtx, inst, startVtx, startInst);
}
template <size_t Slot>
void STDMETHODCALLTYPE UpdateSubDetour(ID3D11DeviceContext* self, ID3D11Resource* res, UINT sub, const D3D11_BOX* box,
                                       const void* data, UINT rowPitch, UINT depthPitch) {
    HandleUpdateSubresourceCommon(g_updateSubOrigs[Slot].load(std::memory_order_acquire), self, res, sub, box, data,
                                  rowPitch, depthPitch);
}
template <size_t Slot>
void STDMETHODCALLTYPE VsDetour(
    ID3D11DeviceContext* self, ID3D11VertexShader* vs, ID3D11ClassInstance* const* ci, UINT nci) {
    HandleVSSetShaderCommon(g_vsOrigs[Slot].load(std::memory_order_acquire), self, vs, ci, nci);
}
template <size_t Slot>
void STDMETHODCALLTYPE SrvDetour(
    ID3D11DeviceContext* self, UINT startSlot, UINT numViews, ID3D11ShaderResourceView* const* srvs) {
    HandleVSSetSRVsCommon(g_srvOrigs[Slot].load(std::memory_order_acquire), self, startSlot, numViews, srvs);
}
template <size_t Slot>
void STDMETHODCALLTYPE ClearRtvDetour(
    ID3D11DeviceContext* self, ID3D11RenderTargetView* rtv, const FLOAT colorRGBA[4]) {
    HandleClearRtvCommon(g_clearOrigs[Slot].load(std::memory_order_acquire), self, rtv, colorRGBA);
}
template <size_t Slot>
void STDMETHODCALLTYPE ClearViewDetour(
    ID3D11DeviceContext1* self, ID3D11View* view, const FLOAT colorRGBA[4], const D3D11_RECT* rects, UINT numRects) {
    HandleClearViewCommon(g_clearViewOrigs[Slot].load(std::memory_order_acquire), self, view, colorRGBA, rects, numRects);
}

inline PFN_Map GetMapDetourFn(size_t i) {
    static constexpr PFN_Map kTable[kMaxDetourSlots] = {
        &MapDetour<0>, &MapDetour<1>, &MapDetour<2>, &MapDetour<3>,
        &MapDetour<4>, &MapDetour<5>, &MapDetour<6>, &MapDetour<7>,
        &MapDetour<8>, &MapDetour<9>, &MapDetour<10>, &MapDetour<11>,
        &MapDetour<12>, &MapDetour<13>, &MapDetour<14>, &MapDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}
inline PFN_Unmap GetUnmapDetourFn(size_t i) {
    static constexpr PFN_Unmap kTable[kMaxDetourSlots] = {
        &UnmapDetour<0>, &UnmapDetour<1>, &UnmapDetour<2>, &UnmapDetour<3>,
        &UnmapDetour<4>, &UnmapDetour<5>, &UnmapDetour<6>, &UnmapDetour<7>,
        &UnmapDetour<8>, &UnmapDetour<9>, &UnmapDetour<10>, &UnmapDetour<11>,
        &UnmapDetour<12>, &UnmapDetour<13>, &UnmapDetour<14>, &UnmapDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}
inline PFN_VSSetShader GetVsDetourFn(size_t i) {
    static constexpr PFN_VSSetShader kTable[kMaxDetourSlots] = {
        &VsDetour<0>, &VsDetour<1>, &VsDetour<2>, &VsDetour<3>,
        &VsDetour<4>, &VsDetour<5>, &VsDetour<6>, &VsDetour<7>,
        &VsDetour<8>, &VsDetour<9>, &VsDetour<10>, &VsDetour<11>,
        &VsDetour<12>, &VsDetour<13>, &VsDetour<14>, &VsDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}
inline PFN_VSSetShaderResources GetSrvDetourFn(size_t i) {
    static constexpr PFN_VSSetShaderResources kTable[kMaxDetourSlots] = {
        &SrvDetour<0>, &SrvDetour<1>, &SrvDetour<2>, &SrvDetour<3>,
        &SrvDetour<4>, &SrvDetour<5>, &SrvDetour<6>, &SrvDetour<7>,
        &SrvDetour<8>, &SrvDetour<9>, &SrvDetour<10>, &SrvDetour<11>,
        &SrvDetour<12>, &SrvDetour<13>, &SrvDetour<14>, &SrvDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}
inline PFN_ClearRenderTargetView GetClearDetourFn(size_t i) {
    static constexpr PFN_ClearRenderTargetView kTable[kMaxDetourSlots] = {
        &ClearRtvDetour<0>, &ClearRtvDetour<1>, &ClearRtvDetour<2>, &ClearRtvDetour<3>,
        &ClearRtvDetour<4>, &ClearRtvDetour<5>, &ClearRtvDetour<6>, &ClearRtvDetour<7>,
        &ClearRtvDetour<8>, &ClearRtvDetour<9>, &ClearRtvDetour<10>, &ClearRtvDetour<11>,
        &ClearRtvDetour<12>, &ClearRtvDetour<13>, &ClearRtvDetour<14>, &ClearRtvDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}
inline PFN_DrawInstanced GetDrawInstancedDetourFn(size_t i) {
    static constexpr PFN_DrawInstanced kTable[kMaxDetourSlots] = {
        &DrawInstancedDetour<0>, &DrawInstancedDetour<1>, &DrawInstancedDetour<2>, &DrawInstancedDetour<3>,
        &DrawInstancedDetour<4>, &DrawInstancedDetour<5>, &DrawInstancedDetour<6>, &DrawInstancedDetour<7>,
        &DrawInstancedDetour<8>, &DrawInstancedDetour<9>, &DrawInstancedDetour<10>, &DrawInstancedDetour<11>,
        &DrawInstancedDetour<12>, &DrawInstancedDetour<13>, &DrawInstancedDetour<14>, &DrawInstancedDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}
inline PFN_UpdateSubresource GetUpdateSubDetourFn(size_t i) {
    static constexpr PFN_UpdateSubresource kTable[kMaxDetourSlots] = {
        &UpdateSubDetour<0>, &UpdateSubDetour<1>, &UpdateSubDetour<2>, &UpdateSubDetour<3>,
        &UpdateSubDetour<4>, &UpdateSubDetour<5>, &UpdateSubDetour<6>, &UpdateSubDetour<7>,
        &UpdateSubDetour<8>, &UpdateSubDetour<9>, &UpdateSubDetour<10>, &UpdateSubDetour<11>,
        &UpdateSubDetour<12>, &UpdateSubDetour<13>, &UpdateSubDetour<14>, &UpdateSubDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}
inline PFN_ClearView GetClearViewDetourFn(size_t i) {
    static constexpr PFN_ClearView kTable[kMaxDetourSlots] = {
        &ClearViewDetour<0>, &ClearViewDetour<1>, &ClearViewDetour<2>, &ClearViewDetour<3>,
        &ClearViewDetour<4>, &ClearViewDetour<5>, &ClearViewDetour<6>, &ClearViewDetour<7>,
        &ClearViewDetour<8>, &ClearViewDetour<9>, &ClearViewDetour<10>, &ClearViewDetour<11>,
        &ClearViewDetour<12>, &ClearViewDetour<13>, &ClearViewDetour<14>, &ClearViewDetour<15>,
    };
    return (i < kMaxDetourSlots) ? kTable[i] : nullptr;
}

template <typename FnType>
inline bool InstallDetourSlotLocked(
    void* targetFn,
    std::unordered_set<void*>& hookedSet,
    std::atomic<FnType>* origSlots,
    size_t& count,
    FnType (*getDetour)(size_t),
    const char* logPrefix = nullptr) {
    if (!targetFn || hookedSet.count(targetFn) || g_failedHookFns.count(targetFn) || count >= kMaxDetourSlots) {
        return false;
    }
    size_t slot = count;
    void* orig = nullptr;
    MH_STATUS created = MH_CreateHook(targetFn, reinterpret_cast<void*>(getDetour(slot)), &orig);
    if (created != MH_OK) {
        g_failedHookFns.insert(targetFn);
        if (logPrefix) {
            char buf[128] = {};
            snprintf(buf, sizeof(buf), "%s FAILED to create (MinHook status %d) @ %p", logPrefix, static_cast<int>(created), targetFn);
            Log(buf);
        }
        return false;
    }
    // Publish trampoline pointer with release semantics BEFORE enabling hook so no thread can see nullptr!
    origSlots[slot].store(reinterpret_cast<FnType>(orig), std::memory_order_release);
    MH_STATUS enabled = MH_EnableHook(targetFn);
    if (enabled != MH_OK) {
        MH_RemoveHook(targetFn);
        origSlots[slot].store(nullptr, std::memory_order_release);
        g_failedHookFns.insert(targetFn);
        if (logPrefix) {
            char buf[128] = {};
            snprintf(buf, sizeof(buf), "%s FAILED to enable (MinHook status %d) @ %p", logPrefix, static_cast<int>(enabled), targetFn);
            Log(buf);
        }
        return false;
    }
    count++;
    hookedSet.insert(targetFn);
    if (logPrefix) {
        char buf[96] = {};
        snprintf(buf, sizeof(buf), "%s #%zu @ %p", logPrefix, count, targetFn);
        Log(buf);
    }
    return true;
}

inline bool PatchSlot(void** vtable, size_t idx, void* hookFn, void*& prevOut) {
    prevOut = vtable[idx];
    if (prevOut == hookFn) return true;
    DWORD oldProt = 0;
    if (!VirtualProtect(&vtable[idx], sizeof(void*), PAGE_READWRITE, &oldProt)) {
        return false;
    }
    vtable[idx] = hookFn;
    DWORD tmp = 0;
    VirtualProtect(&vtable[idx], sizeof(void*), oldProt, &tmp);
    return true;
}

inline void HookContextMethods(ID3D11DeviceContext* ctx) {
    if (!ctx) return;
    void** vtbl = *reinterpret_cast<void***>(ctx);
    void* fnMap = vtbl[kIdxCtxMap];
    void* fnUnmap = vtbl[kIdxCtxUnmap];
    void* fnVs = vtbl[kIdxCtxVSSetShader];
    void* fnSrv = vtbl[kIdxCtxVSSetShaderResources];
    void* fnClear = vtbl[kIdxCtxClearRenderTargetView];
    void* fnDrawInst = vtbl[kIdxCtxDrawInstanced];
    void* fnUpdateSub = vtbl[kIdxCtxUpdateSubresource];
    void* fnClearView = nullptr;
    ID3D11DeviceContext1* ctx1 = nullptr;
    if (SUCCEEDED(ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&ctx1))) && ctx1) {
        void** vtbl1 = *reinterpret_cast<void***>(ctx1);
        fnClearView = vtbl1[kIdxCtx1ClearView];
        ctx1->Release();
    }

    auto isDone = [](void* fn, const std::unordered_set<void*>& set) {
        return !fn || set.count(fn) != 0 || g_failedHookFns.count(fn) != 0;
    };

    AcquireSRWLockShared(&g_d3dLock);
    bool allHandled = isDone(fnMap, g_hookedMapFns) &&
                      isDone(fnUnmap, g_hookedUnmapFns) &&
                      isDone(fnVs, g_hookedVsFns) &&
                      isDone(fnSrv, g_hookedSrvFns) &&
                      isDone(fnClear, g_hookedClearFns) &&
                      isDone(fnDrawInst, g_hookedDrawInstFns) &&
                      isDone(fnUpdateSub, g_hookedUpdateSubFns) &&
                      isDone(fnClearView, g_hookedClearViewFns);
    ReleaseSRWLockShared(&g_d3dLock);
    if (allHandled) return;

    AcquireSRWLockExclusive(&g_d3dLock);
    EnsureMinHookLocked();
    if (g_mhInitialized) {
        InstallDetourSlotLocked(fnMap, g_hookedMapFns, g_mapOrigs, g_mapCount, &GetMapDetourFn, "MinHook detoured d3d11 Map");
        InstallDetourSlotLocked(fnUnmap, g_hookedUnmapFns, g_unmapOrigs, g_unmapCount, &GetUnmapDetourFn, "MinHook detoured d3d11 Unmap");
        InstallDetourSlotLocked(fnVs, g_hookedVsFns, g_vsOrigs, g_vsCount, &GetVsDetourFn, "MinHook detoured d3d11 VSSetShader");
        InstallDetourSlotLocked(fnSrv, g_hookedSrvFns, g_srvOrigs, g_srvCount, &GetSrvDetourFn, "MinHook detoured d3d11 VSSetShaderResources");
        InstallDetourSlotLocked(fnClear, g_hookedClearFns, g_clearOrigs, g_clearCount, &GetClearDetourFn, "MinHook detoured d3d11 ClearRenderTargetView");
        InstallDetourSlotLocked(fnClearView, g_hookedClearViewFns, g_clearViewOrigs, g_clearViewCount, &GetClearViewDetourFn, "MinHook detoured d3d11.1 ClearView");
        InstallDetourSlotLocked(fnDrawInst, g_hookedDrawInstFns, g_drawInstOrigs, g_drawInstCount, &GetDrawInstancedDetourFn, "MinHook detoured d3d11 DrawInstanced");
        InstallDetourSlotLocked(fnUpdateSub, g_hookedUpdateSubFns, g_updateSubOrigs, g_updateSubCount, &GetUpdateSubDetourFn, "MinHook detoured d3d11 UpdateSubresource");
    }
    ReleaseSRWLockExclusive(&g_d3dLock);
}

inline HRESULT STDMETHODCALLTYPE Hooked_CreateBuffer(
    ID3D11Device* self, const D3D11_BUFFER_DESC* desc, const D3D11_SUBRESOURCE_DATA* initData, ID3D11Buffer** ppBuffer) {
    DevOrigVtbl orig = GetDevOrig(self);
    if (!orig.createBuffer) return E_FAIL;
    HRESULT hr = orig.createBuffer(self, desc, initData, ppBuffer);
    if (g_hookDepth > 0) return hr;
    if (SUCCEEDED(hr) && desc && ppBuffer && *ppBuffer) {
        AcquireSRWLockExclusive(&g_d3dLock);
        g_monoBufferByteWidths.erase(*ppBuffer);
        g_polyBufferByteWidths.erase(*ppBuffer);
        g_cbContents.erase(*ppBuffer);
        g_batchCbsDirect.erase(*ppBuffer);
        ReleaseSRWLockExclusive(&g_d3dLock);
        if ((desc->BindFlags & D3D11_BIND_CONSTANT_BUFFER) && initData && initData->pSysMem && desc->ByteWidth > 0 &&
            desc->ByteWidth <= kMaxCapturedConstants) {
            InterlockedIncrement(&g_cbCreated);
            RememberConstants(*ppBuffer, initData->pSysMem, desc->ByteWidth);
        }
        if ((desc->MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) && orig.getImmediateContext) {
            ID3D11DeviceContext* ctx = nullptr;
            orig.getImmediateContext(self, &ctx);
            if (ctx) { HookContextMethods(ctx); ctx->Release(); }
        }
    }
    return hr;
}

inline HRESULT STDMETHODCALLTYPE Hooked_CreateVertexShader(
    ID3D11Device* self, const void* pShaderBytecode, SIZE_T bytecodeLength,
    ID3D11ClassLinkage* pClassLinkage, ID3D11VertexShader** ppVertexShader) {
    DevOrigVtbl orig = GetDevOrig(self);
    if (!orig.createVertexShader) return E_FAIL;
    HRESULT hr = orig.createVertexShader(self, pShaderBytecode, bytecodeLength, pClassLinkage, ppVertexShader);
    if (g_hookDepth > 0) return hr;
    if (SUCCEEDED(hr) && ppVertexShader && *ppVertexShader) {
        BufferKind kind = InspectVertexShader(pShaderBytecode, bytecodeLength);
        AcquireSRWLockExclusive(&g_d3dLock);
        if (kind != BufferKind::Unknown) {
            g_vsKinds[*ppVertexShader] = kind;
        } else {
            g_vsKinds.erase(*ppVertexShader);
        }
        ReleaseSRWLockExclusive(&g_d3dLock);
        if (kind != BufferKind::Unknown && orig.getImmediateContext) {
            ID3D11DeviceContext* ctx = nullptr;
            orig.getImmediateContext(self, &ctx);
            if (ctx) { HookContextMethods(ctx); ctx->Release(); }
        }
    }
    return hr;
}

inline void STDMETHODCALLTYPE Hooked_GetImmediateContext(ID3D11Device* self, ID3D11DeviceContext** ppImmediateContext) {
    DevOrigVtbl orig = GetDevOrig(self);
    if (!orig.getImmediateContext) return;
    orig.getImmediateContext(self, ppImmediateContext);
    if (g_hookDepth == 0 && ppImmediateContext && *ppImmediateContext) HookContextMethods(*ppImmediateContext);
}

inline BOOL STDMETHODCALLTYPE Hooked_SetMultithreadProtected(IUnknown* self, BOOL bMTProtect) {
    void** vtbl = *reinterpret_cast<void***>(self);
    PFN_SetMultithreadProtected orig = nullptr;
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_mtOrigs.find(vtbl);
    if (it != g_mtOrigs.end()) orig = it->second;
    ReleaseSRWLockShared(&g_d3dLock);
    BOOL prev = orig ? orig(self, bMTProtect) : FALSE;

    if (g_hookDepth > 0) return prev;
    ID3D11DeviceContext* ctx = nullptr;
    if (SUCCEEDED(self->QueryInterface(__uuidof(ID3D11DeviceContext), reinterpret_cast<void**>(&ctx))) && ctx) {
        HookContextMethods(ctx);
        ctx->Release();
    } else {
        ID3D11Device* dev = nullptr;
        if (SUCCEEDED(self->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) && dev) {
            DevOrigVtbl devOrig = GetDevOrig(dev);
            if (devOrig.getImmediateContext) {
                devOrig.getImmediateContext(dev, &ctx);
                if (ctx) { HookContextMethods(ctx); ctx->Release(); }
            }
            dev->Release();
        }
    }
    return prev;
}

inline void HookMultithreadInterface(IUnknown* obj) {
    if (!obj) return;
    static const GUID kIidD3D10Multithread = {
        0x9B7E4E00, 0x342C, 0x4106, {0xA1, 0x9F, 0x4F, 0x27, 0x04, 0xF6, 0x89, 0xF0}};
    IUnknown* mt = nullptr;
    if (SUCCEEDED(obj->QueryInterface(kIidD3D10Multithread, reinterpret_cast<void**>(&mt))) && mt) {
        void** vtbl = *reinterpret_cast<void***>(mt);
        AcquireSRWLockExclusive(&g_d3dLock);
        if (g_mtOrigs.find(vtbl) == g_mtOrigs.end()) {
            void* prev = nullptr;
            if (PatchSlot(vtbl, kIdxMtSetMultithreadProtected, reinterpret_cast<void*>(&Hooked_SetMultithreadProtected), prev)) {
                g_mtOrigs[vtbl] = reinterpret_cast<PFN_SetMultithreadProtected>(prev);
            }
        }
        ReleaseSRWLockExclusive(&g_d3dLock);
        mt->Release();
    }
}

// Every vtable hook here is installed once per vtable. Another tool (Sunbird's
// desktop themes) may patch the same slot after us; re-hooking would save its
// hook as our "original" while it holds ours, and the two would recurse forever.
inline void HookDeviceVtable(ID3D11Device* dev) {
    if (!dev) return;
    void** vtbl = *reinterpret_cast<void***>(dev);
    AcquireSRWLockExclusive(&g_d3dLock);
    if (g_devOrigs.find(vtbl) == g_devOrigs.end()) {
        DevOrigVtbl orig{};
        void* p1 = nullptr;
        void* p2 = nullptr;
        void* p3 = nullptr;
        if (PatchSlot(vtbl, kIdxDevCreateBuffer, reinterpret_cast<void*>(&Hooked_CreateBuffer), p1) &&
            PatchSlot(vtbl, kIdxDevCreateVertexShader, reinterpret_cast<void*>(&Hooked_CreateVertexShader), p2) &&
            PatchSlot(vtbl, kIdxDevGetImmediateContext, reinterpret_cast<void*>(&Hooked_GetImmediateContext), p3)) {
            orig.createBuffer = reinterpret_cast<PFN_CreateBuffer>(p1);
            orig.createVertexShader = reinterpret_cast<PFN_CreateVertexShader>(p2);
            orig.getImmediateContext = reinterpret_cast<PFN_GetImmediateContext>(p3);
            g_devOrigs[vtbl] = orig;
            Log("Hooked ID3D11Device vtable");
        }
    }
    ReleaseSRWLockExclusive(&g_d3dLock);
    HookMultithreadInterface(dev);
}

inline void TrackSwapChainBackBuffer(IDXGISwapChain* sc) {
    if (!sc) return;
    ID3D11Texture2D* bb = nullptr;
    if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&bb))) && bb) {
        D3D11_TEXTURE2D_DESC td{};
        bb->GetDesc(&td);
        if (td.Width >= 400 && td.Height >= 300) {
            AcquireSRWLockExclusive(&g_d3dLock);
            auto prevIt = g_swapChainCurrentBB.find(sc);
            if (prevIt != g_swapChainCurrentBB.end() && prevIt->second != bb) {
                g_swapChainBackBuffers.erase(prevIt->second);
            }
            g_swapChainCurrentBB[sc] = bb;
            const bool isNew = g_swapChainBackBuffers.insert(bb).second;
            if (isNew && InterlockedIncrement(&g_diagBackBufferLogs) <= kDiagBackBufferLogMax) {
                char buf[160] = {};
                snprintf(buf, sizeof(buf), "Tracking swap chain back buffer %ux%u fmt=%u samples=%u",
                         td.Width, td.Height, static_cast<unsigned>(td.Format), td.SampleDesc.Count);
                Log(buf);
            }
            // Update active viewport directly from the presenting main swapchain so shrink/un-maximize stays accurate
            if (td.Width >= 600 && td.Height >= 400) {
                g_viewportW = td.Width;
                g_viewportH = td.Height;
            }
            ReleaseSRWLockExclusive(&g_d3dLock);
        }
        bb->Release();
    }
}

inline HRESULT STDMETHODCALLTYPE Hooked_SwapChainPresent(IDXGISwapChain* self, UINT syncInterval, UINT flags) {
    void** vtbl = *reinterpret_cast<void***>(self);
    PFN_SwapChainPresent orig = nullptr;
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_presentOrigs.find(vtbl);
    if (it != g_presentOrigs.end()) orig = it->second;
    ReleaseSRWLockShared(&g_d3dLock);

    TrackSwapChainBackBuffer(self);

    ID3D11Device* dev = nullptr;
    if (SUCCEEDED(self->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) && dev) {
        ID3D11DeviceContext* ctx = nullptr;
        DevOrigVtbl devOrig = GetDevOrig(dev);
        if (devOrig.getImmediateContext) devOrig.getImmediateContext(dev, &ctx);
        else dev->GetImmediateContext(&ctx);
        if (ctx) { HookContextMethods(ctx); ctx->Release(); }
        dev->Release();
    }
    return orig ? orig(self, syncInterval, flags) : S_OK;
}

inline void HookSwapChainVtable(IDXGISwapChain* sc) {
    if (!sc) return;
    TrackSwapChainBackBuffer(sc);
    void** vtbl = *reinterpret_cast<void***>(sc);
    AcquireSRWLockExclusive(&g_d3dLock);
    if (g_presentOrigs.find(vtbl) == g_presentOrigs.end()) {
        void* prev = nullptr;
        if (PatchSlot(vtbl, kIdxSwapChainPresent, reinterpret_cast<void*>(&Hooked_SwapChainPresent), prev)) {
            g_presentOrigs[vtbl] = reinterpret_cast<PFN_SwapChainPresent>(prev);
        }
    }
    ReleaseSRWLockExclusive(&g_d3dLock);
}

inline void LogSwapChainDesc1(const char* how, HRESULT hr, const DXGI_SWAP_CHAIN_DESC1* d) {
    char buf[220] = {};
    snprintf(buf, sizeof(buf), "Swap chain via %s: hr=0x%08lx %ux%u fmt=%u samples=%u buffers=%u effect=%u alpha=%u",
             how, static_cast<unsigned long>(hr),
             d ? d->Width : 0u, d ? d->Height : 0u, d ? static_cast<unsigned>(d->Format) : 0u,
             d ? d->SampleDesc.Count : 0u, d ? d->BufferCount : 0u,
             d ? static_cast<unsigned>(d->SwapEffect) : 0u, d ? static_cast<unsigned>(d->AlphaMode) : 0u);
    Log(buf);
}

inline HRESULT STDMETHODCALLTYPE Hooked_CreateSwapChainForHwnd(
    IDXGIFactory2* self, IUnknown* pDevice, HWND hWnd, const DXGI_SWAP_CHAIN_DESC1* pDesc,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pFullscreenDesc, IDXGIOutput* pRestrictToOutput,
    IDXGISwapChain1** ppSwapChain) {
    void** vtbl = *reinterpret_cast<void***>(self);
    FactoryOrigVtbl orig{};
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_factoryOrigs.find(vtbl);
    if (it != g_factoryOrigs.end()) orig = it->second;
    ReleaseSRWLockShared(&g_d3dLock);
    if (!orig.createForHwnd) return E_FAIL;

    HRESULT hr = orig.createForHwnd(self, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
    LogSwapChainDesc1("CreateSwapChainForHwnd", hr, pDesc);
    if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain) HookSwapChainVtable(*ppSwapChain);
    return hr;
}

inline HRESULT STDMETHODCALLTYPE Hooked_CreateSwapChainForComposition(
    IDXGIFactory2* self, IUnknown* pDevice, const DXGI_SWAP_CHAIN_DESC1* pDesc,
    IDXGIOutput* pRestrictToOutput, IDXGISwapChain1** ppSwapChain) {
    void** vtbl = *reinterpret_cast<void***>(self);
    FactoryOrigVtbl orig{};
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_factoryOrigs.find(vtbl);
    if (it != g_factoryOrigs.end()) orig = it->second;
    ReleaseSRWLockShared(&g_d3dLock);
    if (!orig.createForComp) return E_FAIL;

    HRESULT hr = orig.createForComp(self, pDevice, pDesc, pRestrictToOutput, ppSwapChain);
    LogSwapChainDesc1("CreateSwapChainForComposition", hr, pDesc);
    if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain) HookSwapChainVtable(*ppSwapChain);
    return hr;
}

inline HRESULT STDMETHODCALLTYPE Hooked_CreateSwapChain(
    IDXGIFactory* self, IUnknown* pDevice, DXGI_SWAP_CHAIN_DESC* pDesc, IDXGISwapChain** ppSwapChain) {
    void** vtbl = *reinterpret_cast<void***>(self);
    FactoryOrigVtbl orig{};
    AcquireSRWLockShared(&g_d3dLock);
    auto it = g_factoryOrigs.find(vtbl);
    if (it != g_factoryOrigs.end()) orig = it->second;
    ReleaseSRWLockShared(&g_d3dLock);
    if (!orig.createLegacy) return E_FAIL;

    HRESULT hr = orig.createLegacy(self, pDevice, pDesc, ppSwapChain);
    char buf[200] = {};
    snprintf(buf, sizeof(buf), "Swap chain via CreateSwapChain: hr=0x%08lx %ux%u fmt=%u buffers=%u effect=%u",
             static_cast<unsigned long>(hr),
             pDesc ? pDesc->BufferDesc.Width : 0u, pDesc ? pDesc->BufferDesc.Height : 0u,
             pDesc ? static_cast<unsigned>(pDesc->BufferDesc.Format) : 0u,
             pDesc ? pDesc->BufferCount : 0u, pDesc ? static_cast<unsigned>(pDesc->SwapEffect) : 0u);
    Log(buf);
    if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain) HookSwapChainVtable(*ppSwapChain);
    return hr;
}

inline void HookDxgiFactory(IUnknown* unk, const char* via) {
    if (!unk) return;
    IDXGIFactory2* f2 = nullptr;
    if (FAILED(unk->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) || !f2) return;
    void** vtbl = *reinterpret_cast<void***>(f2);
    AcquireSRWLockExclusive(&g_d3dLock);
    bool hookedNow = false;
    if (g_factoryOrigs.find(vtbl) == g_factoryOrigs.end()) {
        FactoryOrigVtbl orig{};
        void* p0 = nullptr;
        void* p1 = nullptr;
        void* p2 = nullptr;
        if (PatchSlot(vtbl, kIdxFactoryCreateSwapChainForHwnd, reinterpret_cast<void*>(&Hooked_CreateSwapChainForHwnd), p1) &&
            PatchSlot(vtbl, kIdxFactoryCreateSwapChainForComposition, reinterpret_cast<void*>(&Hooked_CreateSwapChainForComposition), p2)) {
            orig.createForHwnd = reinterpret_cast<PFN_CreateSwapChainForHwnd>(p1);
            orig.createForComp = reinterpret_cast<PFN_CreateSwapChainForComposition>(p2);
            if (PatchSlot(vtbl, kIdxFactoryCreateSwapChain, reinterpret_cast<void*>(&Hooked_CreateSwapChain), p0)) {
                orig.createLegacy = reinterpret_cast<PFN_CreateSwapChain>(p0);
            }
            g_factoryOrigs[vtbl] = orig;
            hookedNow = true;
        }
    }
    ReleaseSRWLockExclusive(&g_d3dLock);
    f2->Release();
    if (hookedNow) Log(std::string("Hooked DXGI factory swap chain creation (") + via + ")");
}

// Hooks BeginDraw, EndDraw and Scroll on DirectComposition surfaces. Surfaces
// of one class share their methods, so making throwaway surfaces of each kind
// on Discord's own device finds the functions Discord's surfaces call.
inline void HookDCompSurfaces(ID3D11Device* dev) {
    static volatile LONG once = 0;
    if (!dev || InterlockedCompareExchange(&once, 1, 0) != 0) return;
    HMODULE dcomp = LoadLibraryW(L"dcomp.dll");
    if (!dcomp) {
        Log("DComp: dcomp.dll is not available");
        return;
    }
    using PFN_CreateDev1 = HRESULT(WINAPI*)(IDXGIDevice*, REFIID, void**);
    using PFN_CreateDevN = HRESULT(WINAPI*)(IUnknown*, REFIID, void**);
    auto createDev1 = reinterpret_cast<PFN_CreateDev1>(reinterpret_cast<void*>(GetProcAddress(dcomp, "DCompositionCreateDevice")));
    auto createDev2 = reinterpret_cast<PFN_CreateDevN>(reinterpret_cast<void*>(GetProcAddress(dcomp, "DCompositionCreateDevice2")));
    auto createDev3 = reinterpret_cast<PFN_CreateDevN>(reinterpret_cast<void*>(GetProcAddress(dcomp, "DCompositionCreateDevice3")));
    IDXGIDevice* dxgiDev = nullptr;
    if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev))) || !dxgiDev) {
        Log("DComp: no IDXGIDevice to make probe surfaces with");
        return;
    }
    std::vector<IUnknown*> probes;
    std::string report;
    auto note = [&](const char* name, HRESULT hr, size_t before) {
        char buf[64] = {};
        snprintf(buf, sizeof(buf), "%s 0x%08lx +%zu; ", name, static_cast<unsigned long>(hr), probes.size() - before);
        report += buf;
    };
    if (createDev1) {
        const size_t before = probes.size();
        IDCompositionDevice* d1 = nullptr;
        HRESULT hr = createDev1(dxgiDev, __uuidof(IDCompositionDevice), reinterpret_cast<void**>(&d1));
        if (SUCCEEDED(hr) && d1) {
            IDCompositionSurface* s = nullptr;
            IDCompositionVirtualSurface* v = nullptr;
            if (SUCCEEDED(d1->CreateSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s)) && s) probes.push_back(s);
            if (SUCCEEDED(d1->CreateVirtualSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &v)) && v) probes.push_back(v);
            d1->Release();
        }
        note("v1", hr, before);
    }
    // DCompositionCreateDevice2/3 hand out their device only as
    // IDCompositionDevice or IDCompositionDesktopDevice.
    auto probeDesktop = [&](PFN_CreateDevN create, const char* name) {
        if (!create) return;
        const size_t before = probes.size();
        IDCompositionDesktopDevice* dd = nullptr;
        HRESULT hr = create(dxgiDev, __uuidof(IDCompositionDesktopDevice), reinterpret_cast<void**>(&dd));
        if (SUCCEEDED(hr) && dd) {
            IDCompositionSurface* s = nullptr;
            IDCompositionVirtualSurface* v = nullptr;
            if (SUCCEEDED(dd->CreateSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s)) && s) probes.push_back(s);
            if (SUCCEEDED(dd->CreateVirtualSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &v)) && v) probes.push_back(v);
            IDCompositionSurfaceFactory* f = nullptr;
            if (SUCCEEDED(dd->CreateSurfaceFactory(dxgiDev, &f)) && f) {
                s = nullptr;
                v = nullptr;
                if (SUCCEEDED(f->CreateSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s)) && s) probes.push_back(s);
                if (SUCCEEDED(f->CreateVirtualSurface(64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &v)) && v) probes.push_back(v);
                f->Release();
            }
            dd->Release();
        }
        note(name, hr, before);
    };
    probeDesktop(createDev2, "v2");
    probeDesktop(createDev3, "v3");
    dxgiDev->Release();

    AcquireSRWLockExclusive(&g_d3dLock);
    EnsureMinHookLocked();
    size_t begins = 0, ends = 0, scrolls = 0;
    if (g_mhInitialized) {
        for (IUnknown* p : probes) {
            void** vtbl = *reinterpret_cast<void***>(p);
            if (InstallDetourSlotLocked(vtbl[3], g_hookedBeginDrawFns, g_beginDrawOrigs, g_beginDrawCount,
                                        &GetBeginDrawDetourFn, "MinHook detoured DirectComposition BeginDraw")) {
                begins++;
            }
            if (InstallDetourSlotLocked(vtbl[4], g_hookedEndDrawFns, g_endDrawOrigs, g_endDrawCount,
                                        &GetEndDrawDetourFn, "MinHook detoured DirectComposition EndDraw")) {
                ends++;
            }
            if (InstallDetourSlotLocked(vtbl[7], g_hookedScrollFns, g_scrollOrigs, g_scrollCount,
                                        &GetScrollDetourFn, "MinHook detoured DirectComposition Scroll")) {
                scrolls++;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_d3dLock);
    for (IUnknown* p : probes) p->Release();
    Log("DComp probes (device, result, surfaces): " + report);
    char buf[128] = {};
    snprintf(buf, sizeof(buf), "DComp: %zu probe surfaces; new hooks: BeginDraw %zu, EndDraw %zu, Scroll %zu",
             probes.size(), begins, ends, scrolls);
    Log(buf);
}

// Discord can get its DXGI factory from the device's adapter instead of calling
// CreateDXGIFactory through the main module's import table, which is all the
// IAT patches catch. Every factory of one class shares a vtable, so hooking the
// device's own factory catches swap chain creation either way.
inline void HookFactoryOfDevice(ID3D11Device* dev) {
    if (!dev) return;
    IDXGIDevice* dxgiDev = nullptr;
    if (FAILED(dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev))) || !dxgiDev) {
        Log("DXGI: the device has no IDXGIDevice, so its factory cannot be reached");
        return;
    }
    IDXGIAdapter* adapter = nullptr;
    if (SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && adapter) {
        IDXGIFactory2* f2 = nullptr;
        if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&f2))) && f2) {
            HookDxgiFactory(f2, "the device's own factory");
            f2->Release();
        } else {
            Log("DXGI: the adapter's factory is not an IDXGIFactory2");
        }
        adapter->Release();
    }
    dxgiDev->Release();
}

inline HRESULT WINAPI Hooked_CreateDXGIFactory1(REFIID riid, void** ppFactory) {
    if (!g_origCreateDXGIFactory1) return E_FAIL;
    HRESULT hr = g_origCreateDXGIFactory1(riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory) HookDxgiFactory(reinterpret_cast<IUnknown*>(*ppFactory), "CreateDXGIFactory1");
    return hr;
}
inline HRESULT WINAPI Hooked_CreateDXGIFactory2(UINT flags, REFIID riid, void** ppFactory) {
    if (!g_origCreateDXGIFactory2) return E_FAIL;
    HRESULT hr = g_origCreateDXGIFactory2(flags, riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory) HookDxgiFactory(reinterpret_cast<IUnknown*>(*ppFactory), "CreateDXGIFactory2");
    return hr;
}

inline HRESULT WINAPI Hooked_D3D11CreateDevice(
    IDXGIAdapter* pAdapter, D3D_DRIVER_TYPE driverType, HMODULE software, UINT flags,
    const D3D_FEATURE_LEVEL* pFeatureLevels, UINT featureLevels, UINT sdkVersion,
    ID3D11Device** ppDevice, D3D_FEATURE_LEVEL* pFeatureLevel, ID3D11DeviceContext** ppImmediateContext) {
    if (!g_origD3D11CreateDevice) return E_FAIL;
    HRESULT hr = g_origD3D11CreateDevice(
        pAdapter, driverType, software, flags, pFeatureLevels, featureLevels,
        sdkVersion, ppDevice, pFeatureLevel, ppImmediateContext);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        HookDeviceVtable(*ppDevice);
        HookFactoryOfDevice(*ppDevice);
        HookDCompSurfaces(*ppDevice);
        ID3D11DeviceContext* ctx = (ppImmediateContext && *ppImmediateContext) ? *ppImmediateContext : nullptr;
        ID3D11DeviceContext* ownedCtx = nullptr;
        if (!ctx) {
            DevOrigVtbl orig = GetDevOrig(*ppDevice);
            if (orig.getImmediateContext) orig.getImmediateContext(*ppDevice, &ownedCtx);
            ctx = ownedCtx;
        }
        if (ctx) {
            HookContextMethods(ctx);
            HookMultithreadInterface(ctx);
        }
        if (ownedCtx) ownedCtx->Release();
    }
    return hr;
}

} // namespace detail

inline void SetLogCallback(LogFn fn) { detail::g_log = fn; }

inline void SetActiveTheme(const phoenix_theme::Theme& theme, float wallpaperOpacity) {
    AcquireSRWLockExclusive(&detail::g_themeLock);
    detail::g_theme = theme;
    detail::g_effectiveWallpaperOpacity = wallpaperOpacity;
    ReleaseSRWLockExclusive(&detail::g_themeLock);
    if (theme.active || phoenix_wallpaper::HasLoadedWallpaper()) {
        if (detail::g_diagnostics) InterlockedExchange(&detail::g_diagQuadLogs, 2);
    }
}

inline void* GetCreateDeviceHookPtr() { return reinterpret_cast<void*>(&detail::Hooked_D3D11CreateDevice); }
inline void** GetCreateDeviceOrigSlot() { return reinterpret_cast<void**>(&detail::g_origD3D11CreateDevice); }
inline void* GetCreateDxgiFactory1HookPtr() { return reinterpret_cast<void*>(&detail::Hooked_CreateDXGIFactory1); }
inline void** GetCreateDxgiFactory1OrigSlot() { return reinterpret_cast<void**>(&detail::g_origCreateDXGIFactory1); }
inline void* GetCreateDxgiFactory2HookPtr() { return reinterpret_cast<void*>(&detail::Hooked_CreateDXGIFactory2); }
inline void** GetCreateDxgiFactory2OrigSlot() { return reinterpret_cast<void**>(&detail::g_origCreateDXGIFactory2); }

} // namespace phoenix_d3d
