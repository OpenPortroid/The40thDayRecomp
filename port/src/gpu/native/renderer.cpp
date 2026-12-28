// renderer.cpp - Native D3D12 renderer (see renderer.h).
//
// Model:
// - Render targets are host textures keyed by their EDRAM placement
//   (base tile, format, pitch, MSAA) - EDRAM itself is not emulated.
// - Resolves copy host render targets into host textures keyed by the
//   destination guest address; texture fetches of that address use them.
// - Vertex data is fetched by the translated shaders straight from guest
//   physical memory, which is exposed to the GPU as a D3D12 heap opened over
//   the guest memory file mapping (no copies, no tracking).
// - Index data is copied (with endian swap / primitive conversion) per draw.
#include "renderer.h"
#include "mp_mode.h"
#include "mp_launch.h"

#include <windows.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <intrin.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <list>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <bit>
#include <bitset>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/hash.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#include "fast_hash.h"
#include "hlsl_shared.h"
#include "native_graphics_system.h"
#include "overlay.h"
#include "../../aspect_ratio.h"
#include "../../coop.h"
#include "../../keyboard_prompts.h"
#include "../../log_files.h"
#include "../../perf_overlay.h"
#include "../../scene_view.h"
#include "pm4.h"
#include "shader_cache.h"
#include "texture_loader.h"

#include <rex/graphics/pipeline/texture/info.h>

using Microsoft::WRL::ComPtr;
using rex::graphics::FormatInfo;

REXCVAR_DEFINE_BOOL(ao2_native_gpu_frame_log, false, "Debug",
                    "Record campaign and MP frame intervals and command thread waits in native_frames.csv");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_pending_log, false, "Debug",
                    "Track blocked draws in native_pending.csv and first use in shader_use[_mp].csv");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_prewarm_targets, true, "GPU",
                    "Allocate common campaign targets over successive loading frames");
REXCVAR_DECLARE(int32_t, ao2_native_gpu_capture_frame);
REXCVAR_DECLARE(int32_t, ao2_scope_trace_frames);
REXCVAR_DECLARE(int32_t, ao2_native_gpu_trace_ring);
REXCVAR_DECLARE(bool, ao2_native_gpu_occlusion_depth_snap);
REXCVAR_DECLARE(bool, ao2_native_gpu_conservative_box_visibility);
REXCVAR_DEFINE_BOOL(ao2_native_gpu_immediate_boxes, false, "GPU",
                    "Report conservative scene box visibility without waiting for the GPU");
REXCVAR_DECLARE(int32_t, ao2_native_gpu_writeback_texels);
REXCVAR_DECLARE(bool, ao2_native_gpu_debug_layer);
REXCVAR_DECLARE(bool, ao2_native_gpu_async_pipelines);
REXCVAR_DECLARE(bool, ao2_native_gpu_edram_mirrors);
REXCVAR_DECLARE(double, ao2_native_gpu_resolution_scale);
REXCVAR_DECLARE(int32_t, ao2_native_gpu_small_target_width);
REXCVAR_DEFINE_BOOL(ao2_native_gpu_compare_particles, false, "Debug", "Capture a reference particle composite alongside the optimized draw");
// Experimental: saves GPU bandwidth, but delaying query submissions can
// increase frame latency even when the GPU is busy at the time of the check.
REXCVAR_DEFINE_BOOL(ao2_native_gpu_hdr_elision, false, "GPU", "Cancel unread HDR resolves overwritten before submission");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_fxaa_rotate, true, "GPU", "Render FXAA directly into a replacement scene target");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_fxaa_reuse, true, "GPU", "Use the scene resolve as FXAA input when lossless");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_video_reuse, true, "GPU", "Reuse unchanged full-screen YUV conversions");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_stencil_in_place, true, "GPU", "Clear stencil in the current scene depth surface");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_direct_clears, true, "GPU", "Clear whole tiles directly in their single-sample surface");
REXCVAR_DEFINE_BOOL(ao2_native_gpu_tonemap_overwrite, true, "GPU", "Discard fully overwritten EDRAM tiles under the tone mapper");
REXCVAR_DECLARE(bool, ao2_native_gpu_capture_draws);
REXCVAR_DECLARE(std::string, ao2_native_gpu_capture_after_draws);
REXCVAR_DECLARE(std::string, ao2_native_gpu_skip_shaders);
REXCVAR_DECLARE(bool, ao2_native_gpu_debug_upload_vertices);
REXCVAR_DECLARE(int32_t, ao2_native_gpu_submit_draws);
REXCVAR_DECLARE(bool, ao2_native_gpu_frame_pacing);
REXCVAR_DECLARE(int32_t, ao2_native_gpu_pacing_margin_us);
REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DECLARE(bool, ao2_vsync);
REXCVAR_DECLARE(int32_t, ao2_anisotropy);
REXCVAR_DECLARE(bool, ao2_depth_of_field);
REXCVAR_DECLARE(double, ao2_brightness);
REXCVAR_DECLARE(double, ao2_bloom_threshold_scale);
REXCVAR_DECLARE(double, ao2_bloom_strength);
REXCVAR_DECLARE(double, ao2_scene_exposure);
REXCVAR_DEFINE_BOOL(ao2_mp_auto_exposure, false, "GPU",
                    "Allow multiplayer tone mapping and bloom to adapt to scene luminance");
REXCVAR_DECLARE(double, ao2_contrast);
REXCVAR_DECLARE(double, ao2_saturation);
REXCVAR_DECLARE(double, ao2_sharpen);
REXCVAR_DECLARE(int32_t, ao2_antialiasing);
REXCVAR_DECLARE(int32_t, ao2_ambient_occlusion);
REXCVAR_DECLARE(bool, ao2_ambient_occlusion_debug);
REXCVAR_DECLARE(bool, ao2_ambient_occlusion_half);
REXCVAR_DECLARE(bool, ao2_native_gpu_placed_textures);
REXCVAR_DECLARE(int32_t, ao2_native_gpu_upload_threads);
REXCVAR_DECLARE(bool, ao2_fxaa_debug);
REXCVAR_DECLARE(double, ao2_ambient_occlusion_near);
REXCVAR_DECLARE(double, ao2_ambient_occlusion_radius);
int32_t FpsTarget(); // midasm_hooks.cpp

namespace ao2::gpu
{
  namespace xenos = rex::graphics::xenos;
  namespace reg = rex::graphics::reg;
  namespace texture_util = rex::graphics::texture_util;
  using namespace rex::graphics;

  namespace
  {
    constexpr uint32_t kFrameCount = 3;
    constexpr uint64_t kUploadSize = 256ull << 20;
    constexpr uint32_t kViewsPerFrame = 65536;
    constexpr uint32_t kSamplerHeapSize = 2048;
    constexpr uint32_t kCpuSamplerCount = 1024;
    constexpr uint32_t kTransientRtvCount = 64;
    constexpr uint64_t kReadbackSize = 4ull << 20;
    constexpr uint32_t kMaxTextureBindings = 16;
    constexpr uint32_t kPhysicalSize = 0x20000000;
    constexpr uint64_t kPhysicalFileOffset = 0x100000000ull;
    constexpr uint32_t kBackBufferCount = 3;

    enum RootParam : uint32_t
    {
      kRootVSConstants,
      kRootPSConstants,
      kRootSystemConstants,
      kRootSharedMemory,
      kRootPSTextures,
      kRootPSSamplers,
      kRootVSTextures,
      kRootVSSamplers,
      kRootCount,
    };

    // Rectangle lists: expand each triangle into a quad (4th vertex completes
    // the parallelogram opposite the corner at the right angle). The strip
    // (c, a, b, f) keeps the winding of the guest triangle (c, a, b is a
    // rotation of it), so face culling treats the quad like the guest does.
    const char kRectGS[] = R"(
struct XeVertexOut {
  float4 o[16] : TEXCOORD0;
  float4 misc : TEXCOORD16;
  float4 position : SV_Position;
  float4 clip0 : SV_ClipDistance0;
  float2 clip1 : SV_ClipDistance1;
};
[maxvertexcount(4)]
void main(triangle XeVertexOut v[3], inout TriangleStream<XeVertexOut> s) {
  float2 p0 = v[0].position.xy / v[0].position.w;
  float2 p1 = v[1].position.xy / v[1].position.w;
  float2 p2 = v[2].position.xy / v[2].position.w;
  float d01 = dot(p1 - p0, p1 - p0), d12 = dot(p2 - p1, p2 - p1), d20 = dot(p0 - p2, p0 - p2);
  uint c = (d12 >= d01 && d12 >= d20) ? 0u : ((d20 >= d01) ? 1u : 2u);
  uint a = (c + 1u) % 3u, b = (c + 2u) % 3u;
  XeVertexOut f;
  [unroll] for (uint i = 0; i < 16; ++i) { f.o[i] = v[a].o[i] + v[b].o[i] - v[c].o[i]; }
  f.misc = v[c].misc;
  f.position = v[a].position + v[b].position - v[c].position;
  f.clip0 = v[a].clip0 + v[b].clip0 - v[c].clip0;
  f.clip1 = v[a].clip1 + v[b].clip1 - v[c].clip1;
  s.Append(v[c]); s.Append(v[a]); s.Append(v[b]); s.Append(f);
}
)";

    // Fullscreen triangle sampling the [0, uv_scale] part of the source, then
    // the guest display gamma ramp (256-entry DC_LUT table, 10 bits per
    // component: blue 0:9, green 10:19, red 20:29), interpolated because the
    // source is scaled. The ramp is a buffer, not a constant buffer: every
    // pixel reads other entries, and constant reads that differ across a wave
    // run one after another.
    const char kBlitShader[] = R"(
Texture2D t : register(t0);
SamplerState smp : register(s0);
cbuffer c : register(b0) {
  float2 uv_scale; uint swap_red_blue; float inv_gamma;
  float contrast; float saturation; float sharpen; float pad0;
  float2 texel; // one source pixel in uv
};
StructuredBuffer<uint> gamma_ramp : register(t1);
struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; };
VO vs(uint id : SV_VertexID) {
  VO o; o.uv = float2((id << 1) & 2, id & 2); o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1); return o;
}
float Ramp(uint i, uint shift) { return float((gamma_ramp[i] >> shift) & 0x3FFu) * (1.0 / 1023.0); }
float4 ps(VO i) : SV_Target {
  float2 uv = i.uv * uv_scale;
  float3 c = t.Sample(smp, uv).rgb;
  if (sharpen > 0.0) {
    // Contrast-adaptive sharpening (after AMD's CAS): a cross of neighbours,
    // weighted less where the neighbourhood already has strong contrast.
    float3 n = t.Sample(smp, uv - float2(0, texel.y)).rgb, s = t.Sample(smp, uv + float2(0, texel.y)).rgb;
    float3 w = t.Sample(smp, uv - float2(texel.x, 0)).rgb, e = t.Sample(smp, uv + float2(texel.x, 0)).rgb;
    float3 mn = min(c, min(min(n, s), min(w, e))), mx = max(c, max(max(n, s), max(w, e)));
    float3 amp = sqrt(saturate(min(mn, 2.0 - mx) / max(mx, 1e-4)));
    float3 wt = -amp * lerp(0.125, 0.2, sharpen);
    c = saturate((c + (n + s + w + e) * wt) / (1.0 + 4.0 * wt));
  }
  c = saturate(swap_red_blue != 0u ? c.bgr : c);
  c = saturate((c - 0.5) * contrast + 0.5);
  float luma = dot(c, float3(0.2126, 0.7152, 0.0722));
  c = saturate(lerp(luma.xxx, c, saturation));
  c = pow(c, inv_gamma) * 255.0;
  float3 r;
  [unroll] for (uint k = 0; k < 3; ++k) {
    uint i0 = min(uint(c[k]), 254u);
    uint shift = (2u - k) * 10u;
    r[k] = lerp(Ramp(i0, shift), Ramp(i0 + 1u, shift), c[k] - float(i0));
  }
  return float4(r, 1.0);
}
)";

    // Dear ImGui overlay: ImDrawVert (position, uv, RGBA8 color) times the
    // texture, alpha blended over the presented picture.
    const char kOverlayShader[] = R"(
cbuffer c : register(b0) { float2 scale; float2 offset; };
Texture2D t : register(t0);
SamplerState smp : register(s0);
struct VI { float2 p : POSITION; float2 uv : TEXCOORD0; float4 c : COLOR0; };
struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 c : COLOR0; };
VO vs(VI i) { VO o; o.p = float4(i.p * scale + offset, 0, 1); o.uv = i.uv; o.c = i.c; return o; }
float4 ps(VO i) : SV_Target { return i.c * t.Sample(smp, i.uv); }
)";

    // Host render target standing for an EDRAM surface. Color resources are
    // typeless: `format` is the linear view (raw bits), gamma surfaces render
    // through `view_srgb`.
    struct RenderTarget
    {
      ComPtr<ID3D12Resource> resource;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
      DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
      uint32_t width = 0, height = 0, samples = 1;
      uint32_t scale4 = 4; // host pixels per guest pixel, in quarters (see SurfaceScale4)
      bool depth = false;
      bool fixed16 = false; // k_16_16(_16_16): values stored /32 (EDRAM range -32...32)
      D3D12_CPU_DESCRIPTOR_HANDLE view = {};
      D3D12_CPU_DESCRIPTOR_HANDLE view_srgb = {};
      // EDRAM placement (see ClaimEdram).
      uint32_t edram_base = 0, edram_pitch = 0, edram_format = 0, edram_id = 0;
      bool is_64bpp = false;
      // Valid until this target actually loses a tile to another surface.
      D3D12_RECT claimed = {};
      // EDRAM tiles known to hold one value (after clears), so transfers from
      // them become clears. Component 0: the color cell / depth bits (raw cell
      // with the stencil byte zero), 1: the stencil byte (depth only).
      std::bitset<2048> uniform_tiles[2];
      uint32_t uniform_value[2] = {};
      D3D12_RECT exact_depth_clear = {};
      uint32_t exact_depth24 = 0;
      // Depth: some draw had the stencil test enabled (otherwise its stencil
      // is never transferred in).
      bool stencil_used = false;
      // Mirrors (g.edram_mirror) of the EDRAM tiles it owns, forgotten on writes.
      uint32_t mirror_count[2] = {};
    };

    // Resolve destination (render-to-texture), keyed by guest address.
    struct HostTexture
    {
      ComPtr<ID3D12Resource> resource;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
      DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN; // view for unsigned sampling
      DXGI_FORMAT snorm = DXGI_FORMAT_UNKNOWN;  // view for signed sampling, if any
      uint32_t swizzle = xenos::XE_GPU_TEXTURE_SWIZZLE_RGBA;
      uint32_t width = 0, height = 0; // guest texels
      uint32_t scale4 = 4;            // of the render target it is resolved from (host size = ScaleSize)
      uint64_t last_frame = 0;
      // Guest write epoch at the resolve and the watched destination range: if
      // the CPU later writes there, the memory holds the CPU's data, not ours.
      uint32_t epoch = 0;
      uint32_t checked_epoch = 0; // global write epoch of the last WrittenSince check
      uint32_t guest_size = 0;
      // The last resolve swapped red and blue (guest ARGB layout: the game's
      // fetch swizzle undoes it; the present blit and captures do too).
      bool red_blue_swapped = false;
      bool from_depth = false;
      uint64_t serial = 0;       // order of the last resolve into it (g_resolve_serial)
      bool small_source = false; // resolved from a small render target (see SmallTarget)
      // Guest-sized (box-downscaled) copy for draws into small render targets
      // (see PrepareTextures), rebuilt when a resolve changed the texture.
      uint64_t generation = 0;
      ComPtr<ID3D12Resource> lowres;
      D3D12_RESOURCE_STATES lowres_state = D3D12_RESOURCE_STATE_COMMON;
      uint64_t lowres_generation = UINT64_MAX;
    };

    // Texture loaded from guest memory.
    struct CachedTexture
    {
      uint64_t upload_id = 0;
      ComPtr<ID3D12Resource> resource;
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
      GuestTextureDesc desc;
      const HostTextureFormat *host = nullptr;
      uint32_t mip_levels = 1, array_size = 1, depth = 1;
      uint32_t epoch = 0;         // guest write epoch the data was loaded at
      uint32_t checked_epoch = 0; // global write epoch at the last check
      uint64_t validated_frame = UINT64_MAX;
      bool loaded = false, failed = false, cube = false;
      bool prompt_pending = false;
      std::weak_ptr<const ao2::prompts::Picture> uploaded_prompt;
      bool replaced = false;           // our picture, not the guest's (keyboard_prompts)
      uint32_t prompts_generation = 0; // keyboard_prompts' switch it was looked at for
      // Split-screen: the guest's own picture of a replaced texture, for the
      // gamepad player's part of the screen (keyboard_prompts.h SplitRegions).
      std::unique_ptr<CachedTexture> guest;
    };

    struct PipelineKey
    {
      const void *vs = nullptr, *ps = nullptr;
      uint8_t rt_formats[4] = {};
      uint8_t ds_format = 0;
      uint8_t samples = 1;
      uint8_t topology = 0; // D3D12_PRIMITIVE_TOPOLOGY_TYPE
      uint8_t rect_gs = 0;
      uint32_t blend[4] = {}; // RB_BLENDCONTROL, 0 = disabled
      uint8_t write_mask[4] = {};
      uint32_t depth_control = 0;
      uint32_t stencil_masks = 0; // read | write << 8 (front), bf << 16
      uint32_t raster = 0;
      float depth_bias_slope = 0.0f; // host SlopeScaledDepthBias (see PolygonOffset)
      uint32_t reserved = 0;         // no implicit padding (keys are compared and stored as bytes)
      bool operator==(const PipelineKey &o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }
    };
    struct PipelineKeyHash
    {
      size_t operator()(const PipelineKey &k) const
      {
        // Looked up for every draw (in memory only: not stored).
        return size_t(XXH3_64bits(&k, sizeof(k)));
      }
    };

    // Resolve result to copy back into guest memory once the GPU is done
    // (the CPU reads some of them, e.g. the 1x1 average luminance).
    struct Writeback
    {
      uint64_t offset;                 // in the frame's readback buffer
      uint32_t row_pitch;              // of the read back rows
      uint32_t x0, y0, width, height;  // texels
      uint32_t dest_base, dest_pitch;  // guest (tiled) destination
      uint32_t bytes_per_texel;
      xenos::Endian128 endian;
      uint32_t scale4;                 // of the texture (the read back rows are its host texels)
      uint32_t host_x0, host_y0;       // host texel the read back rows start at
      std::vector<uint8_t> before;     // destination bytes when the resolve was recorded
      std::vector<uint32_t> addresses; // guest address of each texel (UINT32_MAX: not readable)
      uint32_t lowest = 0, highest = 0; // range of the readable texels' bytes
    };

    // GPU time categories (timestamps written when the category changes).
    enum GpuCategory : uint8_t
    {
      kGpuDraw,
      kGpuTransfer,
      kGpuResolve,
      kGpuClear,
      kGpuUpload,
      kGpuCopy,
      kGpuPresent,
      kGpuAo,
      kGpuFxaa,
      kGpuDownsample,
      kGpuCategoryCount,
      kGpuEnd = 0xFE, // last timestamp of a command list
      kGpuNone = 0xFF,
    };
    const char *const kGpuCategoryNames[kGpuCategoryCount] = {"draw", "transfer", "resolve", "clear",
                                                              "upload", "copy", "present", "ao", "fxaa", "downsample"};
    constexpr uint32_t kTimestampsPerFrame = 16384;
    constexpr uint32_t kOcclusionPerFrame = 4096; // host occlusion queries per frame slot

    // Guest occlusion query (between two EVENT_WRITE_ZPD). Each of its draws is
    // counted by a host occlusion query ("segment"; contiguous in the frame
    // slot's range), summed once the GPU is done and written to guest memory.
    struct OcclusionQuery
    {
      uint32_t address = 0;              // guest sample count struct of the end event
      uint32_t slot = 0, first = 0, count = 0;
      uint64_t epoch = 0;                // of the slot's range when the first segment was recorded
      uint64_t fence = 0;                // submission with the segments
      uint32_t draws = 0, recorded = 0;
      uint32_t fallback = 1000;          // samples reported when unknown
      bool unknown = false;              // a draw was not counted: report the fallback count
      uint32_t expect[8] = {};           // the struct as the end event left it (WriteOcclusionResult)
      // Diagnostics of results that drop to 0 (LogOcclusionZero): when the
      // query was counted and ended, the flushes around it, its depth target.
      uint64_t first_frame = 0, end_frame = 0;
      uint64_t first_fence = 0;          // g.fence_value at the first segment
      uint64_t flushes_first = 0, flushes_end = 0;
      const void *depth_first = nullptr;
      bool box_visibility = true;       // all counted draws are scene visibility boxes
      // The first draw's vertices (fetch constant of the first binding) and
      // indices as the GPU read them (hash of up to 4 KB each): the game may
      // write them after the kick, counting on the real GPU's lag.
      uint32_t vb_address = 0, vb_bytes = 0, ib_address = 0, ib_bytes = 0;
      uint64_t vb_hash = 0, ib_hash = 0;
      // Everything to replay the first draw offline (box_replay_<frame>.txt).
      std::shared_ptr<struct BoxCapture> box;
    };

    struct BoxCapture
    {
      // Every vertex binding's whole buffer (the box shader fetches by box
      // number and corner, not by vertex index), shared by the frame's boxes.
      struct Buffer
      {
        uint32_t fetch_constant = 0, address = 0, size = 0, stride = 0, endian = 0;
        std::shared_ptr<const std::vector<uint8_t>> bytes;
      };
      std::vector<Buffer> buffers;
      uint32_t first_vertex = 0, count = 0, prim = 0;
      uint64_t vs_hash = 0;
      const void *vs = nullptr; // CompiledShader, for its disassembly
      std::vector<std::pair<uint32_t, std::array<float, 4>>> vs_consts;
      PipelineKey key;
      D3D12_VIEWPORT viewport = {};
      D3D12_RECT scissor = {};
      float ndc_scale[3] = {}, ndc_offset[3] = {};
      uint32_t scale4 = 4;
      uint32_t clip_cntl = 0, mode_cntl = 0, vte_cntl = 0, depth_info = 0;
    };

    struct Frame
    {
      uint32_t oq_count = 0, oq_resolved = 0; // occlusion segments recorded / resolved
      // Timestamps of this frame slot: category starting at each one.
      uint32_t ts_count = 0, ts_resolved = 0;
      uint8_t ts_last = kGpuNone;
      uint8_t ts_category[kTimestampsPerFrame] = {};
      ComPtr<ID3D12CommandAllocator> allocator;
      ComPtr<ID3D12Resource> upload;
      uint8_t *upload_mapped = nullptr;
      uint64_t upload_offset = 0;
      uint32_t views_used = 0;
      uint64_t fence_value = 0;
      ComPtr<ID3D12Resource> readback;
      uint8_t *readback_mapped = nullptr;
      uint64_t readback_offset = 0;
      std::vector<Writeback> writebacks;
      // Descriptor tables used by earlier draws must survive until this
      // frame slot's fence, even if they were bound in a previous list.
      std::vector<ComPtr<ID3D12DescriptorHeap>> retired_samplers;
      std::vector<ComPtr<ID3D12PipelineState>> capture_pipelines;
    };

    struct State
    {
      bool initialized = false;
      bool failed = false;
      ComPtr<IDXGIFactory6> factory;
      ComPtr<ID3D12Device> device;
      ComPtr<ID3D12InfoQueue> info_queue;
      uint64_t debug_messages_logged = 0;
      ComPtr<ID3D12CommandQueue> queue;
      ComPtr<ID3D12GraphicsCommandList> list;
      ComPtr<ID3D12GraphicsCommandList1> list1;
      ComPtr<ID3D12Fence> fence;
      HANDLE fence_event = nullptr;
      uint64_t fence_value = 0;
      Frame frames[kFrameCount];
      ComPtr<ID3D12QueryHeap> timestamp_heap;
      ComPtr<ID3D12Resource> timestamp_readback;
      const uint64_t *timestamps = nullptr; // mapped readback
      uint64_t timestamp_frequency = 0;
      uint64_t gpu_ticks[kGpuCategoryCount] = {};
      // Guest occlusion queries.
      ComPtr<ID3D12QueryHeap> occlusion_heap;
      ComPtr<ID3D12Resource> occlusion_readback;
      const uint64_t *occlusion_results = nullptr; // mapped readback
      uint64_t occlusion_epoch = 0;                // incremented when a slot's range restarts
      bool occlusion_active = false;
      OcclusionQuery occlusion;                    // being recorded
      std::vector<OcclusionQuery> occlusion_ended; // in the open command list
      // Submitted, waiting for the GPU; shared with the occlusion thread (occlusion_mutex).
      std::deque<OcclusionQuery> occlusion_pending;
      std::mutex occlusion_mutex;
      std::condition_variable occlusion_submitted;
      std::thread occlusion_thread;
      std::atomic<uint64_t> occlusion_queries = 0, occlusion_visible = 0, occlusion_unknown = 0;
      std::atomic<uint64_t> occlusion_stale = 0, writeback_stale = 0; // results not written (memory reused)
      uint64_t occlusion_submits = 0;
      uint32_t draws_since_submit = 0; // recorded in the open command list
      uint64_t early_submits = 0, early_submits_idle = 0;
      // Traced frame: GPU time of every draw (written to gpu_draws.txt when done).
      struct DrawTiming
      {
        uint64_t draw, vs, ps;
        uint32_t begin, end; // timestamp indices in the frame slot
        uint32_t pixels;     // viewport area (guest pixels)
      };
      std::vector<DrawTiming> draw_timings;
      uint32_t draw_timings_slot = UINT32_MAX;
      uint32_t frame_index = 0;
      uint64_t frame_number = 0;
      // Bumped whenever a frame's view ring starts over: every frame, and
      // again when FlushAndWait reopens the same frame. Tables written before
      // that are overwritten by the next ones.
      uint64_t view_ring_generation = 0;
      bool list_open = false;

      // Swap chain on the game window, created on the first swap after the
      // window exists and resized with its client area.
      HWND hwnd = nullptr;
      ComPtr<IDXGISwapChain3> swapchain;
      ComPtr<ID3D12Resource> backbuffers[kBackBufferCount];
      ComPtr<ID3D12DescriptorHeap> backbuffer_rtv_heap;
      D3D12_CPU_DESCRIPTOR_HANDLE backbuffer_rtv[kBackBufferCount] = {};
      uint32_t swapchain_width = 0, swapchain_height = 0;
      bool tearing = false;

      // Resources replaced while earlier frames may still use them.
      std::vector<std::pair<uint64_t, ComPtr<ID3D12Resource>>> graveyard;

      ComPtr<ID3D12Heap> shared_heap;
      ComPtr<ID3D12Resource> shared_memory;
      // Fallback when guest memory can't be mapped: a GPU mirror of physical
      // memory, refreshed per draw with the vertex ranges the shader fetches.
      bool shared_memory_is_mirror = false;
      D3D12_RESOURCE_STATES mirror_state = D3D12_RESOURCE_STATE_COMMON;
      uint64_t mirror_bytes = 0;

      ComPtr<ID3D12RootSignature> root_signature;
      ComPtr<ID3D12DescriptorHeap> view_heap;    // shader visible
      ComPtr<ID3D12DescriptorHeap> sampler_heap; // shader visible
      std::vector<ComPtr<ID3D12DescriptorHeap>> free_sampler_heaps;
      uint32_t sampler_switches = 0, sampler_fallbacks = 0;
      ComPtr<ID3D12DescriptorHeap> cpu_view_heap;
      ComPtr<ID3D12DescriptorHeap> rtv_heap, dsv_heap;
      uint32_t view_size = 0, sampler_size = 0, rtv_size = 0, dsv_size = 0;
      uint32_t cpu_views_used = 0, rtvs_used = 0, dsvs_used = 0, samplers_used = 0;
      D3D12_CPU_DESCRIPTOR_HANDLE null_srv_2d = {}, null_srv_3d = {}, null_srv_cube = {};
      ComPtr<ID3D12DescriptorHeap> cpu_sampler_heap;
      std::unordered_map<uint32_t, uint32_t, FastHash> sampler_descriptors; // key -> cpu heap index
      std::unordered_map<uint64_t, uint32_t, FastHash> sampler_tables;      // keys hash -> visible heap index

      std::unordered_map<uint64_t, std::unique_ptr<CachedTexture>, FastHash> textures;
      std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints;
      std::vector<UINT> footprint_rows;
      std::vector<UINT64> footprint_row_bytes;

      std::unordered_map<uint64_t, std::unique_ptr<RenderTarget>, FastHash> render_targets;
      std::unordered_map<uint32_t, std::unique_ptr<HostTexture>, FastHash> resolved;
      // Other formats/sizes recently resolved to the same address (games
      // alternate them within a frame - the scene and its 2_10_10_10 copy,
      // two views' downsamples): reused instead of recreated every time.
      std::unordered_multimap<uint32_t, std::unique_ptr<HostTexture>> resolved_spare;
      std::unordered_map<PipelineKey, ComPtr<ID3D12PipelineState>, PipelineKeyHash> pipelines;

      // Pipeline storage (see "Pipeline storage" below).
      struct StoredShader
      {
        uint8_t type;
        uint64_t hash, modification;
        std::vector<uint32_t> dwords; // big-endian, as in guest memory
      };
      struct StoredPipeline
      {
        uint64_t vs_hash, vs_modification, ps_hash, ps_modification;
        PipelineKey key; // vs / ps null
      };
      struct PsoJob
      {
        PipelineKey key;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
      };
      FILE *storage = nullptr;
      const char *storage_path = "shader_cache/pipelines.bin";
      bool storage_loaded = false;
      std::unordered_set<uint64_t> stored_shaders, stored_pipelines;
      std::vector<StoredPipeline> prewarm_pipelines;
      std::vector<uint32_t> waiting_pipelines;
      std::unordered_map<uint64_t, const CompiledShader *> prewarm_compiled;
      uint64_t prewarm_frame = ~0ull;
      uint32_t prewarm_created = 0;
      uint32_t prewarm_scanned_jobs = ~0u;
      bool defer_catalog = false;
      std::chrono::steady_clock::time_point prewarm_start;
      bool prewarm_logged = false;
      std::mutex pso_mutex;
      std::condition_variable pso_cv;
      std::list<PsoJob> pso_jobs, draw_pso_jobs;
      std::unordered_map<PipelineKey, std::list<PsoJob>::iterator, PipelineKeyHash> catalog_jobs;
      std::vector<std::pair<PipelineKey, ComPtr<ID3D12PipelineState>>> pso_done;
      std::unordered_map<PipelineKey, bool, PipelineKeyHash> pso_queued; // true once requested by a draw
      std::atomic<bool> pso_results_ready{false};
      bool pso_thread_started = false;
      uint64_t frame_draw_ticks = 0, frame_resolve_ticks = 0;
      uint32_t frame_adopted = 0;
      bool measure_commands = false, track_pending = false;
      std::vector<uint8_t> rect_gs;
      ComPtr<ID3D12PipelineState> blit_pso;
      ComPtr<ID3D12RootSignature> blit_root;
      // Dear ImGui overlay (overlay.h), created on first use.
      ComPtr<ID3D12PipelineState> overlay_pso;
      ComPtr<ID3D12RootSignature> overlay_root;
      bool overlay_failed = false;
      std::unordered_map<uint64_t, ComPtr<ID3D12Resource>> overlay_textures;

      ComPtr<ID3D12RootSignature> resolve_root;
      ComPtr<ID3D12CommandSignature> resolve_draw;
      // Only the open list's argument buffer may be edited. A read or a
      // submission commits the draw by dropping this handle, never by waiting.
      struct PendingHdr
      {
        uint64_t serial = 0;
        void *args = nullptr;
        uint64_t draw = 0;
      } pending_hdr;
      uint64_t hdr_candidates = 0, hdr_cancelled = 0;
      std::vector<uint8_t> resolve_vs, resolve_ps[5];
      std::unordered_map<uint32_t, ComPtr<ID3D12PipelineState>> resolve_pipelines;
      ComPtr<ID3D12DescriptorHeap> transient_rtv_heap;
      uint32_t transient_rtvs_used = 0;
      uint64_t capture_index = 0;
      std::unordered_set<const void *> traced_textures; // CPU textures captured in the traced frame
      // Host pixels per guest pixel along each axis, in quarters (4 = 1x,
      // 6 = 1.5x, 8 = 2x): render targets and resolve destinations are that
      // much larger, guest-space rectangles are scaled when recorded. Small
      // render targets (at most `small_width` guest pixels wide, see
      // SmallTarget) use `small_scale4`, the next whole scale.
      uint32_t target_prewarm_limit4 = 8;
      uint32_t scale4 = 4, small_scale4 = 4, small_width = 0;
      // Command list state set by the last draw: redundant calls are skipped.
      // `valid` is cleared by anything else that sets state on the list.
      struct BoundState
      {
        bool valid = false;
        ID3D12PipelineState *pso = nullptr;
        uint32_t rtv_count = 0;
        D3D12_CPU_DESCRIPTOR_HANDLE rtvs[4] = {}, dsv = {};
        D3D12_VIEWPORT viewport = {};
        D3D12_RECT scissor = {};
        float blend[4] = {};
        uint32_t stencil_ref = 0;
        D3D12_GPU_VIRTUAL_ADDRESS cbv[3] = {};
        D3D12_GPU_DESCRIPTOR_HANDLE tables[4] = {};
        D3D12_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
      } bound;
      // Float constants uploaded in this upload generation, per stage: reused
      // while the guest did not write them.
      struct ConstantUpload
      {
        uint64_t generation = UINT64_MAX;
        uint32_t base = 0, version0 = 0, version1 = 0;
        D3D12_GPU_VIRTUAL_ADDRESS address = 0;
      } constant_uploads[2];
      uint64_t upload_generation = 0; // incremented when an upload ring is reset
      // Fetch constant (6 dwords) -> texture validated this frame.
      struct FetchCacheEntry
      {
        uint32_t words[6];
        CachedTexture *texture;
        uint64_t frame;
      };
      std::unordered_map<uint64_t, FetchCacheEntry, FastHash> fetch_cache;
      // Guest display gamma ramp (DC_LUT 256-entry table), applied when presenting.
      uint32_t gamma_ramp[256] = {};
      uint64_t resolves_copied = 0, resolves_drawn = 0, lowres_copies = 0;
      uint64_t transfers_skipped = 0; // claims of fully overwritten rectangles
      uint64_t transfers_cleared = 0; // transfers of uniform tiles done as clears
      uint64_t resources_created = 0; // committed resources created (kernel calls) since the last stats line

      RenderTarget *edram_owner[2048] = {};
      // Per tile and part (0 = color / depth, 1 = stencil): another render
      // target whose resource still holds exactly what the owner has there
      // (the owner took it from it and has not written it since), so taking
      // the tile back needs no transfer. Only between surfaces of one format
      // and scale, where a transfer there and back is lossless.
      RenderTarget *edram_mirror[2048][2] = {};
      uint64_t transfers_mirrored = 0; // tile parts taken back from an unchanged mirror
      uint32_t next_rt_id = 1;
      ComPtr<ID3D12RootSignature> transfer_root;
      std::vector<uint8_t> transfer_vs, transfer_ps[12];
      std::unordered_map<uint32_t, ComPtr<ID3D12PipelineState>> transfer_pipelines;
      uint64_t transfers = 0;
      uint64_t writebacks = 0;

      // Frame capture: textures read back at the end of the traced frame.
      struct Capture
      {
        ComPtr<ID3D12Resource> buffer;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
        DXGI_FORMAT format;
        std::string name;
        bool red_blue_swapped = false;
      };
      std::vector<Capture> captures;
      // Pixel probe of the captured frame ("probe X Y" in capture.trigger):
      // render target 0 at guest pixel (X, Y) after every draw.
      struct ProbeEntry
      {
        uint64_t draw, vs, ps;
        uint32_t edram_base, edram_format;
        DXGI_FORMAT format;
        uint32_t offset;
      };
      int32_t probe_x = -1, probe_y = -1;
      ComPtr<ID3D12Resource> probe_buffer;
      std::vector<ProbeEntry> probes;

      // Guest physical memory write tracking (runtime write watches): the
      // epoch of the last CPU write per 4 KB page, and which pages of the GPU
      // mirror are current.
      std::unique_ptr<std::atomic<uint32_t>[]> page_epoch;
      std::unique_ptr<std::atomic<uint64_t>[]> mirror_valid;
      // Pages that are (or were) resolve destinations, and how often a write
      // elsewhere in their 256 KB block did not mark them as written.
      std::unique_ptr<std::atomic<uint64_t>[]> resolve_pages;
      std::atomic<uint64_t> resolve_pages_spared{0};
      uint64_t resolved_dropped = 0;
      std::atomic<uint32_t> write_epoch{1};
      void *invalidation_handle = nullptr;

      bool null_table_ready = false;
      uint32_t present_address = 0;
      bool frontbuffer_miss_logged = false;
      uint64_t draws = 0, draws_skipped = 0, draws_pending = 0;
      uint64_t flushes = 0, texture_uploads = 0, texture_upload_bytes = 0;
      uint64_t texture_binds = 0, resolved_binds = 0, null_binds = 0;
      // Accumulated over the stats interval.
      std::chrono::steady_clock::time_point last_stats = std::chrono::steady_clock::now();
      uint64_t stats_frame = 0, pso_created = 0;
      uint64_t time_pso_ns = 0, time_hash_ns = 0, time_upload_ns = 0;
      // This frame's stalls of the GPU thread (logged as a hitch when long).
      uint64_t frame_pso_ns = 0, frame_shader_ns = 0, frame_upload_ns = 0;
      uint32_t frame_pso_new = 0, frame_shader_slow = 0, frame_pso_queued = 0;
      // Of the uploads: converting guest data, waits for a full upload ring, creating resources; textures, MB.
      uint64_t frame_convert_ns = 0, frame_ring_wait_ns = 0, frame_create_ns = 0;
      uint32_t frame_uploads = 0, frame_ring_waits = 0;
      uint64_t frame_upload_bytes = 0;
      // And its waits for the GPU, and the longest GPU frame that finished meanwhile.
      uint64_t frame_fence_ns = 0, frame_rt_ns = 0, frame_internal_pso_ns = 0;
      double frame_gpu_max_ms = 0;
      std::chrono::steady_clock::time_point last_present;
      uint64_t frame_phase_tsc[10] = {};
      uint64_t phase_tsc[10] = {}; // TSC ticks (NsPerTsc)
      uint64_t time_fence_ns = 0;
      std::atomic<uint64_t> time_present_ns = 0;
    };

    State g;

    // ------------------------------------------------------------ Resolution scale

    // Scales are in quarters (`scale4`): at any of them an EDRAM tile is a
    // whole number of host pixels. At a fractional scale guest pixels are not
    // all as many host pixels wide (at 1.5x: one, two, one, two...): a host
    // pixel belongs to the guest pixel its centre is in, which is what the
    // rasterizer covers of a guest rectangle stretched over the host surface.

    // Guest pixel edge -> host pixel edge (the first host pixel at or after it).
    LONG ScaleEdge(LONG v, uint32_t scale4)
    {
      return (v * LONG(scale4) + 1) >> 2;
    }

    // Guest-space rectangle -> host pixels of a surface of that scale.
    D3D12_RECT ScaleRect(const D3D12_RECT &r, uint32_t scale4)
    {
      return {ScaleEdge(r.left, scale4), ScaleEdge(r.top, scale4), ScaleEdge(r.right, scale4),
              ScaleEdge(r.bottom, scale4)};
    }

    // Host size of a surface `size` guest pixels long.
    uint32_t ScaleSize(uint32_t size, uint32_t scale4)
    {
      return (size * scale4 + 3) / 4;
    }

    // The host pixel of guest pixel `v` nearest to its centre.
    uint32_t CenterPixel(uint32_t v, uint32_t scale4)
    {
      return ((2 * v + 1) * scale4 - 1) >> 3;
    }

    // Small render targets (downsampled copies, blur, bloom, DOF) are emulated
    // at guest resolution: their draws sample resolved textures through
    // guest-sized copies, and what is resolved from them is sampled that way
    // everywhere. Their passes step through the source in guest texels
    // (bilinear taps between texels, point samples on texel edges), so at a
    // scaled resolution neighbouring host pixels would take different texels:
    // the striped pause/DOF blur. A 4x surface is half as wide as the 1x view
    // of the same EDRAM (D3D clears a surface through its 4x alias): both are
    // of one kind.
    bool SmallTarget(uint32_t pitch, uint32_t samples)
    {
      return g.scale4 > 4 && pitch * (samples >= 4 ? 2u : 1u) <= g.small_width;
    }

    // Scale of the render targets of a surface. Small ones take a whole scale:
    // each of their guest pixels must be made of the same host pixels (their
    // passes reduce the picture down to the 1x1 luminance the CPU reads).
    uint32_t SurfaceScale4(uint32_t pitch, uint32_t samples)
    {
      // MP resolves 800x800 depth cascades into a 3200x800 atlas. Keep
      // point-sampled silhouette edges independent of scene resolution.
      if (pitch == 800 && samples == 1 && ao2::mp::IsVersus())
        return std::max(g.scale4, 12u);
      return SmallTarget(pitch, samples) ? g.small_scale4 : g.scale4;
    }

    // Presents on a thread of its own: DXGI's Present costs ~0.5 ms of CPU
    // per frame (more when it throttles), which the command thread would
    // otherwise spend before it gets to the next frame's commands. One present
    // is in flight at most; the command thread waits for it before it touches
    // the swap chain again (back buffer index, resize).
    class Presenter
    {
    public:
      void Submit(IDXGISwapChain3 *swapchain, UINT flags)
      {
        std::unique_lock lock(mutex_);
        if (!thread_.joinable())
        {
          thread_ = std::thread([this] { Run(); });
          SetThreadDescription(thread_.native_handle(), L"Native GPU present");
          SetThreadPriority(thread_.native_handle(), THREAD_PRIORITY_ABOVE_NORMAL);
        }
        swapchain_ = swapchain;
        flags_ = flags;
        pending_ = true;
        wake_.notify_one();
      }

      // Waits until the submitted present has been issued; returns its result.
      HRESULT Wait()
      {
        std::unique_lock lock(mutex_);
        done_.wait(lock, [this] { return !pending_; });
        return result_;
      }

    private:
      void Run()
      {
        std::unique_lock lock(mutex_);
        for (;;)
        {
          wake_.wait(lock, [this] { return pending_; });
          IDXGISwapChain3 *swapchain = swapchain_;
          UINT flags = flags_;
          lock.unlock();
          Pace();
          auto start = std::chrono::steady_clock::now();
          // ao2_vsync: on the refresh (tearing is not allowed with it).
          bool vsync = REXCVAR_GET(ao2_vsync);
          HRESULT hr = swapchain->Present(vsync ? 1 : 0, vsync ? (flags & ~DXGI_PRESENT_ALLOW_TEARING) : flags);
          ao2::perf::OnPresent();
          g.time_present_ns += uint64_t(
              std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
          lock.lock();
          result_ = hr;
          pending_ = false;
          done_.notify_all();
        }
      }

      // Frame pacing. The frame limiter evens out the starts of the game
      // thread's frames, but not how long each takes to get here: with
      // ao2_decouple a simulation step's frame comes milliseconds later
      // than a render-only one, so at twice the simulation rate the present
      // intervals took turns being short and long. Frames are presented on
      // a grid of slots one frame time apart; one that is early waits for
      // its slot.
      //
      // The grid is kept a margin after the latest frames' arrivals: a
      // simulation step's frame whose world tick or drawing takes a few
      // milliseconds longer than usual still makes its slot (held only from
      // the last present, each such frame was a visible spike). A late frame
      // is presented at once, and the grid moves on from it with a margin
      // that much wider; the margin shrinks again while it is not needed,
      // and the grid follows the arrivals both ways (the limiter's frames
      // are a little longer than the frame time).
      void Pace()
      {
        using clock = std::chrono::steady_clock;
        using ms_d = std::chrono::duration<double, std::milli>;
        if (REXCVAR_GET(ao2_native_gpu_frame_pacing) && REXCVAR_GET(ao2_fps_unlock))
        {
          const double period = 1000.0 / FpsTarget();
          const double max_margin = double(REXCVAR_GET(ao2_native_gpu_pacing_margin_us)) / 1000.0;
          auto arrival = clock::now();
          double slack = ms_d(next_slot_ - arrival).count();
          if (next_slot_.time_since_epoch().count() == 0 || slack < -4.0 * period || slack > 2.0 * period)
          {
            // First frame, or after a load or a hitch: a new grid.
            next_slot_ = arrival;
            slack = 0.0;
            margin_ = std::min(kMinMarginMs, max_margin);
            window_start_ = arrival;
            window_min_slack_ = 1e9;
          }
          else if (slack < 0.0)
          {
            // Late: presented now, the grid moves to it and keeps a wider margin.
            next_slot_ = arrival;
            margin_ = std::min(margin_ - slack, max_margin);
          }
          else
          {
            SleepUntil(next_slot_);
          }
          window_min_slack_ = std::min(window_min_slack_, std::max(slack, 0.0));
          if (ms_d(arrival - window_start_).count() >= kWindowMs)
          {
            // The grid moves when the margin is thinner or wider than wanted,
            // a little at a time (a jump later would itself be a long frame);
            // the margin shrinks slowly.
            double error = window_min_slack_ - margin_;
            next_slot_ -=
                std::chrono::duration_cast<clock::duration>(ms_d(std::clamp(error, -kLaterStepMs, kEarlierStepMs)));
            margin_ = std::max(std::min(kMinMarginMs, max_margin), margin_ - kMarginDecayMs);
            window_start_ = arrival;
            window_min_slack_ = 1e9;
          }
          next_slot_ += std::chrono::duration_cast<clock::duration>(ms_d(period));
        }
        auto now = clock::now();
        // Include stalls in the tail statistics even if the pacing
        // diagnostics below exclude them as level transitions.
        double ms = std::chrono::duration<double, std::milli>(now - last_present_).count();
        if (last_present_ != clock::time_point{})
        {
          intervals_[interval_count_++] = ms;
          if (interval_count_ == intervals_.size())
          {
            std::sort(intervals_.begin(), intervals_.end());
            const auto on_time = std::upper_bound(intervals_.begin(), intervals_.end(), 1000.0 / 150.0);
            NativeLog("%s present ms (600): p50 %.2f p95 %.2f p99 %.2f max %.2f | within 150 FPS budget %u/600\n",
                      ao2::mp::IsVersus() ? "MP" : "Campaign", intervals_[299], intervals_[569], intervals_[593], intervals_.back(),
                      unsigned(on_time - intervals_.begin()));
            interval_count_ = 0;
          }
        }
        if (ms < 100.0)
        {
          ++paced_;
          interval_sum_ += ms;
          interval_sq_ += ms * ms;
          interval_max_ = std::max(interval_max_, ms);
          step_sum_ += std::abs(ms - last_interval_);
          last_interval_ = ms;
          if (paced_ == 600)
          {
            double mean = interval_sum_ / paced_;
            NativeLog("present intervals: avg %.2f ms (%.1f FPS), deviation %.2f, frame to frame %.2f, max %.1f\n",
                      mean, 1000.0 / mean, std::sqrt(std::max(interval_sq_ / paced_ - mean * mean, 0.0)),
                      step_sum_ / paced_, interval_max_);
            paced_ = 0;
            interval_sum_ = interval_sq_ = interval_max_ = step_sum_ = 0.0;
          }
        }
        last_present_ = now;
      }

      uint32_t paced_ = 0;
      std::array<double, 600> intervals_{};
      size_t interval_count_ = 0;
      double interval_sum_ = 0.0, interval_sq_ = 0.0, interval_max_ = 0.0, step_sum_ = 0.0, last_interval_ = 0.0;

      // The timer wakes up to ~0.5 ms late: the rest is spun.
      void SleepUntil(std::chrono::steady_clock::time_point due)
      {
        using clock = std::chrono::steady_clock;
        if (!timer_)
        {
          timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        }
        const auto spin = std::chrono::microseconds(600);
        for (auto now = clock::now(); now < due; now = clock::now())
        {
          if (timer_ && due - now > spin)
          {
            LARGE_INTEGER wait;
            wait.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(due - now - spin).count() / 100;
            if (wait.QuadPart < 0 && SetWaitableTimer(timer_, &wait, 0, nullptr, nullptr, FALSE))
            {
              WaitForSingleObject(timer_, 100);
              continue;
            }
          }
          YieldProcessor();
        }
      }

      std::chrono::steady_clock::time_point last_present_;
      // The pacing grid (Pace).
      static constexpr double kMinMarginMs = 0.5;    // the margin it shrinks back to
      static constexpr double kWindowMs = 250.0;      // how often the grid and the margin are adjusted
      static constexpr double kEarlierStepMs = 0.05;  // at most this much earlier per window
      static constexpr double kLaterStepMs = 0.2;     // at most this much later per window
      static constexpr double kMarginDecayMs = 0.025; // the margin shrinks by this much per window
      std::chrono::steady_clock::time_point next_slot_, window_start_;
      double margin_ = kMinMarginMs, window_min_slack_ = 1e9;
      HANDLE timer_ = nullptr;
      std::mutex mutex_;
      std::condition_variable wake_, done_;
      std::thread thread_;
      IDXGISwapChain3 *swapchain_ = nullptr;
      UINT flags_ = 0;
      bool pending_ = false;
      HRESULT result_ = S_OK;
    };
    Presenter g_presenter;

    // Recent command list operations, dumped when Close() reports an
    // invalid call (which would otherwise remove the device on execution).
    struct Breadcrumb
    {
      const char *what;
      uint64_t a, b, c, d;
    };
    Breadcrumb g_crumbs[256];
    uint32_t g_crumb_next = 0;

    // Starts GPU time category `category` in the open command list.
    void GpuMark(uint8_t category)
    {
      Frame &f = g.frames[g.frame_index];
      if (!g.timestamp_heap || category == f.ts_last || f.ts_count + 2 > kTimestampsPerFrame)
      {
        return;
      }
      g.list->EndQuery(g.timestamp_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                       g.frame_index * kTimestampsPerFrame + f.ts_count);
      f.ts_category[f.ts_count++] = category;
      f.ts_last = category;
    }

    // Writes a timestamp now (keeping `category`); returns its index or UINT32_MAX.
    uint32_t GpuStamp(uint8_t category)
    {
      Frame &f = g.frames[g.frame_index];
      if (!g.timestamp_heap || f.ts_count + 2 > kTimestampsPerFrame)
      {
        return UINT32_MAX;
      }
      g.list->EndQuery(g.timestamp_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
                       g.frame_index * kTimestampsPerFrame + f.ts_count);
      f.ts_category[f.ts_count] = category;
      f.ts_last = category;
      return f.ts_count++;
    }

    void Crumb(const char *what, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0, uint64_t d = 0)
    {
      g_crumbs[g_crumb_next++ & 255] = {what, a, b, c, d};
    }

    // Closes the command list; on failure logs the recent operations and
    // returns false (the list must not be executed).
    bool CloseList();
    void WaitConversions();
    bool ConversionsPending();

    bool InitResolvePipelines();
    void StartPostPasses();
    bool InitTransferPipelines();
    void ApplyWritebacks(Frame &f);
    void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES &state, D3D12_RESOURCE_STATES to);
    void WaitIdle();

    // The runtime's memory lives as long as the process (asked for per texel
    // and per page in places).
    rex::memory::Memory *Mem()
    {
      static rex::memory::Memory *const mem = rex::Runtime::instance()->memory();
      return mem;
    }

    uint64_t Elapsed(std::chrono::steady_clock::time_point start)
    {
      return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start)
                          .count());
    }

    // Time spent in the phases of RendererDraw (stats line).
    const char *const kPhaseNames[10] = {"setup", "rt", "pso", "vertex", "tex", "smp", "tables", "edram", "const", "record"};
    // Nanoseconds per time stamp counter tick, measured once against the
    // steady clock. Draws time themselves with the TSC: a dozen
    // QueryPerformanceCounter calls per draw were ~5% of the GPU thread.
    double NsPerTsc()
    {
      static const double ns = [] {
        auto c0 = std::chrono::steady_clock::now();
        uint64_t t0 = __rdtsc();
        while (std::chrono::steady_clock::now() - c0 < std::chrono::milliseconds(5))
        {
        }
        uint64_t t1 = __rdtsc();
        auto c1 = std::chrono::steady_clock::now();
        return double(std::chrono::duration_cast<std::chrono::nanoseconds>(c1 - c0).count()) / double(t1 - t0);
      }();
      return ns;
    }

    uint64_t TscElapsedNs(uint64_t start)
    {
      return uint64_t(double(__rdtsc() - start) * NsPerTsc());
    }

    // Only every kPhaseSampling-th draw is timed (a TSC read per phase of
    // every draw took ~3% of the thread); the totals are scaled up. Counted
    // per timer, not by g.draws: skipped draws do not advance that.
    constexpr uint32_t kPhaseSampling = 8;
    uint32_t g_phase_timers = 0;

    struct CommandTimer
    {
      uint64_t &ticks;
      uint64_t start = g.measure_commands ? __rdtsc() : 0;
      ~CommandTimer()
      {
        if (start)
          ticks += __rdtsc() - start;
      }
    };

    struct PhaseTimer
    {
      bool sampled = ++g_phase_timers % kPhaseSampling == 0;
      bool on = sampled || g.measure_commands;
      uint64_t t = on ? __rdtsc() : 0;
      void Mark(uint32_t phase)
      {
        if (!on)
        {
          return;
        }
        uint64_t now = __rdtsc();
        if (sampled)
          g.phase_tsc[phase] += now - t;
        if (g.measure_commands)
          g.frame_phase_tsc[phase] += now - t;
        t = now;
      }
    };

    // Writes new debug layer messages (warnings and errors) to the log.
    void FlushDebugMessages()
    {
      if (!g.info_queue)
      {
        return;
      }
      uint64_t count = g.info_queue->GetNumStoredMessages();
      for (uint64_t i = 0; i < count && g.debug_messages_logged < 2000; ++i)
      {
        SIZE_T size = 0;
        g.info_queue->GetMessage(i, nullptr, &size);
        std::vector<uint8_t> buffer(size);
        auto *message = reinterpret_cast<D3D12_MESSAGE *>(buffer.data());
        if (SUCCEEDED(g.info_queue->GetMessage(i, message, &size)) &&
            message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING)
        {
          ++g.debug_messages_logged;
          NativeLog("D3D12 %s (frame %llu, draws %llu): %s\n",
                    message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR ? "ERROR" : "warning",
                    (unsigned long long)g.frame_number, (unsigned long long)g.draws, message->pDescription);
        }
      }
      g.info_queue->ClearStoredMessages();
    }

    // ------------------------------------------------------------ Frame trace

    // --ao2_native_gpu_capture_frame=N: every draw and resolve of frame N
    // goes to frame_trace.txt.
    FILE *g_trace = nullptr;
    bool g_trace_text_only = false; // a "frames N" trace: no render target or texture dumps

    void Trace(const char *format, ...)
    {
      if (!g_trace)
      {
        return;
      }
      va_list args;
      va_start(args, format);
      std::vfprintf(g_trace, format, args);
      va_end(args);
    }

    // ------------------------------------------------------------ Trace ring

    // --ao2_native_gpu_trace_ring=N: a short record of every draw and resolve
    // of the last N frames stays in memory, and the presented picture carries
    // the frame number (StampFrameNumber). A ring.dump file in the working
    // directory ("frames A B ...", stamped 20 bit numbers) writes those frames
    // to ring_dump/frame_<n>.txt (tools/blinkcatch.py).
    struct RingEntry
    {
      const char *what = nullptr; // nullptr: a draw that ran; else a skip reason or a resolve
      uint64_t vs = 0, ps = 0;
      uint32_t count = 0, prim = 0, mask = 0;
      uint32_t rt0 = 0, depth = 0, blend0 = 0, depthcontrol = 0; // targets: base | format << 16
      uint32_t vs_consts = 0, ps_consts = 0;                     // FNV-1a of the float constants the shader reads
      uint32_t tex[4] = {};                                      // pixel shader fetch bases; resolve: dest, rect
      uint32_t fetch[4][6] = {};                                 // their whole fetch constants
      // The resolve each of them is (none: serial 0): which resolve wrote it
      // last, how often, from depth or color, its size - a shadow sampled
      // from a stale or foreign resolve shows here.
      uint64_t res_serial[4] = {}, res_generation[4] = {};
      uint32_t res_size[4] = {}; // width | height << 16
      bool res_depth[4] = {};
      std::vector<std::pair<uint32_t, std::array<float, 4>>> vs_values, ps_values; // the float constants the shaders read
    };
    struct RingFrame
    {
      uint64_t number = UINT64_MAX;
      std::vector<RingEntry> entries;
    };
    std::vector<RingFrame> g_ring;
    RingFrame *g_ring_frame = nullptr; // the frame being recorded
    std::mutex g_ring_mutex;           // occlusion results come from the occlusion thread too

    uint32_t HashConstants(const RegisterFile &r, const CompiledShader *s, bool pixel)
    {
      if (!s)
      {
        return 0;
      }
      uint32_t h = 2166136261u;
      const auto &map = s->shader->constant_register_map();
      uint32_t base = r.v[pixel ? XE_GPU_REG_SQ_PS_CONST : XE_GPU_REG_SQ_VS_CONST] & 0x1FF;
      for (uint32_t c = 0; c < 256 && base + c < 512; ++c)
      {
        if (!(map.float_bitmap[c >> 6] & (uint64_t(1) << (c & 63))))
        {
          continue;
        }
        const uint8_t *v = reinterpret_cast<const uint8_t *>(&r.v[0x4000 + (base + c) * 4]);
        for (uint32_t i = 0; i < 16; ++i)
        {
          h = (h ^ v[i]) * 16777619u;
        }
      }
      return h;
    }

    void ReadConstants(const RegisterFile &r, const CompiledShader *s, bool pixel,
                       std::vector<std::pair<uint32_t, std::array<float, 4>>> &out)
    {
      if (!s)
      {
        return;
      }
      const auto &map = s->shader->constant_register_map();
      uint32_t base = r.v[pixel ? XE_GPU_REG_SQ_PS_CONST : XE_GPU_REG_SQ_VS_CONST] & 0x1FF;
      for (uint32_t c = 0; c < 256 && base + c < 512; ++c)
      {
        if (map.float_bitmap[c >> 6] & (uint64_t(1) << (c & 63)))
        {
          std::array<float, 4> v;
          std::memcpy(v.data(), &r.v[0x4000 + (base + c) * 4], sizeof(v));
          out.emplace_back(c, v);
        }
      }
    }

    void RingSkip(const char *reason, const DrawPacket &d, const Pm4Consumer &pm4)
    {
      if (!g_ring_frame)
      {
        return;
      }
      std::lock_guard lock(g_ring_mutex);
      RingEntry &e = g_ring_frame->entries.emplace_back();
      e.what = reason;
      e.vs = pm4.vertex_shader().hash;
      e.ps = pm4.pixel_shader().hash;
      e.count = d.index_count;
      e.prim = unsigned(d.prim_type);
    }

    void RingDraw(const RegisterFile &r, const DrawPacket &d, const CompiledShader *vs, const CompiledShader *ps)
    {
      if (!g_ring_frame)
      {
        return;
      }
      std::lock_guard lock(g_ring_mutex);
      RingEntry &e = g_ring_frame->entries.emplace_back();
      e.vs = vs ? vs->shader->ucode_data_hash() : 0;
      e.ps = ps ? ps->shader->ucode_data_hash() : 0;
      e.count = d.index_count;
      e.prim = unsigned(d.prim_type);
      e.mask = r.v[XE_GPU_REG_RB_COLOR_MASK] & 0xFFFF;
      auto ci = r.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[0]);
      auto di = r.Get<reg::RB_DEPTH_INFO>();
      e.rt0 = ci.color_base | (uint32_t(ci.color_format) << 16);
      e.depth = di.depth_base | (uint32_t(di.depth_format) << 16);
      e.blend0 = r.v[reg::RB_BLENDCONTROL::rt_register_indices[0]];
      e.depthcontrol = r.v[XE_GPU_REG_RB_DEPTHCONTROL];
      e.vs_consts = HashConstants(r, vs, false);
      e.ps_consts = HashConstants(r, ps, true);
      ReadConstants(r, vs, false, e.vs_values);
      ReadConstants(r, ps, true, e.ps_values);
      if (ps)
      {
        uint32_t n = 0, seen = 0;
        for (const auto &b : ps->shader->texture_bindings())
        {
          if (n == 4 || (seen & (1u << b.fetch_constant)))
          {
            continue;
          }
          seen |= 1u << b.fetch_constant;
          auto f = r.Get<xenos::xe_gpu_texture_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6);
          std::memcpy(e.fetch[n], &f, sizeof(e.fetch[n]));
          e.tex[n] = (f.base_address & 0x1FFFF) << 12;
          auto res = g.resolved.find(e.tex[n]);
          if (res != g.resolved.end() && res->second && res->second->resource)
          {
            e.res_serial[n] = res->second->serial;
            e.res_generation[n] = res->second->generation;
            e.res_size[n] = res->second->width | (res->second->height << 16);
            e.res_depth[n] = res->second->from_depth;
          }
          ++n;
        }
      }
    }

    void RingResolve(bool depth, uint32_t src, uint32_t format, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                     uint32_t dest, uint32_t command)
    {
      if (!g_ring_frame)
      {
        return;
      }
      std::lock_guard lock(g_ring_mutex);
      RingEntry &e = g_ring_frame->entries.emplace_back();
      e.what = depth ? "resolve depth" : "resolve color";
      e.rt0 = src | (format << 16);
      e.count = command;
      e.tex[0] = dest;
      e.tex[1] = uint32_t(x0) | (uint32_t(y0) << 16);
      e.tex[2] = uint32_t(x1) | (uint32_t(y1) << 16);
    }

    // An occlusion query's end (value: its draws, extra: those counted) or
    // the result written for it (value: samples, extra: 1 if not written
    // because the memory changed).
    void RingOcclusion(const char *what, uint32_t address, uint32_t value, uint32_t extra)
    {
      std::lock_guard lock(g_ring_mutex);
      if (!g_ring_frame)
      {
        return;
      }
      RingEntry &e = g_ring_frame->entries.emplace_back();
      e.what = what;
      e.tex[0] = address;
      e.count = value;
      e.prim = extra;
    }

    void WriteRingFrame(const RingFrame &f)
    {
      std::error_code ec;
      std::filesystem::create_directories("ring_dump", ec);
      char path[64];
      std::snprintf(path, sizeof(path), "ring_dump/frame_%llu.txt", (unsigned long long)f.number);
      FILE *out = std::fopen(path, "w");
      if (!out)
      {
        return;
      }
      std::fprintf(out, "frame %llu (stamp %llu): %zu entries\n", (unsigned long long)f.number,
                   (unsigned long long)(f.number & 0xFFFFF), f.entries.size());
      for (size_t i = 0; i < f.entries.size(); ++i)
      {
        const RingEntry &e = f.entries[i];
        if (e.what && std::strncmp(e.what, "resolve", 7) == 0)
        {
          std::fprintf(out, "%zu %s: src %u fmt %u rect %u,%u-%u,%u -> %08X cmd %u\n", i, e.what, e.rt0 & 0xFFFF,
                       e.rt0 >> 16, e.tex[1] & 0xFFFF, e.tex[1] >> 16, e.tex[2] & 0xFFFF, e.tex[2] >> 16, e.tex[0],
                       e.count);
        }
        else if (e.what && (std::strncmp(e.what, "occlusion", 9) == 0 || std::strncmp(e.what, "texture", 7) == 0))
        {
          std::fprintf(out, "%zu %s %08X: %u %u\n", i, e.what, e.tex[0], e.count, e.prim);
        }
        else if (e.what)
        {
          std::fprintf(out, "%zu skipped (%s): prim %u count %u vs %016llX ps %016llX\n", i, e.what, e.prim, e.count,
                       (unsigned long long)e.vs, (unsigned long long)e.ps);
        }
        else
        {
          std::fprintf(out,
                       "%zu draw: prim %u count %u vs %016llX ps %016llX | rt0 %u/%u mask %04X blend %08X depth %u/%u "
                       "dc %08X | consts vs %08X ps %08X | tex %08X %08X %08X %08X\n",
                       i, e.prim, e.count, (unsigned long long)e.vs, (unsigned long long)e.ps, e.rt0 & 0xFFFF,
                       e.rt0 >> 16, e.mask, e.blend0, e.depth & 0xFFFF, e.depth >> 16, e.depthcontrol, e.vs_consts,
                       e.ps_consts, e.tex[0], e.tex[1], e.tex[2], e.tex[3]);
          for (uint32_t t = 0; t < 4 && e.tex[t]; ++t)
          {
            std::fprintf(out, "    fetch t%u %u %u %u %u %u %u\n", t, e.fetch[t][0], e.fetch[t][1], e.fetch[t][2],
                         e.fetch[t][3], e.fetch[t][4], e.fetch[t][5]);
            if (e.res_serial[t])
            {
              std::fprintf(out, "    resolved t%u serial %llu generation %llu %s %ux%u\n", t,
                           (unsigned long long)e.res_serial[t], (unsigned long long)e.res_generation[t],
                           e.res_depth[t] ? "depth" : "color", e.res_size[t] & 0xFFFF, e.res_size[t] >> 16);
            }
          }
          for (const auto &[c, v] : e.vs_values)
          {
            std::fprintf(out, "    vs c%u %g %g %g %g\n", c, v[0], v[1], v[2], v[3]);
          }
          for (const auto &[c, v] : e.ps_values)
          {
            std::fprintf(out, "    ps c%u %g %g %g %g\n", c, v[0], v[1], v[2], v[3]);
          }
        }
      }
      std::fclose(out);
    }

    // At the start of a frame: its ring slot, and ring.dump requests.
    void UpdateRing()
    {
      int32_t size = REXCVAR_GET(ao2_native_gpu_trace_ring);
      if (size <= 0)
      {
        g_ring_frame = nullptr;
        return;
      }
      std::lock_guard lock(g_ring_mutex);
      if (g_ring.size() != size_t(size))
      {
        g_ring.assign(size_t(size), RingFrame{});
      }
      RingFrame &f = g_ring[g.frame_number % g_ring.size()];
      f.number = g.frame_number;
      f.entries.clear();
      g_ring_frame = &f;
      if (g.frame_number % 8)
      {
        return;
      }
      FILE *in = std::fopen("ring.dump", "r");
      if (!in)
      {
        return;
      }
      std::vector<uint32_t> wanted;
      // "frames A B ..." lines, possibly several (blinkcatch.py and the
      // occlusion zero diagnostics both append): every number counts.
      char word[32];
      while (std::fscanf(in, " %31s", word) == 1)
      {
        char *end = nullptr;
        unsigned long n = std::strtoul(word, &end, 10);
        if (end != word && !*end)
        {
          wanted.push_back(uint32_t(n & 0xFFFFF));
        }
      }
      std::fclose(in);
      std::remove("ring.dump");
      size_t written = 0;
      for (uint32_t w : wanted)
      {
        for (const RingFrame &r : g_ring)
        {
          if (&r != &f && r.number != UINT64_MAX && (r.number & 0xFFFFF) == w)
          {
            WriteRingFrame(r);
            ++written;
          }
        }
      }
      NativeLog("trace ring: %zu frames asked for, %zu written to ring_dump\n", wanted.size(), written);
    }

    // The frame number on the presented picture: 20 bits and a 4 bit
    // checksum (sum of the nibbles), most significant first, one block each
    // (white = 1) in a row at the top right with a block wide margin at the
    // right. A block is 1/80 of the window wide and 2/80 high.
    void StampFrameNumber(D3D12_CPU_DESCRIPTOR_HANDLE rtv)
    {
      uint32_t number = uint32_t(g.frame_number & 0xFFFFF);
      uint32_t sum = (number + (number >> 4) + (number >> 8) + (number >> 12) + (number >> 16)) & 0xF;
      uint32_t bits = (number << 4) | sum;
      float w = float(g.swapchain_width) / 80.0f;
      auto x = [&](int i) { return LONG(std::lround(float(g.swapchain_width) - float(25 - i) * w)); };
      D3D12_RECT strip = {x(-1), 0, x(25), LONG(std::lround(w * 2.5f))};
      float black[4] = {0, 0, 0, 1}, white[4] = {1, 1, 1, 1};
      g.list->ClearRenderTargetView(rtv, black, 1, &strip);
      D3D12_RECT ones[24];
      UINT count = 0;
      for (int i = 0; i < 24; ++i)
      {
        if (bits & (1u << (23 - i)))
        {
          ones[count++] = {x(i), 0, x(i + 1), LONG(std::lround(w * 2.0f))};
        }
      }
      if (count)
      {
        g.list->ClearRenderTargetView(rtv, white, count, ones);
      }
    }

    void UpdateTraceFrame()
    {
      UpdateRing();
      int32_t capture = REXCVAR_GET(ao2_native_gpu_capture_frame);
      // "frames N" in capture.trigger: N frames in a row, each to
      // frame_trace_<frame>.txt (for a glitch seen in one frame of many).
      static uint32_t frames_left = 0;
      if (g_trace)
      {
        std::fclose(g_trace);
        g_trace = nullptr;
        NativeLog("frame %llu traced\n", (unsigned long long)g.frame_number - 1);
      }
      auto trace_numbered = [] {
        char name[64];
        std::snprintf(name, sizeof(name), "frame_trace_%llu.txt", (unsigned long long)g.frame_number);
        g_trace = std::fopen(name, "w");
        Trace("frame %llu\n", (unsigned long long)g.frame_number);
      };
      g_trace_text_only = frames_left > 0;
      if (frames_left > 0)
      {
        --frames_left;
        trace_numbered();
        return;
      }
      // Also on demand: create capture.trigger in the working directory.
      bool triggered = false;
      uint32_t frames = 1;
      if (g.frame_number % 30 == 0)
      {
        std::error_code ec;
        if (std::filesystem::exists("capture.trigger", ec))
        {
          // Optional "probe X Y": a pixel of render target 0 after every draw.
          g.probe_x = g.probe_y = -1;
          if (FILE *f = std::fopen("capture.trigger", "r"))
          {
            int x, y;
            unsigned n;
            if (std::fscanf(f, " probe %d %d", &x, &y) == 2)
            {
              g.probe_x = x;
              g.probe_y = y;
            }
            else if (std::fscanf(f, " frames %u", &n) == 1 && n > 1)
            {
              frames = std::min(n, 600u);
            }
            std::fclose(f);
          }
        }
        triggered = std::filesystem::remove("capture.trigger", ec);
      }
      if ((capture > 0 && g.frame_number == uint64_t(capture)) || triggered)
      {
        g.capture_index = 0;
        g.traced_textures.clear();
        std::error_code ec;
        std::filesystem::remove_all("capture", ec);
        if (frames > 1)
        {
          // Text only: the render target dumps of every frame were gigabytes.
          frames_left = frames - 1;
          g_trace_text_only = true;
          trace_numbered();
          return;
        }
        g_trace = std::fopen("frame_trace.txt", "w");
        Trace("frame %llu\n", (unsigned long long)g.frame_number);
      }
    }

    // Queues a read back of `resource` (subresource 0) for the frame capture.
    // --ao2_native_gpu_skip_shaders: comma separated "vsXXXXXXXX"/"psXXXXXXXX"
    // (first 8 hex digits of the shader hash); such draws are not executed.
    bool SkipDrawForDebug(uint64_t vs_hash, uint64_t ps_hash)
    {
      static std::string parsed;
      static std::unordered_set<uint64_t> vs_set, ps_set;
      const std::string &list = REXCVAR_GET(ao2_native_gpu_skip_shaders);
      if (list.empty())
      {
        return false;
      }
      if (list != parsed)
      {
        parsed = list;
        vs_set.clear();
        ps_set.clear();
        for (const char *p = list.c_str(); *p;)
        {
          bool vs = p[0] == 'v' && p[1] == 's', ps = p[0] == 'p' && p[1] == 's';
          char *end = nullptr;
          unsigned long long n = (vs || ps) ? std::strtoull(p + 2, &end, 16) : 0;
          if (!(vs || ps) || end == p + 2)
          {
            ++p;
            continue;
          }
          (vs ? vs_set : ps_set).insert(n);
          p = end;
        }
      }
      return vs_set.count(vs_hash >> 32) != 0 || (ps_hash && ps_set.count(ps_hash >> 32) != 0);
    }

    // --ao2_native_gpu_capture_after_draws: comma separated draw numbers, or
    // "vsXXXXXXXX" (the first 8 hex digits of a vertex shader hash).
    bool CaptureDrawRequested(uint64_t draw, uint64_t vs_hash)
    {
      static std::string parsed;
      static std::unordered_set<uint64_t> draws, shaders;
      const std::string &list = REXCVAR_GET(ao2_native_gpu_capture_after_draws);
      if (list.empty())
      {
        return false;
      }
      if (list != parsed)
      {
        parsed = list;
        draws.clear();
        shaders.clear();
        for (const char *p = list.c_str(); *p;)
        {
          bool shader = p[0] == 'v' && p[1] == 's';
          char *end = nullptr;
          unsigned long long n = std::strtoull(shader ? p + 2 : p, &end, shader ? 16 : 10);
          if (end == (shader ? p + 2 : p))
          {
            ++p;
            continue;
          }
          (shader ? shaders : draws).insert(n);
          p = end;
        }
      }
      return draws.count(draw) != 0 || shaders.count(vs_hash >> 32) != 0;
    }

    // `subresource` 1 of a depth/stencil target is its stencil plane.
    void CaptureTexture(ID3D12Resource *resource, D3D12_RESOURCE_STATES &state, DXGI_FORMAT format,
                        const std::string &name, UINT subresource = 0)
    {
      if (!g_trace || g_trace_text_only)
      {
        return;
      }
      D3D12_RESOURCE_DESC rd = resource->GetDesc();
      if (rd.SampleDesc.Count > 1)
      {
        return; // multisampled: not copyable to a buffer
      }
      State::Capture c;
      UINT64 total = 0;
      g.device->GetCopyableFootprints(&rd, subresource, 1, 0, &c.footprint, nullptr, nullptr, &total);
      D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
      D3D12_RESOURCE_DESC bd = {};
      bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      // Whole padded rows (the copyable size leaves the last row unpadded; the
      // read back maps RowPitch x Height).
      bd.Width = std::max<UINT64>(total, UINT64(c.footprint.Footprint.RowPitch) * c.footprint.Footprint.Height *
                                            c.footprint.Footprint.Depth);
      bd.Height = 1;
      bd.DepthOrArraySize = 1;
      bd.MipLevels = 1;
      bd.SampleDesc.Count = 1;
      bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      HRESULT hr = g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                     nullptr, IID_PPV_ARGS(&c.buffer));
      if (FAILED(hr))
      {
        NativeLog("capture %s skipped: readback buffer of %llu bytes failed (0x%08X)\n", name.c_str(),
                  (unsigned long long)total, unsigned(hr));
        return;
      }
      Transition(resource, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      D3D12_TEXTURE_COPY_LOCATION dst = {c.buffer.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
      dst.PlacedFootprint = c.footprint;
      D3D12_TEXTURE_COPY_LOCATION src = {resource, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
      src.SubresourceIndex = subresource;
      GpuMark(kGpuCopy);
      Crumb("capture copy", uint64_t(resource), format);
      g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
      c.format = format;
      c.name = name;
      g.captures.push_back(std::move(c));
    }

    constexpr uint32_t kProbeStride = 256, kMaxProbes = 4096;

    // Copies the probed pixel of `rt` after draw `draw` (frame capture only).
    void ProbePixel(RenderTarget &rt, uint64_t draw, uint64_t vs, uint64_t ps)
    {
      if (!g_trace || g.probe_x < 0 || rt.samples > 1 || g.probes.size() >= kMaxProbes ||
          uint32_t(g.probe_x) >= rt.width || uint32_t(g.probe_y) >= rt.height)
      {
        return;
      }
      if (!g.probe_buffer)
      {
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = uint64_t(kProbeStride) * kMaxProbes;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                     nullptr, IID_PPV_ARGS(&g.probe_buffer))))
        {
          g.probe_x = -1;
          return;
        }
      }
      uint32_t offset = uint32_t(g.probes.size()) * kProbeStride;
      D3D12_TEXTURE_COPY_LOCATION dst = {g.probe_buffer.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
      dst.PlacedFootprint.Offset = offset;
      dst.PlacedFootprint.Footprint = {rt.format, 1, 1, 1, kProbeStride};
      D3D12_TEXTURE_COPY_LOCATION src = {rt.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
      UINT x = CenterPixel(uint32_t(g.probe_x), rt.scale4), y = CenterPixel(uint32_t(g.probe_y), rt.scale4);
      D3D12_BOX box = {x, y, 0, x + 1, y + 1, 1};
      Transition(rt.resource.Get(), rt.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
      g.probes.push_back({draw, vs, ps, rt.edram_base, rt.edram_format, rt.format, offset});
    }

    void WriteProbes()
    {
      if (g.probes.empty() || !g.probe_buffer)
      {
        g.probes.clear();
        return;
      }
      void *data = nullptr;
      D3D12_RANGE range = {0, SIZE_T(g.probes.size()) * kProbeStride};
      if (SUCCEEDED(g.probe_buffer->Map(0, &range, &data)))
      {
        std::error_code ec;
        std::filesystem::create_directories("capture", ec);
        if (FILE *f = std::fopen("capture/probe.txt", "w"))
        {
          std::fprintf(f, "pixel %d %d of render target 0 after each draw (raw bytes of the host format)\n",
                       g.probe_x, g.probe_y);
          for (const auto &e : g.probes)
          {
            const uint8_t *b = static_cast<const uint8_t *>(data) + e.offset;
            std::fprintf(f, "draw %llu vs %016llX ps %016llX rt %u fmt %u dxgi %u:", (unsigned long long)e.draw,
                         (unsigned long long)e.vs, (unsigned long long)e.ps, e.edram_base, e.edram_format,
                         unsigned(e.format));
            for (uint32_t i = 0; i < 16; ++i)
            {
              std::fprintf(f, " %02X", b[i]);
            }
            std::fprintf(f, "\n");
          }
          std::fclose(f);
        }
        g.probe_buffer->Unmap(0, nullptr);
      }
      g.probes.clear();
    }

    // Writes the read backs of the captured frame (after the GPU finished it).
    void WriteCaptures()
    {
      if (g.captures.empty() && g.probes.empty())
      {
        return;
      }
      WaitIdle();
      WriteProbes();
      std::error_code ec;
      std::filesystem::create_directories("capture", ec);
      FILE *index = std::fopen("capture/index.txt", "w");
      for (auto &c : g.captures)
      {
        void *data = nullptr;
        const UINT rows = c.footprint.Footprint.Height * c.footprint.Footprint.Depth;
        D3D12_RANGE range = {0, SIZE_T(c.footprint.Footprint.RowPitch) * rows};
        HRESULT hr = c.buffer->Map(0, &range, &data);
        if (FAILED(hr))
        {
          NativeLog("capture %s not written: Map failed (0x%08X)\n", c.name.c_str(), unsigned(hr));
          continue;
        }
        std::string path = "capture/" + c.name + ".raw";
        if (FILE *f = std::fopen(path.c_str(), "wb"))
        {
          std::fwrite(data, 1, range.End, f);
          std::fclose(f);
        }
        c.buffer->Unmap(0, nullptr);
        if (index)
        {
          // Volume captures store the slices consecutively in the raw image.
          std::fprintf(index, "%s %u %u %u %u %u\n", c.name.c_str(), c.footprint.Footprint.Width,
                       rows, c.footprint.Footprint.RowPitch, unsigned(c.format),
                       unsigned(c.red_blue_swapped));
        }
      }
      if (index)
      {
        std::fclose(index);
      }
      NativeLog("%zu textures captured to capture/\n", g.captures.size());
      g.captures.clear();
    }

    // A draw that is not executed (the traced frame lists it with the reason).
    void TraceSkippedDraw(const char *reason, const DrawPacket &d, const Pm4Consumer &pm4)
    {
      RingSkip(reason, d, pm4);
      if (g_trace)
      {
        Trace("skipped draw (%s): prim %u count %u%s, vertex shader of %u dwords\n", reason, unsigned(d.prim_type),
              d.index_count, d.indexed ? " indexed" : "", pm4.vertex_shader().dword_count);
      }
    }

    void TraceDraw(const RegisterFile &r, const DrawPacket &d, const CompiledShader *vs, const CompiledShader *ps)
    {
      RingDraw(r, d, vs, ps);
      if (!g_trace)
      {
        return;
      }
      auto surface = r.Get<reg::RB_SURFACE_INFO>();
      auto mode = r.Get<reg::RB_MODECONTROL>();
      auto dc = r.Get<reg::RB_DEPTHCONTROL>();
      auto di = r.Get<reg::RB_DEPTH_INFO>();
      Trace("draw %llu: prim %u count %u%s vs %016llX ps %016llX | pitch %u msaa %u mode %u mask %04X\n",
            (unsigned long long)g.draws, unsigned(d.prim_type), d.index_count, d.indexed ? " indexed" : "",
            vs ? (unsigned long long)vs->shader->ucode_data_hash() : 0ull,
            ps ? (unsigned long long)ps->shader->ucode_data_hash() : 0ull, surface.surface_pitch,
            unsigned(surface.msaa_samples), unsigned(mode.edram_mode), r.v[XE_GPU_REG_RB_COLOR_MASK] & 0xFFFF);
      Trace("    vertex index offset %u min %u max %u | mode cntl %08X | poly offset front %g/%g back %g/%g\n",
            r.v[XE_GPU_REG_VGT_INDX_OFFSET], r.v[XE_GPU_REG_VGT_MIN_VTX_INDX], r.v[XE_GPU_REG_VGT_MAX_VTX_INDX],
            r.v[XE_GPU_REG_PA_SU_SC_MODE_CNTL], r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE),
            r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET), r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_SCALE),
            r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_OFFSET));
      Trace("    vtx cntl %08X vte cntl %08X clip cntl %08X | vport scale %.9g %.9g offset %.9g %.9g\n",
            r.v[XE_GPU_REG_PA_SU_VTX_CNTL], r.v[XE_GPU_REG_PA_CL_VTE_CNTL], r.v[XE_GPU_REG_PA_CL_CLIP_CNTL],
            r.F(XE_GPU_REG_PA_CL_VPORT_XSCALE), r.F(XE_GPU_REG_PA_CL_VPORT_YSCALE),
            r.F(XE_GPU_REG_PA_CL_VPORT_XOFFSET), r.F(XE_GPU_REG_PA_CL_VPORT_YOFFSET));
      for (uint32_t i = 0; i < 4; ++i)
      {
        if (!((r.v[XE_GPU_REG_RB_COLOR_MASK] >> (i * 4)) & 0xF) || !ps ||
            !(ps->shader->writes_color_targets() & (1u << i)))
        {
          continue;
        }
        auto ci = r.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[i]);
        Trace("    rt%u base %u fmt %u exp_bias %d blend %08X\n", i, ci.color_base, unsigned(ci.color_format),
              int(ci.color_exp_bias), r.v[reg::RB_BLENDCONTROL::rt_register_indices[i]]);
      }
      Trace("    depth base %u fmt %u z %u write %u func %u stencil %u | alpha test %u ref %g | depthcontrol %08X "
            "stencilrefmask %08X\n",
            di.depth_base, unsigned(di.depth_format), dc.z_enable, dc.z_write_enable, unsigned(dc.zfunc),
            dc.stencil_enable, r.Get<reg::RB_COLORCONTROL>().alpha_test_enable, r.F(XE_GPU_REG_RB_ALPHA_REF),
            dc.value, r.v[XE_GPU_REG_RB_STENCILREFMASK]);
      for (const CompiledShader *s : {vs, ps})
      {
        if (!s)
        {
          continue;
        }
        uint32_t traced_fetches = 0;
        for (const auto &b : s->shader->texture_bindings())
        {
          if (traced_fetches & (1u << b.fetch_constant))
          {
            continue;
          }
          traced_fetches |= 1u << b.fetch_constant;
          auto f = r.Get<xenos::xe_gpu_texture_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6);
          bool resolved = g.resolved.count((f.base_address & 0x1FFFF) << 12) != 0;
          Trace("    %s tex%u fetch %u: base %08X fmt %u %ux%u dim %u tiled %u swz %03X signs %u%u%u%u exp %d "
                "filter %u/%u/%u clamp %u/%u%s\n",
                s == vs ? "vs" : "ps", unsigned(b.binding_index), b.fetch_constant, (f.base_address & 0x1FFFF) << 12,
                unsigned(f.format), f.size_2d.width + 1, f.size_2d.height + 1, unsigned(f.dimension), f.tiled,
                f.swizzle, unsigned(f.sign_x), unsigned(f.sign_y), unsigned(f.sign_z), unsigned(f.sign_w),
                int(f.exp_adjust), unsigned(f.mag_filter), unsigned(f.min_filter), unsigned(f.mip_filter),
                unsigned(f.clamp_x), unsigned(f.clamp_y), resolved ? " RESOLVED" : "");
        }
        // Float constants the shader reads (up to 48, without dynamic indexing).
        const auto &map = s->shader->constant_register_map();
        uint32_t base = (r.v[s == vs ? XE_GPU_REG_SQ_VS_CONST : XE_GPU_REG_SQ_PS_CONST] & 0x1FF);
        uint32_t traced = 0;
        for (uint32_t c = 0; c < 256 && traced < 48; ++c)
        {
          if (!(map.float_bitmap[c >> 6] & (uint64_t(1) << (c & 63))) || base + c >= 512)
          {
            continue;
          }
          const uint32_t *v = &r.v[0x4000 + (base + c) * 4];
          float x[4];
          std::memcpy(x, v, sizeof(x));
          Trace("    %s c%u = %g %g %g %g\n", s == vs ? "vs" : "ps", c, x[0], x[1], x[2], x[3]);
          ++traced;
        }
      }
    }

    // ------------------------------------------------------------ Guest write tracking

    constexpr uint32_t kPageShift = 12;
    constexpr uint32_t kPageCount = kPhysicalSize >> kPageShift;

    // Called by the runtime (with its global lock held, on the writing thread)
    // when the CPU writes to a watched page. Only atomics are touched here.
    std::pair<uint32_t, uint32_t> OnGuestWrite(void *, uint32_t start, uint32_t length, bool exact_range)
    {
      if (!length || start >= kPhysicalSize)
      {
        return {0, UINT32_MAX};
      }
      length = std::min(length, kPhysicalSize - start);
      uint32_t first = start >> kPageShift;
      uint32_t last = (start + length - 1) >> kPageShift;
      const uint32_t written_first = first, written_last = last;
      if (!exact_range)
      {
        // Unwatch (and treat as written) the whole aligned 256 KB block: far
        // fewer access violations for big writes, like in the SDK's SharedMemory.
        first &= ~63u;
        last |= 63u;
      }
      else
      {
        // Explicit invalidation, e.g. on release: forget the commit status too.
        ForgetGuestPhysicalCommitted(start, length);
      }
      uint32_t epoch = g.write_epoch.fetch_add(1, std::memory_order_relaxed) + 1;
      for (uint32_t page = first; page <= last; ++page)
      {
        // Pages of resolve destinations only count as written when the write
        // hit them: the block around a write elsewhere (e.g. a CPU buffer next
        // to the scene depth) must not discard what the GPU resolved there.
        if ((page < written_first || page > written_last) &&
            ((g.resolve_pages[page >> 6].load(std::memory_order_relaxed) >> (page & 63)) & 1))
        {
          g.resolve_pages_spared.fetch_add(1, std::memory_order_relaxed);
          continue;
        }
        g.page_epoch[page].store(epoch, std::memory_order_relaxed);
      }
      for (uint32_t block = first >> 6; block <= last >> 6; ++block)
      {
        uint64_t bits = UINT64_MAX;
        if (block == first >> 6)
        {
          bits &= ~((uint64_t(1) << (first & 63)) - 1);
        }
        if (block == last >> 6 && (last & 63) != 63)
        {
          bits &= (uint64_t(1) << ((last & 63) + 1)) - 1;
        }
        g.mirror_valid[block].fetch_and(~bits, std::memory_order_relaxed);
      }
      return {first << kPageShift, (last - first + 1) << kPageShift};
    }

    void InitWriteTracking()
    {
      g.page_epoch = std::make_unique<std::atomic<uint32_t>[]>(kPageCount);
      g.mirror_valid = std::make_unique<std::atomic<uint64_t>[]>(kPageCount / 64);
      g.resolve_pages = std::make_unique<std::atomic<uint64_t>[]>(kPageCount / 64);
      for (uint32_t i = 0; i < kPageCount; ++i)
      {
        g.page_epoch[i].store(0, std::memory_order_relaxed);
      }
      for (uint32_t i = 0; i < kPageCount / 64; ++i)
      {
        g.mirror_valid[i].store(0, std::memory_order_relaxed);
        g.resolve_pages[i].store(0, std::memory_order_relaxed);
      }
      g.invalidation_handle = Mem()->RegisterPhysicalMemoryInvalidationCallback(OnGuestWrite, nullptr);
    }

    void MarkResolvePages(uint32_t address, uint32_t size)
    {
      if (!size || address >= kPhysicalSize)
      {
        return;
      }
      uint32_t last = (address + std::min(size, kPhysicalSize - address) - 1) >> kPageShift;
      // Resolve pages accumulate until reset. Most frames repeat the same
      // ranges, so avoid an atomic read-modify-write for every 4 KiB page.
      const uint32_t first = address >> kPageShift;
      for (uint32_t word = first >> 6; word <= (last >> 6); ++word)
      {
        uint64_t mask = UINT64_MAX;
        if (word == (first >> 6))
          mask <<= first & 63;
        if (word == (last >> 6))
          mask &= UINT64_MAX >> (63 - (last & 63));
        auto &bits = g.resolve_pages[word];
        if ((bits.load(std::memory_order_relaxed) & mask) != mask)
          bits.fetch_or(mask, std::memory_order_relaxed);
      }
    }

    // Requests a callback on the next CPU write to the range.
    void WatchGuestRange(uint32_t address, uint32_t size)
    {
      if (size && address < kPhysicalSize)
      {
        Mem()->EnablePhysicalMemoryAccessCallbacks(address, std::min(size, kPhysicalSize - address), true, false);
      }
    }

    // True if the CPU wrote to the range after `epoch`.
    bool WrittenSince(uint32_t address, uint32_t size, uint32_t epoch)
    {
      if (!size || address >= kPhysicalSize)
      {
        return false;
      }
      uint32_t last = (address + std::min(size, kPhysicalSize - address) - 1) >> kPageShift;
      for (uint32_t page = address >> kPageShift; page <= last; ++page)
      {
        if (g.page_epoch[page].load(std::memory_order_relaxed) > epoch)
        {
          return true;
        }
      }
      return false;
    }

    bool MirrorPageValid(uint32_t page)
    {
      return (g.mirror_valid[page >> 6].load(std::memory_order_relaxed) >> (page & 63)) & 1;
    }

    void SetMirrorPagesValid(uint32_t first, uint32_t end)
    {
      for (uint32_t page = first; page < end; ++page)
      {
        g.mirror_valid[page >> 6].fetch_or(uint64_t(1) << (page & 63), std::memory_order_relaxed);
      }
    }


    // ------------------------------------------------------------ Helpers

    void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES &state, D3D12_RESOURCE_STATES to)
    {
      if (state == to)
      {
        return;
      }
      Crumb("barrier", uint64_t(resource), state, to);
      D3D12_RESOURCE_BARRIER b = {};
      b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
      b.Transition.pResource = resource;
      b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
      b.Transition.StateBefore = state;
      b.Transition.StateAfter = to;
      g.list->ResourceBarrier(1, &b);
      state = to;
    }

    Frame &CurrentFrame()
    {
      return g.frames[g.frame_index];
    }

    // Keeps `resource` alive until the frame being recorded has completed.
    void DeferRelease(ComPtr<ID3D12Resource> resource)
    {
      if (resource)
      {
        g.graveyard.emplace_back(g.fence_value + 1, std::move(resource));
      }
    }

    // Guest textures placed in heaps of their own (ao2_native_gpu_placed_textures).
    // CreateCommittedResource took ~0.4 ms a texture (the driver commits and
    // clears memory for each): a teleport that brought ~250 new textures
    // spent 75-90 ms of one frame creating them. Here a texture takes a block
    // of a 64 MB heap: the size rounded up to one of four classes an octave
    // (in 64 KB units, at most ~19% over), blocks of a class reused once the
    // GPU is done with their texture and nothing else holds it.
    constexpr uint64_t kTextureHeapSize = 64ull << 20;
    constexpr uint64_t kTextureBlock = 64ull << 10;
    struct TextureHeaps
    {
      struct Block
      {
        uint32_t heap = 0;
        uint64_t offset = 0, size = 0;
      };
      std::vector<ComPtr<ID3D12Heap>> heaps;
      uint64_t used = kTextureHeapSize; // of the last heap
      std::unordered_map<uint64_t, std::vector<Block>> free;   // by class size
      std::unordered_map<ID3D12Resource *, Block> placed;       // live placed textures
      uint64_t blocks_reused = 0, blocks_lost = 0, heap_bytes = 0;
    } g_texture_heaps;

    uint64_t TextureClassSize(uint64_t bytes)
    {
      uint64_t units = std::max<uint64_t>((bytes + kTextureBlock - 1) / kTextureBlock, 1);
      if (units > 4)
      {
        uint64_t step = (uint64_t(1) << (63 - std::countl_zero(units))) / 4;
        units = (units + step - 1) / step * step;
      }
      return units * kTextureBlock;
    }

    // A placed texture of `rd` in the texture heaps; null when it does not fit
    // one (the caller makes a committed one).
    ComPtr<ID3D12Resource> CreatePlacedTexture(const D3D12_RESOURCE_DESC &rd, D3D12_RESOURCE_STATES state)
    {
      TextureHeaps &h = g_texture_heaps;
      D3D12_RESOURCE_ALLOCATION_INFO info = g.device->GetResourceAllocationInfo(0, 1, &rd);
      if (info.SizeInBytes == UINT64_MAX || info.Alignment > kTextureBlock || info.SizeInBytes > kTextureHeapSize / 2)
      {
        return nullptr;
      }
      uint64_t size = TextureClassSize(info.SizeInBytes);
      TextureHeaps::Block block;
      auto &list = h.free[size];
      const bool reused = !list.empty();
      if (reused)
      {
        block = list.back();
        list.pop_back();
        ++h.blocks_reused;
      }
      else
      {
        if (h.used + size > kTextureHeapSize)
        {
          D3D12_HEAP_DESC hd = {};
          hd.SizeInBytes = kTextureHeapSize;
          hd.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
          hd.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
          hd.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES | D3D12_HEAP_FLAG_CREATE_NOT_ZEROED;
          ComPtr<ID3D12Heap> heap;
          if (FAILED(g.device->CreateHeap(&hd, IID_PPV_ARGS(&heap))))
          {
            return nullptr;
          }
          h.heaps.push_back(std::move(heap));
          h.used = 0;
          h.heap_bytes += kTextureHeapSize;
        }
        block = {uint32_t(h.heaps.size() - 1), h.used, size};
        h.used += size;
      }
      block.size = size;
      ComPtr<ID3D12Resource> res;
      if (FAILED(g.device->CreatePlacedResource(h.heaps[block.heap].Get(), block.offset, &rd, state, nullptr,
                                                IID_PPV_ARGS(&res))))
      {
        h.free[size].push_back(block);
        return nullptr;
      }
      h.placed[res.Get()] = block;
      if (reused)
      {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
        barrier.Aliasing.pResourceAfter = res.Get();
        g.list->ResourceBarrier(1, &barrier);
      }
      return res;
    }

    // A resource leaving the graveyard: its block back to its class when it
    // was a placed texture that nothing else holds now (else the block is
    // given up: something may still use the memory).
    void ReleasePlaced(ComPtr<ID3D12Resource> &res)
    {
      TextureHeaps &h = g_texture_heaps;
      auto it = h.placed.find(res.Get());
      if (it == h.placed.end())
      {
        return;
      }
      TextureHeaps::Block block = it->second;
      h.placed.erase(it);
      res->AddRef();
      bool alone = res->Release() == 1;
      res.Reset();
      if (alone)
      {
        h.free[block.size].push_back(block);
      }
      else
      {
        ++h.blocks_lost;
      }
    }

    void CollectGarbage()
    {
      uint64_t completed = g.fence->GetCompletedValue();
      std::erase_if(g.graveyard, [completed](auto &e) {
        if (e.first > completed)
        {
          return false;
        }
        if (!g_texture_heaps.placed.empty())
        {
          ReleasePlaced(e.second);
        }
        return true;
      });
    }

    // Waits for the fence to reach `value`, reporting long waits (GPU hangs).
    void WaitForFence(uint64_t value)
    {
      if (g.fence->GetCompletedValue() >= value)
      {
        return;
      }
      auto wait_start = std::chrono::steady_clock::now();
      struct AddTime
      {
        std::chrono::steady_clock::time_point start;
        ~AddTime()
        {
          uint64_t ns = Elapsed(start);
          g.time_fence_ns += ns;
          g.frame_fence_ns += ns;
        }
      } add_time{wait_start};
      g.fence->SetEventOnCompletion(value, g.fence_event);
      for (uint32_t seconds = 0; WaitForSingleObject(g.fence_event, 2000) == WAIT_TIMEOUT;)
      {
        seconds += 2;
        NativeLog("GPU wait for fence %llu: %us, completed %llu, device %08X\n",
                  (unsigned long long)value, seconds, (unsigned long long)g.fence->GetCompletedValue(),
                  unsigned(g.device->GetDeviceRemovedReason()));
        if (g.fence->GetCompletedValue() >= value)
        {
          break;
        }
      }
    }

    void WaitIdle()
    {
      ++g.fence_value;
      g.queue->Signal(g.fence.Get(), g.fence_value);
      WaitForFence(g.fence_value);
    }

    // Returns the GPU address of `size` bytes of upload memory filled from `data`.
    D3D12_GPU_VIRTUAL_ADDRESS Upload(const void *data, uint64_t size, uint64_t align = 256,
                                     void **mapped_out = nullptr)
    {
      Frame &f = CurrentFrame();
      uint64_t offset = (f.upload_offset + align - 1) & ~(align - 1);
      if (offset + size > kUploadSize)
      {
        return 0;
      }
      f.upload_offset = offset + size;
      if (data)
      {
        std::memcpy(f.upload_mapped + offset, data, size);
      }
      if (mapped_out)
      {
        *mapped_out = f.upload_mapped + offset;
      }
      return f.upload->GetGPUVirtualAddress() + offset;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE CpuView(uint32_t index)
    {
      D3D12_CPU_DESCRIPTOR_HANDLE h = g.cpu_view_heap->GetCPUDescriptorHandleForHeapStart();
      h.ptr += uint64_t(index) * g.view_size;
      return h;
    }

    std::vector<uint8_t> Compile(const char *source, const char *entry, const char *target)
    {
      ComPtr<ID3DBlob> code, errors;
      HRESULT hr = ShaderCompiler()(source, std::strlen(source), nullptr, nullptr, nullptr, entry, target,
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
      if (FAILED(hr))
      {
        NativeLog("internal shader %s failed: %s\n", entry,
                  errors ? static_cast<const char *>(errors->GetBufferPointer()) : "?");
        return {};
      }
      auto *p = static_cast<const uint8_t *>(code->GetBufferPointer());
      return std::vector<uint8_t>(p, p + code->GetBufferSize());
    }

    // ------------------------------------------------------------ Init

    bool InitSharedMemory()
    {
      ComPtr<ID3D12Device3> device3;
      if (FAILED(g.device.As(&device3)))
      {
        NativeLog("shared memory: ID3D12Device3 unavailable\n");
        return false;
      }
      std::wstring name = L"Local\\" + Mem()->file_name().wstring();
      HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name.c_str());
      if (!mapping)
      {
        NativeLog("shared memory: OpenFileMapping failed (%lu)\n", GetLastError());
        return false;
      }
      HRESULT hr = device3->OpenExistingHeapFromFileMapping(mapping, IID_PPV_ARGS(&g.shared_heap));
      CloseHandle(mapping);
      if (FAILED(hr))
      {
        NativeLog("shared memory: OpenExistingHeapFromFileMapping failed (0x%08X)\n", unsigned(hr));
        return false;
      }
      D3D12_HEAP_DESC hd = g.shared_heap->GetDesc();
      NativeLog("shared memory heap: size 0x%llX flags 0x%X\n", (unsigned long long)hd.SizeInBytes,
                unsigned(hd.Flags));
      D3D12_RESOURCE_DESC rd = {};
      rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      rd.Width = kPhysicalSize;
      rd.Height = 1;
      rd.DepthOrArraySize = 1;
      rd.MipLevels = 1;
      rd.SampleDesc.Count = 1;
      rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      for (D3D12_RESOURCE_FLAGS flags : {D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER, D3D12_RESOURCE_FLAG_NONE})
      {
        rd.Flags = flags;
        hr = g.device->CreatePlacedResource(g.shared_heap.Get(), kPhysicalFileOffset, &rd,
                                            D3D12_RESOURCE_STATE_COMMON, nullptr,
                                            IID_PPV_ARGS(&g.shared_memory));
        if (SUCCEEDED(hr))
        {
          NativeLog("shared memory buffer created (flags 0x%X)\n", unsigned(flags));
          return true;
        }
      }
      NativeLog("shared memory: CreatePlacedResource failed (0x%08X)\n", unsigned(hr));
      return false;
    }

    bool InitMirror()
    {
      D3D12_RESOURCE_DESC rd = {};
      rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      rd.Width = kPhysicalSize + (1u << 20); // slack for offsets past the end
      rd.Height = 1;
      rd.DepthOrArraySize = 1;
      rd.MipLevels = 1;
      rd.SampleDesc.Count = 1;
      rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
      g.mirror_state = D3D12_RESOURCE_STATE_COMMON;
      if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, g.mirror_state,
                                                   nullptr, IID_PPV_ARGS(&g.shared_memory))))
      {
        NativeLog("guest memory mirror creation failed\n");
        return false;
      }
      g.shared_memory_is_mirror = true;
      NativeLog("using a 512 MB GPU mirror of guest physical memory\n");
      return true;
    }

    // Copies the vertex buffer ranges fetched by `vs` into the mirror.
    // Makes the vertex buffers of `vs` (and the guest index buffer range
    // [index_address, +index_size) when indices are fetched by the shader)
    // current in the GPU mirror of guest memory.
    void UploadVertexRanges(const CompiledShader *vs, const RegisterFile &r, uint32_t index_address = 0,
                            uint32_t index_size = 0)
    {
      if (!g.shared_memory_is_mirror)
      {
        return;
      }
      // Pages already current in the mirror (and still watched) are skipped;
      // the rest is uploaded in runs of contiguous pages.
      bool copied = false;
      auto copy = [&](uint32_t address, uint32_t size) {
        void *dst = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS src = Upload(nullptr, size, 16, &dst);
        if (!src)
        {
          return false;
        }
        std::memcpy(dst, Mem()->TranslatePhysical(address), size);
        if (!copied)
        {
          Transition(g.shared_memory.Get(), g.mirror_state, D3D12_RESOURCE_STATE_COPY_DEST);
          copied = true;
        }
        g.list->CopyBufferRegion(g.shared_memory.Get(), address, CurrentFrame().upload.Get(),
                                 src - CurrentFrame().upload->GetGPUVirtualAddress(), size);
        g.mirror_bytes += size;
        return true;
      };
      const auto &bindings = vs->shader->vertex_bindings();
      for (size_t range = 0; range <= bindings.size(); ++range)
      {
        uint32_t address = index_address, size = index_size;
        if (range < bindings.size())
        {
          xenos::xe_gpu_vertex_fetch_t fetch;
          std::memcpy(&fetch, &r.v[0x4800 + bindings[range].fetch_constant * 2], sizeof(fetch));
          address = (fetch.address << 2) & 0x1FFFFFFF;
          size = fetch.size << 2;
        }
        if (!size || address + uint64_t(size) > kPhysicalSize)
        {
          continue;
        }
        uint32_t first = address >> kPageShift, end = ((address + size - 1) >> kPageShift) + 1;
        if (g_trace)
        {
          uint32_t valid = 0;
          for (uint32_t page = first; page < end; ++page)
          {
            valid += MirrorPageValid(page) ? 1 : 0;
          }
          char values[1024] = {};
          int n = 0;
          if (IsGuestPhysicalReadable(address, std::min(size, 96u)))
          {
            const uint8_t *p = Mem()->TranslatePhysical(address);
            for (uint32_t i = 0; i < std::min(size, 96u) / 4; ++i)
            {
              uint32_t be;
              std::memcpy(&be, p + i * 4, 4);
              uint32_t le = __builtin_bswap32(be);
              float fv;
              std::memcpy(&fv, &le, 4);
              n += std::snprintf(values + n, sizeof(values) - n, " %.8g", fv);
            }
          }
          Trace("    %s %08X size %u: %u/%u pages current in the mirror |%s\n",
                range < bindings.size() ? "vertices" : "indices", address, size, valid, end - first, values);
        }
        const bool always_upload = REXCVAR_GET(ao2_native_gpu_debug_upload_vertices);
        for (uint32_t page = first; page < end;)
        {
          if (MirrorPageValid(page) && !always_upload)
          {
            ++page;
            continue;
          }
          uint32_t run_end = page + 1;
          while (run_end < end && (always_upload || !MirrorPageValid(run_end)))
          {
            ++run_end;
          }
          uint32_t run_address = page << kPageShift, run_size = (run_end - page) << kPageShift;
          if (IsGuestPhysicalReadable(run_address, run_size))
          {
            // Watch first: a write during the copy invalidates the pages again.
            SetMirrorPagesValid(page, run_end);
            WatchGuestRange(run_address, run_size);
            if (!copy(run_address, run_size))
            {
              // Out of upload memory: retry on the next draw.
              for (uint32_t k = page; k < run_end; ++k)
              {
                g.mirror_valid[k >> 6].fetch_and(~(uint64_t(1) << (k & 63)), std::memory_order_relaxed);
              }
            }
          }
          else if (IsGuestPhysicalReadable(std::max(address, run_address), 1))
          {
            // Partially committed run: copy just the fetched bytes, untracked.
            uint32_t lo = std::max(address, run_address);
            uint32_t hi = std::min(address + size, run_address + run_size);
            if (IsGuestPhysicalReadable(lo, hi - lo))
            {
              copy(lo, hi - lo);
            }
          }
          page = run_end;
        }
      }
      Transition(g.shared_memory.Get(), g.mirror_state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    }

    bool InitRootSignature()
    {
      D3D12_DESCRIPTOR_RANGE ranges[4] = {};
      for (uint32_t i = 0; i < 4; ++i)
      {
        ranges[i].RangeType =
            (i & 1) ? D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER : D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[i].NumDescriptors = kMaxTextureBindings;
        ranges[i].BaseShaderRegister = 0;
      }
      D3D12_ROOT_PARAMETER p[kRootCount] = {};
      p[kRootVSConstants].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      p[kRootVSConstants].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
      p[kRootPSConstants].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      p[kRootPSConstants].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      p[kRootSystemConstants].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      p[kRootSystemConstants].Descriptor.ShaderRegister = 1;
      p[kRootSystemConstants].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
      p[kRootSharedMemory].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      p[kRootSharedMemory].Descriptor.RegisterSpace = 1;
      p[kRootSharedMemory].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
      const D3D12_SHADER_VISIBILITY vis[4] = {D3D12_SHADER_VISIBILITY_PIXEL, D3D12_SHADER_VISIBILITY_PIXEL,
                                              D3D12_SHADER_VISIBILITY_VERTEX, D3D12_SHADER_VISIBILITY_VERTEX};
      for (uint32_t i = 0; i < 4; ++i)
      {
        auto &t = p[kRootPSTextures + i];
        t.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        t.DescriptorTable.NumDescriptorRanges = 1;
        t.DescriptorTable.pDescriptorRanges = &ranges[i];
        t.ShaderVisibility = vis[i];
      }
      D3D12_ROOT_SIGNATURE_DESC desc = {};
      desc.NumParameters = kRootCount;
      desc.pParameters = p;
      ComPtr<ID3DBlob> blob, error;
      if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) ||
          FAILED(g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g.root_signature))))
      {
        NativeLog("root signature failed: %s\n",
                  error ? static_cast<const char *>(error->GetBufferPointer()) : "");
        return false;
      }

      // Blit: one table SRV, three root constants (uv scale, red/blue swap),
      // the gamma ramp, one static sampler.
      D3D12_DESCRIPTOR_RANGE br = {};
      br.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      br.NumDescriptors = 1;
      D3D12_ROOT_PARAMETER bp[3] = {};
      bp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      bp[0].DescriptorTable.NumDescriptorRanges = 1;
      bp[0].DescriptorTable.pDescriptorRanges = &br;
      bp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      bp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      bp[1].Constants.Num32BitValues = 10;
      bp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      // Gamma ramp (t1).
      bp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      bp[2].Descriptor.ShaderRegister = 1;
      bp[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_STATIC_SAMPLER_DESC ss = {};
      ss.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
      ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      ss.MaxLOD = D3D12_FLOAT32_MAX;
      D3D12_ROOT_SIGNATURE_DESC bd = {};
      bd.NumParameters = 3;
      bd.pParameters = bp;
      bd.NumStaticSamplers = 1;
      bd.pStaticSamplers = &ss;
      blob.Reset();
      if (FAILED(D3D12SerializeRootSignature(&bd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) ||
          FAILED(g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g.blit_root))))
      {
        return false;
      }
      auto vs = Compile(kBlitShader, "vs", "vs_5_1");
      auto ps = Compile(kBlitShader, "ps", "ps_5_1");
      D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
      pd.pRootSignature = g.blit_root.Get();
      pd.VS = {vs.data(), vs.size()};
      pd.PS = {ps.data(), ps.size()};
      pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      pd.SampleMask = UINT_MAX;
      pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      pd.NumRenderTargets = 1;
      pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
      pd.SampleDesc.Count = 1;
      if (FAILED(g.device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&g.blit_pso))))
      {
        NativeLog("blit pipeline failed\n");
        return false;
      }
      g.rect_gs = Compile(kRectGS, "main", "gs_5_1");
      return !g.rect_gs.empty();
    }

    bool Init()
    {
      g.initialized = true;
      // In steps of a quarter (see ScaleEdge); not a number -> 1.
      double scale = REXCVAR_GET(ao2_native_gpu_resolution_scale);
      g.scale4 = uint32_t(std::lround(std::clamp(scale >= 1.0 ? scale : 1.0, 1.0, 4.0) * 4.0));
      g.small_scale4 = (g.scale4 + 3) & ~3u;
      g.small_width = uint32_t(std::max(REXCVAR_GET(ao2_native_gpu_small_target_width), 0));
      NativeLog("resolution scale %.2f (render targets up to %u wide: %u)\n", double(g.scale4) * 0.25, g.small_width,
                g.small_scale4 / 4);
      if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&g.factory))))
      {
        return false;
      }
      if (REXCVAR_GET(ao2_native_gpu_debug_layer))
      {
        // Only valid before the device exists (the runtime creates none of its own).
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
        {
          debug->EnableDebugLayer();
          NativeLog("D3D12 debug layer enabled\n");
        }
        else
        {
          NativeLog("D3D12 debug layer unavailable (Graphics Tools not installed?)\n");
        }
      }
      ComPtr<IDXGIAdapter1> adapter;
      g.factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
      BOOL tearing = FALSE;
      g.tearing = SUCCEEDED(g.factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing,
                                                           sizeof(tearing))) &&
                  tearing;
      if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&g.device))))
      {
        NativeLog("D3D12CreateDevice failed\n");
        return false;
      }
      DXGI_ADAPTER_DESC1 ad = {};
      adapter->GetDesc1(&ad);
      char name[128] = {};
      WideCharToMultiByte(CP_UTF8, 0, ad.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
      // At 2.25x small targets already round up to 3x. Allow the
      // additional loading-time allocations only on larger adapters.
      if (ad.DedicatedVideoMemory >= (7ull << 30))
        g.target_prewarm_limit4 = 9;
      NativeLog("native renderer adapter: %s\n", name);
      LUID luid = g.device->GetAdapterLuid();
      ao2::perf::SetAdapter(luid.LowPart, luid.HighPart);

      if (REXCVAR_GET(ao2_native_gpu_debug_layer))
      {
        g.device.As(&g.info_queue);
      }

      D3D12_COMMAND_QUEUE_DESC qd = {};
      qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
      g.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&g.queue));
      g.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g.fence));
      g.fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

      D3D12_HEAP_PROPERTIES upload_heap = {D3D12_HEAP_TYPE_UPLOAD};
      D3D12_RESOURCE_DESC ud = {};
      ud.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      ud.Width = kUploadSize;
      ud.Height = 1;
      ud.DepthOrArraySize = 1;
      ud.MipLevels = 1;
      ud.SampleDesc.Count = 1;
      ud.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      for (auto &f : g.frames)
      {
        g.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.allocator));
        if (FAILED(g.device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &ud,
                                                     D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                     IID_PPV_ARGS(&f.upload))))
        {
          return false;
        }
        D3D12_RANGE none = {0, 0};
        f.upload->Map(0, &none, reinterpret_cast<void **>(&f.upload_mapped));
        D3D12_HEAP_PROPERTIES readback_heap = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC rbd = ud;
        rbd.Width = kReadbackSize;
        if (FAILED(g.device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &rbd,
                                                     D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                     IID_PPV_ARGS(&f.readback))))
        {
          return false;
        }
        D3D12_RANGE all = {0, SIZE_T(kReadbackSize)};
        f.readback->Map(0, &all, reinterpret_cast<void **>(&f.readback_mapped));
      }
      g.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g.frames[0].allocator.Get(),
                                  nullptr, IID_PPV_ARGS(&g.list));
      {
        // GPU time per category (stats line).
        D3D12_QUERY_HEAP_DESC qd = {D3D12_QUERY_HEAP_TYPE_TIMESTAMP, kTimestampsPerFrame * kFrameCount, 0};
        D3D12_RESOURCE_DESC tbd = ud;
        tbd.Width = uint64_t(kTimestampsPerFrame) * kFrameCount * 8;
        D3D12_HEAP_PROPERTIES readback_heap = {D3D12_HEAP_TYPE_READBACK};
        void *mapped = nullptr;
        D3D12_RANGE all = {0, SIZE_T(tbd.Width)};
        if (SUCCEEDED(g.queue->GetTimestampFrequency(&g.timestamp_frequency)) &&
            SUCCEEDED(g.device->CreateQueryHeap(&qd, IID_PPV_ARGS(&g.timestamp_heap))) &&
            SUCCEEDED(g.device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &tbd,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&g.timestamp_readback))) &&
            SUCCEEDED(g.timestamp_readback->Map(0, &all, &mapped)))
        {
          g.timestamps = static_cast<const uint64_t *>(mapped);
        }
        else
        {
          g.timestamp_heap.Reset();
        }
      }
      {
        // Guest occlusion queries.
        D3D12_QUERY_HEAP_DESC qd = {D3D12_QUERY_HEAP_TYPE_OCCLUSION, kOcclusionPerFrame * kFrameCount, 0};
        D3D12_RESOURCE_DESC obd = ud;
        obd.Width = uint64_t(kOcclusionPerFrame) * kFrameCount * 8;
        D3D12_HEAP_PROPERTIES readback_heap = {D3D12_HEAP_TYPE_READBACK};
        void *mapped = nullptr;
        D3D12_RANGE all = {0, SIZE_T(obd.Width)};
        if (SUCCEEDED(g.device->CreateQueryHeap(&qd, IID_PPV_ARGS(&g.occlusion_heap))) &&
            SUCCEEDED(g.device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &obd,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&g.occlusion_readback))) &&
            SUCCEEDED(g.occlusion_readback->Map(0, &all, &mapped)))
        {
          g.occlusion_results = static_cast<const uint64_t *>(mapped);
        }
        else
        {
          g.occlusion_heap.Reset();
          NativeLog("occlusion query heap unavailable: queries report fixed counts\n");
        }
      }
      g.list->Close();
      if (FAILED(g.list.As(&g.list1)))
      {
        NativeLog("ID3D12GraphicsCommandList1 unavailable\n");
        return false;
      }

      auto heap = [](D3D12_DESCRIPTOR_HEAP_TYPE type, uint32_t count, bool visible,
                     ComPtr<ID3D12DescriptorHeap> &out) {
        D3D12_DESCRIPTOR_HEAP_DESC d = {};
        d.Type = type;
        d.NumDescriptors = count;
        d.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        return SUCCEEDED(g.device->CreateDescriptorHeap(&d, IID_PPV_ARGS(&out)));
      };
      if (!heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kViewsPerFrame * kFrameCount + kMaxTextureBindings, true, g.view_heap) ||
          !heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kSamplerHeapSize, true, g.sampler_heap) ||
          !heap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, kCpuSamplerCount, false, g.cpu_sampler_heap) ||
          !heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16384, false, g.cpu_view_heap) ||
          !heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1024, false, g.rtv_heap) ||
          !heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 256, false, g.dsv_heap))
      {
        return false;
      }
      g.view_size = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
      g.sampler_size = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
      g.rtv_size = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
      g.dsv_size = g.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

      // Null SRVs for unbound textures of each dimension.
      D3D12_SHADER_RESOURCE_VIEW_DESC nd = {};
      nd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      nd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      nd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      nd.Texture2D.MipLevels = 1;
      g.null_srv_2d = CpuView(g.cpu_views_used++);
      g.device->CreateShaderResourceView(nullptr, &nd, g.null_srv_2d);
      nd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
      nd.Texture3D.MipLevels = 1;
      g.null_srv_3d = CpuView(g.cpu_views_used++);
      g.device->CreateShaderResourceView(nullptr, &nd, g.null_srv_3d);
      nd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
      nd.TextureCube.MipLevels = 1;
      g.null_srv_cube = CpuView(g.cpu_views_used++);
      g.device->CreateShaderResourceView(nullptr, &nd, g.null_srv_cube);

      if (!InitRootSignature())
      {
        return false;
      }
      if (!InitSharedMemory() && !InitMirror())
      {
        return false;
      }
      InitWriteTracking();

      if (!heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBackBufferCount, false, g.backbuffer_rtv_heap) ||
          !heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kTransientRtvCount, false, g.transient_rtv_heap))
      {
        return false;
      }
      if (!InitResolvePipelines() || !InitTransferPipelines())
      {
        NativeLog("resolve/transfer pipelines failed\n");
        return false;
      }
      if (REXCVAR_GET(ao2_native_gpu_async_pipelines) &&
          (REXCVAR_GET(ao2_antialiasing) == 2 || REXCVAR_GET(ao2_ambient_occlusion) > 0))
        StartPostPasses();
      NativeLog("native renderer initialized\n");
      return true;
    }

    // ------------------------------------------------------------ Swap chain

    void CreateBackBufferViews()
    {
      for (uint32_t i = 0; i < kBackBufferCount; ++i)
      {
        g.swapchain->GetBuffer(i, IID_PPV_ARGS(&g.backbuffers[i]));
        g.backbuffer_rtv[i] = g.backbuffer_rtv_heap->GetCPUDescriptorHandleForHeapStart();
        g.backbuffer_rtv[i].ptr += uint64_t(i) * g.rtv_size;
        g.device->CreateRenderTargetView(g.backbuffers[i].Get(), nullptr, g.backbuffer_rtv[i]);
      }
    }

    // Creates or resizes the swap chain to the game window's client area.
    // Returns false while there is nothing to present to (no window, minimized).
    bool EnsureSwapChain()
    {
      HWND hwnd = static_cast<HWND>(PresentWindow());
      if (!hwnd)
      {
        return false;
      }
      RECT rc = {};
      GetClientRect(hwnd, &rc);
      uint32_t w = uint32_t(std::max<LONG>(rc.right - rc.left, 0));
      uint32_t h = uint32_t(std::max<LONG>(rc.bottom - rc.top, 0));
      if (!w || !h)
      {
        return false;
      }
      if (g.swapchain && hwnd == g.hwnd && w == g.swapchain_width && h == g.swapchain_height)
      {
        return true;
      }
      UINT flags = g.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
      WaitIdle();
      for (auto &b : g.backbuffers)
      {
        b.Reset();
      }
      if (g.swapchain && hwnd == g.hwnd)
      {
        HRESULT hr = g.swapchain->ResizeBuffers(kBackBufferCount, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, flags);
        if (FAILED(hr))
        {
          NativeLog("swap chain resize to %ux%u failed (0x%08X)\n", w, h, unsigned(hr));
          g.swapchain.Reset();
          return false;
        }
      }
      else
      {
        g.swapchain.Reset();
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = w;
        sd.Height = h;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = kBackBufferCount;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.Flags = flags;
        ComPtr<IDXGISwapChain1> sc1;
        HRESULT hr = g.factory->CreateSwapChainForHwnd(g.queue.Get(), hwnd, &sd, nullptr, nullptr, &sc1);
        if (FAILED(hr) || FAILED(sc1.As(&g.swapchain)))
        {
          NativeLog("swap chain creation failed (0x%08X)\n", unsigned(hr));
          return false;
        }
        // Fullscreen is handled by the window (borderless), never by DXGI.
        g.factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        g.hwnd = hwnd;
      }
      g.swapchain_width = w;
      g.swapchain_height = h;
      CreateBackBufferViews();
      NativeLog("swap chain %ux%u (tearing %d)\n", w, h, int(g.tearing));
      return true;
    }

    // A resolution scale asked for while the game runs (scale4, 0 = none),
    // taken at the end of a frame (ApplyRequestedScale).
    std::atomic<uint32_t> g_requested_scale4{0};
    std::atomic<bool> g_running{false};

    // The new scale from the next frame on. Render targets are keyed by their
    // EDRAM surface, not by scale: all are dropped (with what EDRAM held - the
    // game redraws every frame) and made again at the new scale on first use.
    // Resolve destinations need nothing: one of another scale does not fit
    // (see the resolve) and is replaced; until then it is sampled at its own.
    void ApplyRequestedScale()
    {
      // The cvar changed while the game runs (the SDK's settings overlay):
      // as if asked for.
      static double s_cvar = REXCVAR_GET(ao2_native_gpu_resolution_scale);
      double cvar = REXCVAR_GET(ao2_native_gpu_resolution_scale);
      if (cvar != s_cvar)
      {
        s_cvar = cvar;
        g_requested_scale4.store(uint32_t(std::lround(std::clamp(cvar, 1.0, 4.0) * 4.0)), std::memory_order_release);
      }
      uint32_t want = g_requested_scale4.exchange(0, std::memory_order_acq_rel);
      if (!want || want == g.scale4)
      {
        return;
      }
      for (auto &entry : g.render_targets)
      {
        DeferRelease(std::move(entry.second->resource));
      }
      g.render_targets.clear();
      std::fill(std::begin(g.edram_owner), std::end(g.edram_owner), nullptr);
      std::memset(g.edram_mirror, 0, sizeof(g.edram_mirror));
      g.bound = {};
      g.scale4 = want;
      g.small_scale4 = (want + 3) & ~3u;
      NativeLog("resolution scale %.2f from frame %llu (render targets up to %u wide: %u)\n", double(want) * 0.25,
                (unsigned long long)g.frame_number, g.small_width, g.small_scale4 / 4);
    }

    bool Ready()
    {
      if (!g.initialized)
      {
        g.failed = !Init();
        if (g.failed)
        {
          NativeLog("native renderer initialization failed\n");
        }
      }
      return !g.failed;
    }

    // Writes a finished occlusion query's counts to its guest struct (layout as
    // the fixed-count path in pm4.cpp: Total_A and ZPass_A, little endian).
    // Results arrive frames after the guest saw the GPU pass the query (the
    // command thread runs ahead of the host GPU): a struct that is no longer
    // exactly as the end event left it (`expect`, all 32 bytes) was released
    // and its memory may belong to something else by now, so it is left alone.
    // Checking only for D3D's "not done" marker (0xFFFFFEED in any of words
    // 2-5) was not enough: a new allocation in the freed struct - a short
    // array of pointers that overwrote words 0-1 and left the old markers in
    // 2-5 - got sample counts written over its pointers, and the garbage
    // collector then freed "pointers" like 0x463C and crashed in the pool
    // allocator's Free (sub_8254C478, null + 12) while loading a level.
    void WriteOcclusionResult(uint32_t address, uint32_t samples, const uint32_t *expect)
    {
      uint8_t *mem = Mem()->TranslatePhysical(address);
      if (std::memcmp(mem, expect, 32) != 0)
      {
        ++g.occlusion_stale;
        RingOcclusion("occlusion result", address, samples, 1);
        return;
      }
      RingOcclusion("occlusion result", address, samples, 0);
      const uint32_t counts[8] = {samples, 0, 0, 0, samples, 0, 0, 0};
      // ZPass_A last: D3D polls it (0xFFFFFEED until the GPU is done).
      std::memcpy(mem, counts, 16);
      std::memcpy(mem + 20, counts + 5, 12);
      std::atomic_thread_fence(std::memory_order_release);
      std::memcpy(mem + 16, &samples, 4);
      ++g.occlusion_queries;
      g.occlusion_visible += samples ? 1 : 0;
    }

    volatile uint32_t g_occlusion_generation = 0;

    // Wakes guest threads waiting for occlusion results (occlusion_wait.cpp).
    void NotifyOcclusionResults()
    {
      _InterlockedIncrement(reinterpret_cast<volatile long *>(&g_occlusion_generation));
      WakeByAddressAll(const_cast<uint32_t *>(&g_occlusion_generation));
    }

    // Diagnostics of the one-frame darkness (whole scene in shadow): in one
    // frame many occlusion queries come back with 0 samples that had
    // thousands the frame before and after, and the game turns lights off.
    // A query whose guest struct last got >= 500 samples and now gets 0 is
    // noted; when its frame had kOcclusionZeroBurst of them, native_gpu.log
    // gets a summary with the first queries' bookkeeping and the trace ring
    // (if on) writes that frame and its neighbours to ring_dump/.
    // Called with g.occlusion_mutex held.
    constexpr uint32_t kOcclusionZeroBurst = 16;

    uint64_t HashGuest(uint32_t address, uint32_t bytes)
    {
      if (!bytes || address + uint64_t(bytes) > kPhysicalSize)
      {
        return 0;
      }
      return XXH3_64bits(Mem()->TranslatePhysical(address), bytes);
    }

    // The first counted draw of the active query: its geometry's hashes.
    void NoteOcclusionGeometry(const RegisterFile &r, const CompiledShader *vs, const DrawPacket &d)
    {
      OcclusionQuery &q = g.occlusion;
      const auto &bindings = vs->shader->vertex_bindings();
      if (!bindings.empty())
      {
        // The first binding's buffer from its start: the occlusion box
        // shader reads its box's record by box number (vertex index / 36),
        // not by vertex index, so the whole buffer (up to 16 KB) is hashed.
        xenos::xe_gpu_vertex_fetch_t fetch;
        std::memcpy(&fetch, &r.v[0x4800 + bindings[0].fetch_constant * 2], sizeof(fetch));
        q.vb_address = (fetch.address << 2) & 0x1FFFFFFF;
        q.vb_bytes = std::min<uint32_t>(fetch.size << 2, 16 << 10);
        q.vb_hash = HashGuest(q.vb_address, q.vb_bytes);
      }
      if (d.indexed)
      {
        q.ib_address = d.index_base & 0x1FFFFFFF;
        q.ib_bytes = std::min<uint32_t>(d.index_words * 4, 4096);
        q.ib_hash = HashGuest(q.ib_address, q.ib_bytes);
      }
    }

    // --ao2_native_gpu_occlusion_depth_snap: the depth buffer as the first
    // occlusion query draw of a frame tests against it, one readback per
    // frame slot; a zero burst writes its frame's (and the frame before's).
    struct DepthSnap
    {
      ComPtr<ID3D12Resource> buffer;
      const uint8_t *mapped = nullptr;
      uint64_t size = 0;
      D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};
      DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
      std::atomic<uint64_t> frame{UINT64_MAX};
    };
    DepthSnap g_depth_snaps[kFrameCount];
    uint64_t g_depth_snap_taken = UINT64_MAX; // frame number of the last copy

    // Called right before the draw, with `ds` not yet back in DEPTH_WRITE.
    void SnapDepthForOcclusion(RenderTarget &ds)
    {
      if (g_depth_snap_taken == g.frame_number || ds.samples != 1)
      {
        return;
      }
      g_depth_snap_taken = g.frame_number;
      DepthSnap &s = g_depth_snaps[g.frame_index];
      D3D12_RESOURCE_DESC rd = ds.resource->GetDesc();
      D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp;
      UINT64 total = 0;
      g.device->GetCopyableFootprints(&rd, 0, 1, 0, &fp, nullptr, nullptr, &total);
      if (!s.buffer || s.size < total)
      {
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC bd = {};
        bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bd.Width = total;
        bd.Height = 1;
        bd.DepthOrArraySize = 1;
        bd.MipLevels = 1;
        bd.SampleDesc.Count = 1;
        bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (s.buffer)
        {
          DeferRelease(std::move(s.buffer));
        }
        s.mapped = nullptr;
        if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                     nullptr, IID_PPV_ARGS(&s.buffer))))
        {
          return;
        }
        void *mapped = nullptr;
        D3D12_RANGE none = {0, 0};
        if (FAILED(s.buffer->Map(0, &none, &mapped)))
        {
          s.buffer.Reset();
          return;
        }
        s.mapped = static_cast<const uint8_t *>(mapped);
        s.size = total;
      }
      s.footprint = fp;
      s.format = ds.format;
      s.frame.store(g.frame_number, std::memory_order_release);
      Transition(ds.resource.Get(), ds.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      D3D12_TEXTURE_COPY_LOCATION dst = {s.buffer.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
      dst.PlacedFootprint = fp;
      D3D12_TEXTURE_COPY_LOCATION src = {ds.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
      src.SubresourceIndex = 0;
      g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    // A query of a burst frame kept for box_replay_<frame>.txt.
    struct ReplayEntry
    {
      uint32_t address = 0;
      uint64_t samples = 0;
      uint32_t before = 0;
      std::shared_ptr<BoxCapture> box;
    };

    // The boxes of a zero burst (and some that counted samples in the same
    // frame), with all the draw state a replay needs: tools reproject them
    // against depth_snap_<frame>.raw.
    void DumpBoxReplay(uint64_t frame, const std::vector<ReplayEntry> &entries)
    {
      char name[64];
      std::snprintf(name, sizeof(name), "box_replay_%llu.txt", (unsigned long long)frame);
      FILE *f = std::fopen(name, "w");
      if (!f)
      {
        return;
      }
      std::fprintf(f, "frame %llu\n", (unsigned long long)frame);
      const void *disassembled = nullptr;
      std::unordered_set<const std::vector<uint8_t> *> written;
      for (const ReplayEntry &e : entries)
      {
        const BoxCapture &b = *e.box;
        std::fprintf(f, "\nquery %08X samples %llu had %u\n", e.address, (unsigned long long)e.samples, e.before);
        std::fprintf(f, "draw prim %u count %u first_vertex %u vs %016llX\n", b.prim, b.count, b.first_vertex,
                     (unsigned long long)b.vs_hash);
        for (const auto &buffer : b.buffers)
        {
          std::fprintf(f, "vf%u address %08X size %u stride %u endian %u\n", buffer.fetch_constant, buffer.address,
                       buffer.size, buffer.stride, buffer.endian);
        }
        std::fprintf(f, "viewport %g %g %g %g depth %g %g | scissor %ld %ld %ld %ld | scale4 %u\n",
                     b.viewport.TopLeftX, b.viewport.TopLeftY, b.viewport.Width, b.viewport.Height,
                     b.viewport.MinDepth, b.viewport.MaxDepth, b.scissor.left, b.scissor.top, b.scissor.right,
                     b.scissor.bottom, b.scale4);
        std::fprintf(f, "ndc scale %g %g %g offset %g %g %g\n", b.ndc_scale[0], b.ndc_scale[1], b.ndc_scale[2],
                     b.ndc_offset[0], b.ndc_offset[1], b.ndc_offset[2]);
        std::fprintf(f,
                     "regs clip_cntl %08X mode_cntl %08X vte_cntl %08X depth_info %08X | key raster %08X "
                     "depth_control %08X stencil %08X topology %u ds_format %u samples %u bias_slope %g\n",
                     b.clip_cntl, b.mode_cntl, b.vte_cntl, b.depth_info, b.key.raster, b.key.depth_control,
                     b.key.stencil_masks, b.key.topology, b.key.ds_format, b.key.samples, b.key.depth_bias_slope);
        for (const auto &[c, v] : b.vs_consts)
        {
          std::fprintf(f, "c%u %.9g %.9g %.9g %.9g\n", c, v[0], v[1], v[2], v[3]);
        }
        for (const auto &buffer : b.buffers)
        {
          // Each buffer's bytes once per file (the boxes share them).
          if (!buffer.bytes || !written.insert(buffer.bytes.get()).second)
          {
            continue;
          }
          std::fprintf(f, "bytes %08X", buffer.address);
          for (size_t i = 0; i < buffer.bytes->size(); ++i)
          {
            std::fprintf(f, "%s%02X", i % 4 ? "" : " ", (*buffer.bytes)[i]);
          }
          std::fprintf(f, "\n");
        }
        if (b.vs && b.vs != disassembled)
        {
          disassembled = b.vs;
          const auto *cs = static_cast<const CompiledShader *>(b.vs);
          std::fprintf(f, "disassembly begin\n%s\ndisassembly end\n", cs->shader->ucode_disassembly().c_str());
        }
      }
      std::fclose(f);
      NativeLog("box replay of frame %llu: %zu queries -> %s\n", (unsigned long long)frame, entries.size(), name);
    }

    // Writes the snapshot of `frame` if a slot still holds it (its copy ran:
    // the burst's queries were drawn after it and their fence has passed).
    void DumpDepthSnap(uint64_t frame)
    {
      for (DepthSnap &s : g_depth_snaps)
      {
        if (s.frame.load(std::memory_order_acquire) != frame || !s.mapped)
        {
          continue;
        }
        char name[64];
        std::snprintf(name, sizeof(name), "depth_snap_%llu.raw", (unsigned long long)frame);
        if (FILE *f = std::fopen(name, "wb"))
        {
          const auto &fp = s.footprint;
          std::fwrite(s.mapped + fp.Offset, 1, size_t(fp.Footprint.RowPitch) * fp.Footprint.Height, f);
          std::fclose(f);
          NativeLog("depth snap of frame %llu: %ux%u row pitch %u, DXGI format %u (%s) -> %s\n",
                    (unsigned long long)frame, fp.Footprint.Width, fp.Footprint.Height, fp.Footprint.RowPitch,
                    unsigned(fp.Footprint.Format),
                    s.format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? "float depth" : "24-bit unorm depth", name);
        }
        return;
      }
      NativeLog("depth snap of frame %llu: no longer held\n", (unsigned long long)frame);
    }
    // FlushAndWait calls so far (never reset, unlike the g.flushes stat):
    // a flush restarts the frame slot's query range (BeginFrameIfNeeded).
    std::atomic<uint64_t> g_flush_serial{0};
    void NoteOcclusionResult(const OcclusionQuery &q, uint64_t samples, const uint64_t *raw, uint64_t completed)
    {
      static std::unordered_map<uint32_t, uint32_t> last;
      static uint64_t frame = UINT64_MAX;
      static uint32_t published = 0, zeros = 0, logged_bursts = 0;
      // Queries whose geometry was hashed / whose geometry changed since the draw.
      static uint32_t zero_geo = 0, zero_changed = 0, other_geo = 0, other_changed = 0;
      static std::vector<std::string> details;
      static std::vector<ReplayEntry> replay_zeros, replay_others;
      if (q.end_frame != frame)
      {
        if (zeros >= kOcclusionZeroBurst && logged_bursts < 40)
        {
          ++logged_bursts;
          NativeLog("occlusion zero burst: frame %llu, %u of %u published results dropped to 0 (now frame %llu, "
                    "flushes %llu, fence %llu, completed %llu, epoch %llu) | geometry changed since the draw: "
                    "zeros %u of %u, others %u of %u\n",
                    (unsigned long long)frame, zeros, published, (unsigned long long)g.frame_number,
                    (unsigned long long)g_flush_serial.load(std::memory_order_relaxed),
                    (unsigned long long)g.fence_value, (unsigned long long)completed,
                    (unsigned long long)g.occlusion_epoch, zero_changed, zero_geo, other_changed, other_geo);
          for (const std::string &line : details)
          {
            NativeLog("%s", line.c_str());
          }
          static uint32_t snaps_written = 0;
          if (REXCVAR_GET(ao2_native_gpu_occlusion_depth_snap) && snaps_written < 8)
          {
            ++snaps_written;
            DumpDepthSnap(frame - 1);
            DumpDepthSnap(frame);
            std::vector<ReplayEntry> replay = replay_zeros;
            replay.insert(replay.end(), replay_others.begin(), replay_others.end());
            if (!replay.empty())
            {
              DumpBoxReplay(frame, replay);
            }
          }
          if (REXCVAR_GET(ao2_native_gpu_trace_ring) > 0)
          {
            if (FILE *f = std::fopen("ring.dump", "a"))
            {
              std::fprintf(f, "frames %llu %llu %llu\n", (unsigned long long)frame - 1, (unsigned long long)frame,
                           (unsigned long long)frame + 1);
              std::fclose(f);
            }
          }
        }
        frame = q.end_frame;
        published = zeros = 0;
        zero_geo = zero_changed = other_geo = other_changed = 0;
        details.clear();
        replay_zeros.clear();
        replay_others.clear();
      }
      ++published;
      auto it = last.find(q.address);
      uint32_t before = it != last.end() ? it->second : 0;
      last[q.address] = uint32_t(std::min<uint64_t>(samples, 0xFFFFFFFFu));
      bool has_geo = q.vb_bytes || q.ib_bytes;
      uint64_t vb_now = HashGuest(q.vb_address, q.vb_bytes), ib_now = HashGuest(q.ib_address, q.ib_bytes);
      bool changed = vb_now != q.vb_hash || ib_now != q.ib_hash;
      bool zero = samples == 0 && before >= 500;
      if (has_geo)
      {
        ++(zero ? zero_geo : other_geo);
        if (changed)
        {
          ++(zero ? zero_changed : other_changed);
        }
      }
      if (q.box && !q.box->buffers.empty())
      {
        // The same kind of box (36 vertices) that counted, for comparison.
        auto &list = zero ? replay_zeros : replay_others;
        if (list.size() < (zero ? 6u : 4u) && (zero || (samples > 0 && q.box->count == 36)))
        {
          list.push_back({q.address, samples, before, q.box});
        }
      }
      if (!zero)
      {
        return;
      }
      ++zeros;
      if (details.size() < 12)
      {
        char line[512];
        int n = std::snprintf(
            line, sizeof(line),
            "  %08X: had %u | slot %u first %u count %u epoch %llu | fence %llu (first segment at fence %llu) | "
            "frames first %llu end %llu | flushes first %llu end %llu | depth %p | raw",
            q.address, before, q.slot, q.first, q.count, (unsigned long long)q.epoch, (unsigned long long)q.fence,
            (unsigned long long)q.first_fence, (unsigned long long)q.first_frame, (unsigned long long)q.end_frame,
            (unsigned long long)q.flushes_first, (unsigned long long)q.flushes_end, q.depth_first);
        for (uint32_t i = 0; i < q.count && i < 4 && n > 0 && n < int(sizeof(line)) - 24; ++i)
        {
          n += std::snprintf(line + n, sizeof(line) - n, " %llu", (unsigned long long)raw[i]);
        }
        if (n > 0 && n < int(sizeof(line)) - 80)
        {
          n += std::snprintf(line + n, sizeof(line) - n, " | vb %08X+%u %s ib %08X+%u %s", q.vb_address, q.vb_bytes,
                             vb_now != q.vb_hash ? "CHANGED" : "same", q.ib_address, q.ib_bytes,
                             ib_now != q.ib_hash ? "CHANGED" : "same");
        }
        if (n > 0 && n < int(sizeof(line)) - 2)
        {
          line[n++] = '\n';
          line[n] = 0;
        }
        details.emplace_back(line);
      }
    }

    // Reports the occlusion queries whose submission the GPU has completed
    // (command thread or occlusion thread).
    void PublishOcclusion()
    {
      std::lock_guard lock(g.occlusion_mutex);
      if (g.occlusion_pending.empty())
      {
        return;
      }
      bool trace = g_trace && std::this_thread::get_id() != g.occlusion_thread.get_id();
      bool published = false;
      uint64_t completed = g.fence->GetCompletedValue();
      uint64_t host_per_guest16 = uint64_t(g.scale4) * g.scale4; // samples of the scaled targets, times 16
      while (!g.occlusion_pending.empty() && g.occlusion_pending.front().fence <= completed)
      {
        const OcclusionQuery &q = g.occlusion_pending.front();
        uint64_t samples = 0;
        if (q.unknown)
        {
          samples = q.fallback;
          ++g.occlusion_unknown;
        }
        else
        {
          const uint64_t *results = g.occlusion_results + uint64_t(q.slot) * kOcclusionPerFrame + q.first;
          for (uint32_t i = 0; i < q.count; ++i)
          {
            samples += results[i];
          }
          samples = (samples * 16 + host_per_guest16 - 1) / host_per_guest16;
          NoteOcclusionResult(q, samples, results, completed);
        }
        // An occlusion box only decides whether to submit its scene object.
        // On this path a false zero can discard a light or its shadow for
        // the whole frame. Keep the object eligible and let its real draws
        // test depth. Histogram and other sample counts still use the GPU result.
        if (!samples && q.box_visibility && REXCVAR_GET(ao2_native_gpu_conservative_box_visibility))
        {
          samples = 1;
        }
        WriteOcclusionResult(q.address, uint32_t(std::min<uint64_t>(samples, 0xFFFFFFFFu)), q.expect);
        if (trace)
        {
          Trace("occlusion result %08X: %llu samples%s\n", q.address, (unsigned long long)samples,
                q.unknown ? " (unknown)" : "");
        }
        g.occlusion_pending.pop_front();
        published = true;
      }
      if (published)
      {
        NotifyOcclusionResults();
      }
    }

    // The rendering thread waits for occlusion results (sub_82AAFDF0) right
    // after it issued the queries: they are published as soon as the GPU
    // passes their submission, by a thread that waits for the fence, not when
    // the command thread happens to be idle (it polled every 1 ms) or begins
    // the next frame.
    void OcclusionThreadMain()
    {
      HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      for (;;)
      {
        uint64_t target;
        {
          std::unique_lock lock(g.occlusion_mutex);
          g.occlusion_submitted.wait(lock, [] { return !g.occlusion_pending.empty(); });
          target = g.occlusion_pending.front().fence;
        }
        if (g.fence->GetCompletedValue() < target && SUCCEEDED(g.fence->SetEventOnCompletion(target, event)))
        {
          WaitForSingleObject(event, 100);
        }
        PublishOcclusion();
      }
    }

    void StartOcclusionThread()
    {
      if (!g.occlusion_thread.joinable())
      {
        g.occlusion_thread = std::thread(OcclusionThreadMain);
        SetThreadDescription(g.occlusion_thread.native_handle(), L"Native GPU occlusion");
        SetThreadPriority(g.occlusion_thread.native_handle(), THREAD_PRIORITY_ABOVE_NORMAL);
      }
    }

    // Starts counting the next draw of the active guest occlusion query;
    // returns the host query index (UINT32_MAX: not counted).
    uint32_t BeginOcclusionSegment(const void *depth)
    {
      Frame &f = CurrentFrame();
      OcclusionQuery &q = g.occlusion;
      bool contiguous = !q.count || (q.epoch == g.occlusion_epoch && q.slot == g.frame_index &&
                                     q.first + q.count == f.oq_count);
      if (!contiguous || f.oq_count >= kOcclusionPerFrame)
      {
        q.unknown = true;
        return UINT32_MAX;
      }
      if (!q.count)
      {
        q.slot = g.frame_index;
        q.first = f.oq_count;
        q.epoch = g.occlusion_epoch;
        q.first_frame = g.frame_number;
        q.first_fence = g.fence_value;
        q.flushes_first = g_flush_serial.load(std::memory_order_relaxed);
        q.depth_first = depth;
      }
      ++q.count;
      ++q.recorded;
      uint32_t index = g.frame_index * kOcclusionPerFrame + f.oq_count++;
      g.list->BeginQuery(g.occlusion_heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, index);
      return index;
    }

    // Submits what the open command list has recorded without ending the frame
    // (a guest thread may be waiting for the occlusion results in it).
    void SubmitOpenList()
    {
      if (!g.list_open)
      {
        return;
      }
      if (CloseList())
      {
        ID3D12CommandList *lists[] = {g.list.Get()};
        g.queue->ExecuteCommandLists(1, lists);
      }
      g.queue->Signal(g.fence.Get(), ++g.fence_value);
      // The allocator keeps the submitted commands; the list continues on it.
      HRESULT hr = g.list->Reset(CurrentFrame().allocator.Get(), nullptr);
      if (FAILED(hr))
      {
        NativeLog("command list reset after a submit failed: 0x%08X (frame %llu)\n", unsigned(hr),
                  (unsigned long long)g.frame_number);
      }
      ID3D12DescriptorHeap *heaps[] = {g.view_heap.Get(), g.sampler_heap.Get()};
      g.list->SetDescriptorHeaps(2, heaps);
      g.bound.valid = false;
      g.draws_since_submit = 0;
      ++g.occlusion_submits;
    }

    // The rendering thread reads occlusion results of the previous frame
    // early in the next one, and waits for them: the GPU must not sit idle
    // while the command thread records a whole frame and then get it all at
    // the swap (CPU and GPU would take turns). After a few dozen draws the
    // open list is submitted when the GPU has nothing left to do, or when it
    // holds ended occlusion queries.
    void MaybeSubmitEarly()
    {
      uint32_t every = uint32_t(std::max(REXCVAR_GET(ao2_native_gpu_submit_draws), 0));
      // A fresh scene may upload hundreds of textures. Each speculative
      // close waits for all conversion jobs. Batch those draws more widely
      // while preserving explicit flushes and the idle query drain.
      if (every == 48 && g.frame_uploads >= 32)
        every = 192;
      if (!every || ++g.draws_since_submit < every || (g.draws_since_submit & 7))
      {
        return;
      }
      // Never hold work back from an idle GPU. While the previous
      // batch is still running we can coalesce optional query submits
      // during translucency. The explicit idle drain remains immediate.
      bool ended = !g.occlusion_ended.empty();
      bool coalesce = g.pending_hdr.args && g.draws - g.pending_hdr.draw < 192;
      // Recheck at the next eight draws instead of blocking the command
      // thread on an optional submit during a burst of texture uploads.
      if (!ended && g.frame_uploads >= 32 && g.draws_since_submit < 512 && ConversionsPending())
        return;
      if ((ended && !coalesce) || g.fence->GetCompletedValue() >= g.fence_value)
      {
        SubmitOpenList();
        ++g.early_submits;
        g.early_submits_idle += !ended;
      }
    }

    void BeginFrameIfNeeded()
    {
      if (g.list_open)
      {
        return;
      }
      Frame &f = CurrentFrame();
      WaitForFence(f.fence_value);
      for (auto &heap : f.retired_samplers)
        g.free_sampler_heaps.push_back(std::move(heap));
      f.retired_samplers.clear();
      f.capture_pipelines.clear();
      // This slot's occlusion results are read before its range is reused.
      PublishOcclusion();
      f.oq_count = f.oq_resolved = 0;
      ++g.occlusion_epoch;
      if (g.timestamps && f.ts_resolved)
      {
        const uint64_t *t = g.timestamps + uint64_t(g.frame_index) * kTimestampsPerFrame;
        for (uint32_t i = 0; i + 1 < f.ts_resolved; ++i)
        {
          if (f.ts_category[i] < kGpuCategoryCount && t[i + 1] >= t[i])
          {
            g.gpu_ticks[f.ts_category[i]] += t[i + 1] - t[i];
          }
        }
        if (t[f.ts_resolved - 1] >= t[0])
        {
          double ms = double(t[f.ts_resolved - 1] - t[0]) * 1000.0 / double(g.timestamp_frequency);
          g.frame_gpu_max_ms = std::max(g.frame_gpu_max_ms, ms);
        }
      }
      if (g.timestamps && g.draw_timings_slot == g.frame_index && !g.draw_timings.empty())
      {
        const uint64_t *t = g.timestamps + uint64_t(g.frame_index) * kTimestampsPerFrame;
        double us_per_tick = 1e6 / double(g.timestamp_frequency);
        struct ShaderTotal
        {
          double us = 0;
          uint32_t draws = 0;
        };
        std::unordered_map<uint64_t, ShaderTotal> by_ps, by_vs;
        std::vector<std::pair<double, size_t>> order;
        double total = 0;
        for (size_t i = 0; i < g.draw_timings.size(); ++i)
        {
          const auto &dt = g.draw_timings[i];
          double us = dt.end < f.ts_resolved && t[dt.end] >= t[dt.begin] ? double(t[dt.end] - t[dt.begin]) * us_per_tick : 0;
          total += us;
          by_ps[dt.ps].us += us;
          ++by_ps[dt.ps].draws;
          by_vs[dt.vs].us += us;
          ++by_vs[dt.vs].draws;
          order.push_back({us, i});
        }
        if (FILE *out = std::fopen("gpu_draws.txt", "w"))
        {
          std::fprintf(out, "%zu draws, %.0f us of GPU time\n", g.draw_timings.size(), total);
          auto dump = [&](const char *title, std::unordered_map<uint64_t, ShaderTotal> &m) {
            std::vector<std::pair<double, uint64_t>> v;
            for (auto &[h, st] : m)
            {
              v.push_back({st.us, h});
            }
            std::sort(v.rbegin(), v.rend());
            std::fprintf(out, "--- by %s ---\n", title);
            for (size_t i = 0; i < v.size() && i < 30; ++i)
            {
              std::fprintf(out, "%8.0f us  %4u draws  %016llX\n", v[i].first, m[v[i].second].draws,
                           (unsigned long long)v[i].second);
            }
          };
          dump("pixel shader", by_ps);
          dump("vertex shader", by_vs);
          std::vector<std::pair<double, size_t>> in_order = order;
          std::sort(order.rbegin(), order.rend());
          std::fprintf(out, "--- slowest draws ---\n");
          for (size_t i = 0; i < order.size() && i < 40; ++i)
          {
            const auto &dt = g.draw_timings[order[i].second];
            std::fprintf(out, "%8.0f us  draw %llu vs %016llX ps %016llX viewport %u px\n", order[i].first,
                         (unsigned long long)dt.draw, (unsigned long long)dt.vs, (unsigned long long)dt.ps, dt.pixels);
          }
          std::fprintf(out, "--- all draws ---\n");
          for (const auto &[us, i] : in_order)
          {
            const auto &dt = g.draw_timings[i];
            std::fprintf(out, "%8.1f us  draw %llu vs %016llX ps %016llX\n", us, (unsigned long long)dt.draw,
                         (unsigned long long)dt.vs, (unsigned long long)dt.ps);
          }
          std::fclose(out);
        }
        g.draw_timings.clear();
        g.draw_timings_slot = UINT32_MAX;
      }
      f.ts_count = f.ts_resolved = 0;
      f.ts_last = kGpuNone;
      ApplyWritebacks(f);
      CollectGarbage();
      HRESULT allocator_hr = f.allocator->Reset();
      HRESULT list_hr = g.list->Reset(f.allocator.Get(), nullptr);
      if (FAILED(allocator_hr) || FAILED(list_hr))
      {
        NativeLog("command list reset failed: allocator 0x%08X list 0x%08X (frame %llu)\n", unsigned(allocator_hr),
                  unsigned(list_hr), (unsigned long long)g.frame_number);
      }
      // The first 1 KB is the display gamma ramp of the present blit (never fails to fit).
      f.upload_offset = sizeof(g.gamma_ramp);
      ++g.upload_generation;
      g.bound.valid = false;
      f.views_used = 0;
      ++g.view_ring_generation;
      ID3D12DescriptorHeap *heaps[] = {g.view_heap.Get(), g.sampler_heap.Get()};
      g.list->SetDescriptorHeaps(2, heaps);
      g.list_open = true;
    }

    bool CloseList()
    {
      g.pending_hdr = {};
      WaitConversions();
      Frame &tf = CurrentFrame();
      if (g.timestamp_heap && tf.ts_count > tf.ts_resolved)
      {
        tf.ts_last = kGpuNone;
        GpuMark(kGpuEnd);
        tf.ts_last = kGpuNone;
        uint32_t first = g.frame_index * kTimestampsPerFrame + tf.ts_resolved;
        g.list->ResolveQueryData(g.timestamp_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first,
                                 tf.ts_count - tf.ts_resolved, g.timestamp_readback.Get(), uint64_t(first) * 8);
        tf.ts_resolved = tf.ts_count;
      }
      if (g.occlusion_heap && tf.oq_count > tf.oq_resolved)
      {
        uint32_t first = g.frame_index * kOcclusionPerFrame + tf.oq_resolved;
        g.list->ResolveQueryData(g.occlusion_heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, first,
                                 tf.oq_count - tf.oq_resolved, g.occlusion_readback.Get(), uint64_t(first) * 8);
        tf.oq_resolved = tf.oq_count;
      }
      HRESULT hr = g.list->Close();
      // Occlusion queries ended in this list complete with its submission (every
      // close is followed by the next fence signal, executed or not).
      if (!g.occlusion_ended.empty())
      {
        StartOcclusionThread();
        std::lock_guard lock(g.occlusion_mutex);
        for (OcclusionQuery &q : g.occlusion_ended)
        {
          q.fence = g.fence_value + 1;
          q.unknown |= FAILED(hr);
          g.occlusion_pending.push_back(q);
        }
        g.occlusion_ended.clear();
        g.occlusion_submitted.notify_one();
      }
      if (SUCCEEDED(hr))
      {
        return true;
      }
      NativeLog("command list Close failed (0x%08X) in frame %llu, dropping it; recent operations:\n",
                unsigned(hr), (unsigned long long)g.frame_number);
      for (uint32_t i = 0; i < 256; ++i)
      {
        const Breadcrumb &c = g_crumbs[(g_crumb_next + i) & 255];
        if (c.what)
        {
          NativeLog("  %s %llX %llX %llX %llX\n", c.what, (unsigned long long)c.a, (unsigned long long)c.b,
                    (unsigned long long)c.c, (unsigned long long)c.d);
        }
      }
      return false;
    }

    // Invalid arguments make the command list fail to close (and, executed,
    // remove the device): checked before clears and copies, logged once each.
    void LogInvalidCall(const char *what, ID3D12Resource *resource, int64_t a, int64_t b, int64_t c, int64_t d)
    {
      static uint32_t logged = 0;
      if (logged++ < 32)
      {
        NativeLog("skipped invalid %s on %p: %lld %lld %lld %lld (frame %llu)\n", what, static_cast<void *>(resource),
                  (long long)a, (long long)b, (long long)c, (long long)d, (unsigned long long)g.frame_number);
      }
    }

    // True if `rect` is non-empty and inside the resource's top level.
    bool RectFits(ID3D12Resource *resource, const D3D12_RECT &rect, const char *what)
    {
      D3D12_RESOURCE_DESC desc = resource->GetDesc();
      if (rect.left < 0 || rect.top < 0 || rect.left >= rect.right || rect.top >= rect.bottom ||
          uint64_t(rect.right) > desc.Width || uint32_t(rect.bottom) > desc.Height)
      {
        LogInvalidCall(what, resource, rect.left, rect.top, rect.right, rect.bottom);
        return false;
      }
      return true;
    }

    bool BoxFits(ID3D12Resource *resource, const D3D12_BOX &box, const char *what)
    {
      return RectFits(resource, D3D12_RECT{LONG(box.left), LONG(box.top), LONG(box.right), LONG(box.bottom)}, what);
    }

    // ------------------------------------------------------------ Formats

    DXGI_FORMAT ColorFormat(xenos::ColorRenderTargetFormat f)
    {
      switch (f)
      {
      case xenos::ColorRenderTargetFormat::k_8_8_8_8:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
      case xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA:
        return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
      case xenos::ColorRenderTargetFormat::k_2_10_10_10:
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10:
        return DXGI_FORMAT_R10G10B10A2_UNORM;
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT:
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16:
      case xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
      case xenos::ColorRenderTargetFormat::k_16_16:
        return DXGI_FORMAT_R16G16_SNORM;
      case xenos::ColorRenderTargetFormat::k_16_16_16_16:
        return DXGI_FORMAT_R16G16B16A16_SNORM;
      case xenos::ColorRenderTargetFormat::k_16_16_FLOAT:
        return DXGI_FORMAT_R16G16_FLOAT;
      case xenos::ColorRenderTargetFormat::k_32_FLOAT:
        return DXGI_FORMAT_R32_FLOAT;
      case xenos::ColorRenderTargetFormat::k_32_32_FLOAT:
        return DXGI_FORMAT_R32G32_FLOAT;
      default:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
      }
    }

    uint32_t BytesPerTexel(DXGI_FORMAT f)
    {
      switch (f)
      {
      case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
      case DXGI_FORMAT_R16G16B16A16_FLOAT:
      case DXGI_FORMAT_R16G16B16A16_UNORM:
      case DXGI_FORMAT_R16G16B16A16_SNORM:
      case DXGI_FORMAT_R32G32_FLOAT: return 8;
      case DXGI_FORMAT_R8_UNORM: return 1;
      case DXGI_FORMAT_R8G8_UNORM:
      case DXGI_FORMAT_R16_FLOAT:
      case DXGI_FORMAT_R16_UNORM: return 2;
      default: return 4;
      }
    }

    uint32_t BytesPerPixel(DXGI_FORMAT f)
    {
      switch (f)
      {
      case DXGI_FORMAT_R16G16B16A16_FLOAT:
      case DXGI_FORMAT_R16G16B16A16_SNORM:
      case DXGI_FORMAT_R32G32_FLOAT:
      case DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS:
        return 8;
      default:
        return 4;
      }
    }

    // EDRAM formats sharing one host render target (same bits, different
    // interpretation when rendering).
    xenos::ColorRenderTargetFormat KeyColorFormat(xenos::ColorRenderTargetFormat f)
    {
      switch (f)
      {
      case xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA: return xenos::ColorRenderTargetFormat::k_8_8_8_8;
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10:
        return xenos::ColorRenderTargetFormat::k_2_10_10_10;
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16:
        return xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT;
      default: return f;
      }
    }

    bool IsFixed16(xenos::ColorRenderTargetFormat f)
    {
      return f == xenos::ColorRenderTargetFormat::k_16_16 || f == xenos::ColorRenderTargetFormat::k_16_16_16_16;
    }

    DXGI_FORMAT TypelessFormat(DXGI_FORMAT f)
    {
      switch (f)
      {
      case DXGI_FORMAT_R8G8B8A8_UNORM:
      case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
      case DXGI_FORMAT_R8G8B8A8_SNORM:
      case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_TYPELESS;
      case DXGI_FORMAT_R10G10B10A2_UNORM:
      case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_TYPELESS;
      case DXGI_FORMAT_R16G16B16A16_FLOAT:
      case DXGI_FORMAT_R16G16B16A16_UNORM:
      case DXGI_FORMAT_R16G16B16A16_SNORM:
      case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_TYPELESS;
      case DXGI_FORMAT_R16G16_FLOAT:
      case DXGI_FORMAT_R16G16_UNORM:
      case DXGI_FORMAT_R16G16_SNORM:
      case DXGI_FORMAT_R16G16_TYPELESS: return DXGI_FORMAT_R16G16_TYPELESS;
      case DXGI_FORMAT_R16_FLOAT:
      case DXGI_FORMAT_R16_UNORM:
      case DXGI_FORMAT_R16_SNORM:
      case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_TYPELESS;
      case DXGI_FORMAT_R32_FLOAT:
      case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_TYPELESS;
      case DXGI_FORMAT_R32G32_FLOAT:
      case DXGI_FORMAT_R32G32_TYPELESS: return DXGI_FORMAT_R32G32_TYPELESS;
      case DXGI_FORMAT_R8_UNORM:
      case DXGI_FORMAT_R8_SNORM:
      case DXGI_FORMAT_R8_TYPELESS: return DXGI_FORMAT_R8_TYPELESS;
      case DXGI_FORMAT_R8G8_UNORM:
      case DXGI_FORMAT_R8G8_SNORM:
      case DXGI_FORMAT_R8G8_TYPELESS: return DXGI_FORMAT_R8G8_TYPELESS;
      default: return f;
      }
    }

    bool Is64bpp(xenos::ColorRenderTargetFormat f)
    {
      return f == xenos::ColorRenderTargetFormat::k_16_16_16_16 ||
             f == xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT ||
             f == xenos::ColorRenderTargetFormat::k_32_32_FLOAT;
    }

    DXGI_FORMAT DepthFormat(xenos::DepthRenderTargetFormat f)
    {
      return f == xenos::DepthRenderTargetFormat::kD24FS8 ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT
                                                           : DXGI_FORMAT_D24_UNORM_S8_UINT;
    }

    DXGI_FORMAT DepthSrvFormat(DXGI_FORMAT f)
    {
      return f == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS
                                                    : DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    }

    // ------------------------------------------------------------ Render targets

    // Height a surface can have from `base` to the end of EDRAM.
    uint32_t SurfaceHeight(uint32_t base, uint32_t pitch, xenos::MsaaSamples msaa, bool is_64bpp)
    {
      uint32_t tile_w = 80 >> (is_64bpp ? 1 : 0);
      uint32_t tile_h = 16;
      if (msaa >= xenos::MsaaSamples::k2X)
      {
        tile_h = 8;
      }
      if (msaa >= xenos::MsaaSamples::k4X)
      {
        tile_w >>= 1;
      }
      uint32_t tiles_per_row = std::max((pitch + tile_w - 1) / tile_w, 1u);
      uint32_t rows = (2048 - std::min(base, 2047u)) / tiles_per_row * tile_h;
      return std::clamp(rows, 8u, 2048u);
    }

    RenderTarget *GetRenderTarget(uint32_t base, uint32_t format, bool depth, uint32_t pitch,
                                  xenos::MsaaSamples msaa)
    {
      if (!depth)
      {
        format = uint32_t(KeyColorFormat(xenos::ColorRenderTargetFormat(format)));
      }
      uint64_t key = uint64_t(base) | (uint64_t(format) << 12) | (uint64_t(pitch) << 17) |
                     (uint64_t(msaa) << 31) | (uint64_t(depth) << 33);
      auto it = g.render_targets.find(key);
      if (it != g.render_targets.end())
      {
        return it->second.get();
      }
      auto rt = std::make_unique<RenderTarget>();
      rt->depth = depth;
      rt->samples = 1u << uint32_t(msaa);
      rt->width = std::max(pitch, 1u);
      bool is_64bpp = !depth && Is64bpp(xenos::ColorRenderTargetFormat(format));
      rt->height = SurfaceHeight(base, pitch, msaa, is_64bpp);
      rt->format = depth ? DepthFormat(xenos::DepthRenderTargetFormat(format))
                         : ColorFormat(xenos::ColorRenderTargetFormat(format));
      rt->scale4 = SurfaceScale4(pitch, rt->samples);
      D3D12_RESOURCE_DESC d = {};
      d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      d.Width = ScaleSize(rt->width, rt->scale4);
      d.Height = ScaleSize(rt->height, rt->scale4);
      d.DepthOrArraySize = 1;
      d.MipLevels = 1;
      d.SampleDesc.Count = rt->samples;
      d.Format = TypelessFormat(rt->format);
      rt->fixed16 = !depth && IsFixed16(xenos::ColorRenderTargetFormat(format));
      rt->edram_base = base;
      rt->edram_pitch = pitch;
      rt->edram_format = format;
      rt->edram_id = g.next_rt_id++;
      rt->is_64bpp = is_64bpp;
      if (depth)
      {
        d.Format = rt->format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_R32G8X24_TYPELESS
                                                                  : DXGI_FORMAT_R24G8_TYPELESS;
      }
      d.Flags = depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
      D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
      D3D12_CLEAR_VALUE cv = {};
      cv.Format = rt->format;
      if (depth)
      {
        cv.DepthStencil.Depth = 1.0f;
      }
      rt->state = depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET;
      ++g.resources_created;
      const auto rt_start = std::chrono::steady_clock::now();
      if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, rt->state, depth ? &cv : nullptr,
                                                   IID_PPV_ARGS(&rt->resource))))
      {
        NativeLog("render target creation failed (%ux%u fmt %u)\n", rt->width, rt->height, format);
        return nullptr;
      }
      g.frame_rt_ns += Elapsed(rt_start);
      if (depth)
      {
        rt->view = g.dsv_heap->GetCPUDescriptorHandleForHeapStart();
        rt->view.ptr += uint64_t(g.dsvs_used++ % 256) * g.dsv_size;
        D3D12_DEPTH_STENCIL_VIEW_DESC dv = {};
        dv.Format = rt->format;
        dv.ViewDimension = rt->samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
        g.device->CreateDepthStencilView(rt->resource.Get(), &dv, rt->view);
      }
      else
      {
        D3D12_RENDER_TARGET_VIEW_DESC rv = {};
        rv.Format = rt->format;
        rv.ViewDimension = rt->samples > 1 ? D3D12_RTV_DIMENSION_TEXTURE2DMS : D3D12_RTV_DIMENSION_TEXTURE2D;
        rt->view = g.rtv_heap->GetCPUDescriptorHandleForHeapStart();
        rt->view.ptr += uint64_t(g.rtvs_used++ % 1024) * g.rtv_size;
        g.device->CreateRenderTargetView(rt->resource.Get(), &rv, rt->view);
        rt->view_srgb = rt->view;
        if (rt->format == DXGI_FORMAT_R8G8B8A8_UNORM)
        {
          rv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
          rt->view_srgb = g.rtv_heap->GetCPUDescriptorHandleForHeapStart();
          rt->view_srgb.ptr += uint64_t(g.rtvs_used++ % 1024) * g.rtv_size;
          g.device->CreateRenderTargetView(rt->resource.Get(), &rv, rt->view_srgb);
        }
      }
      NativeLog("render target base=%u fmt=%u depth=%d %ux%u x%u (host %ux%u)\n", base, format, int(depth),
                rt->width, rt->height, rt->samples, unsigned(d.Width), unsigned(d.Height));
      RenderTarget *result = rt.get();
      g.render_targets.emplace(key, std::move(rt));
      return result;
    }

    // ------------------------------------------------------------ Pipelines

    D3D12_BLEND Blend(xenos::BlendFactor f, bool alpha)
    {
      switch (f)
      {
      case xenos::BlendFactor::kZero: return D3D12_BLEND_ZERO;
      case xenos::BlendFactor::kOne: return D3D12_BLEND_ONE;
      case xenos::BlendFactor::kSrcColor: return alpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_SRC_COLOR;
      case xenos::BlendFactor::kOneMinusSrcColor:
        return alpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
      case xenos::BlendFactor::kSrcAlpha: return D3D12_BLEND_SRC_ALPHA;
      case xenos::BlendFactor::kOneMinusSrcAlpha: return D3D12_BLEND_INV_SRC_ALPHA;
      case xenos::BlendFactor::kDstColor: return alpha ? D3D12_BLEND_DEST_ALPHA : D3D12_BLEND_DEST_COLOR;
      case xenos::BlendFactor::kOneMinusDstColor:
        return alpha ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
      case xenos::BlendFactor::kDstAlpha: return D3D12_BLEND_DEST_ALPHA;
      case xenos::BlendFactor::kOneMinusDstAlpha: return D3D12_BLEND_INV_DEST_ALPHA;
      case xenos::BlendFactor::kConstantColor:
      case xenos::BlendFactor::kConstantAlpha: return D3D12_BLEND_BLEND_FACTOR;
      case xenos::BlendFactor::kOneMinusConstantColor:
      case xenos::BlendFactor::kOneMinusConstantAlpha: return D3D12_BLEND_INV_BLEND_FACTOR;
      case xenos::BlendFactor::kSrcAlphaSaturate: return D3D12_BLEND_SRC_ALPHA_SAT;
      default: return D3D12_BLEND_ONE;
      }
    }

    D3D12_BLEND_OP BlendOp(xenos::BlendOp op)
    {
      switch (op)
      {
      case xenos::BlendOp::kSubtract: return D3D12_BLEND_OP_SUBTRACT;
      case xenos::BlendOp::kMin: return D3D12_BLEND_OP_MIN;
      case xenos::BlendOp::kMax: return D3D12_BLEND_OP_MAX;
      case xenos::BlendOp::kRevSubtract: return D3D12_BLEND_OP_REV_SUBTRACT;
      default: return D3D12_BLEND_OP_ADD;
      }
    }

    D3D12_STENCIL_OP StencilOp(xenos::StencilOp op)
    {
      switch (op)
      {
      case xenos::StencilOp::kZero: return D3D12_STENCIL_OP_ZERO;
      case xenos::StencilOp::kReplace: return D3D12_STENCIL_OP_REPLACE;
      case xenos::StencilOp::kIncrementClamp: return D3D12_STENCIL_OP_INCR_SAT;
      case xenos::StencilOp::kDecrementClamp: return D3D12_STENCIL_OP_DECR_SAT;
      case xenos::StencilOp::kInvert: return D3D12_STENCIL_OP_INVERT;
      case xenos::StencilOp::kIncrementWrap: return D3D12_STENCIL_OP_INCR;
      case xenos::StencilOp::kDecrementWrap: return D3D12_STENCIL_OP_DECR;
      default: return D3D12_STENCIL_OP_KEEP;
      }
    }

    D3D12_COMPARISON_FUNC Compare(xenos::CompareFunction f)
    {
      return D3D12_COMPARISON_FUNC(uint32_t(f) + 1);
    }

    // Guest polygon offset (PA_SU_POLY_OFFSET_*): the front face's offset unless
    // front faces are culled, the front one via poly_offset_para_enable for
    // non-polygons (the SDK's GetPreferredFacePolygonOffset). The constant part
    // is an absolute depth offset: applied exactly in the vertex shader
    // (`offset_out`, added to the window depth). Host DepthBias is relative to
    // the primitive's exponent with a float depth buffer - the SDK's conversion
    // assumes depth in [0.5, 1), but this game's reversed Z keeps walls around
    // 0.01..0.1, where that gave 8..32x too little offset and bullet hole decals
    // z-fought per triangle. The slope part (scale in 1/16 subpixels) is the
    // host SlopeScaledDepthBias, per host pixel.
    void PolygonOffset(const RegisterFile &r, bool polygonal, uint32_t scale4, float &offset_out, float &slope_out)
    {
      auto mode = r.Get<reg::PA_SU_SC_MODE_CNTL>();
      float scale = 0.0f, offset = 0.0f;
      if (polygonal)
      {
        if (mode.poly_offset_front_enable && !mode.cull_front)
        {
          scale = r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE);
          offset = r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET);
        }
        if (mode.poly_offset_back_enable && !mode.cull_back && !scale && !offset)
        {
          scale = r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_SCALE);
          offset = r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_BACK_OFFSET);
        }
      }
      else if (mode.poly_offset_para_enable)
      {
        scale = r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_SCALE);
        offset = r.F(XE_GPU_REG_PA_SU_POLY_OFFSET_FRONT_OFFSET);
      }
      offset_out = offset;
      // Slopes per host pixel are smaller by the resolution scale.
      slope_out = scale * (1.0f / 16.0f) * (float(scale4) * 0.25f);
    }

    void RecordPipeline(const PipelineKey &key, const CompiledShader *vs, const CompiledShader *ps);
    void QueuePipeline(const PipelineKey &key, const CompiledShader *vs, const CompiledShader *ps, bool draw);
    void BuildPipelineDesc(const PipelineKey &key, const CompiledShader *vs, const CompiledShader *ps,
                           D3D12_GRAPHICS_PIPELINE_STATE_DESC &d);

    void CollectPipelines();

    ID3D12PipelineState *GetPipeline(const PipelineKey &key, const CompiledShader *vs,
                                     const CompiledShader *ps)
    {
      auto it = g.pipelines.find(key);
      if (it != g.pipelines.end())
      {
        return it->second.Get();
      }
      // During a switch the bulk queue is paused. Create just the requested
      // menu PSOs inline so a missing pipeline never drops the first UI draw.
      if (!g.defer_catalog && REXCVAR_GET(ao2_native_gpu_async_pipelines) && !g_trace)
      {
        // A previous draw may have requested this PSO early in a long
        // frame. Adopt completed work before dropping another draw.
        if (g.pso_results_ready.load(std::memory_order_acquire) && g.pso_queued.contains(key))
        {
          CollectPipelines();
          auto ready = g.pipelines.find(key);
          if (ready != g.pipelines.end())
          {
            if (ready->second)
              ++g.frame_adopted;
            return ready->second.Get();
          }
        }
        QueuePipeline(key, vs, ps, true);
        return nullptr;
      }
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
      BuildPipelineDesc(key, vs, ps, d);
      ComPtr<ID3D12PipelineState> pso;
      auto pso_start = std::chrono::steady_clock::now();
      HRESULT hr = g.device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso));
      uint64_t pso_ns = Elapsed(pso_start);
      g.time_pso_ns += pso_ns;
      g.frame_pso_ns += pso_ns;
      ++g.frame_pso_new;
      ++g.pso_created;
      if (FAILED(hr))
      {
        NativeLog("pipeline creation failed (0x%08X) vs=%016llX ps=%016llX\n", unsigned(hr),
                  (unsigned long long)vs->shader->ucode_data_hash(),
                  ps ? (unsigned long long)ps->shader->ucode_data_hash() : 0ull);
      }
      else
      {
        RecordPipeline(key, vs, ps);
      }
      g.pipelines.emplace(key, pso);
      return pso.Get();
    }

    void BuildPipelineDesc(const PipelineKey &key, const CompiledShader *vs, const CompiledShader *ps,
                           D3D12_GRAPHICS_PIPELINE_STATE_DESC &d)
    {
      d = {};
      d.pRootSignature = g.root_signature.Get();
      d.VS = {vs->bytecode.data(), vs->bytecode.size()};
      if (ps)
      {
        d.PS = {ps->bytecode.data(), ps->bytecode.size()};
      }
      if (key.rect_gs)
      {
        d.GS = {g.rect_gs.data(), g.rect_gs.size()};
      }
      d.BlendState.IndependentBlendEnable = TRUE;
      for (uint32_t i = 0; i < 4; ++i)
      {
        auto &rt = d.BlendState.RenderTarget[i];
        rt.RenderTargetWriteMask = key.write_mask[i];
        reg::RB_BLENDCONTROL b;
        b.value = key.blend[i];
        if (key.blend[i])
        {
          rt.BlendEnable = TRUE;
          rt.SrcBlend = Blend(b.color_srcblend, false);
          rt.DestBlend = Blend(b.color_destblend, false);
          rt.BlendOp = BlendOp(b.color_comb_fcn);
          rt.SrcBlendAlpha = Blend(b.alpha_srcblend, true);
          rt.DestBlendAlpha = Blend(b.alpha_destblend, true);
          rt.BlendOpAlpha = BlendOp(b.alpha_comb_fcn);
        }
      }
      d.SampleMask = UINT_MAX;
      reg::PA_SU_SC_MODE_CNTL mode;
      mode.value = key.raster;
      auto &rs = d.RasterizerState;
      rs.FillMode = D3D12_FILL_MODE_SOLID;
      rs.CullMode = D3D12_CULL_MODE_NONE;
      // Rectangle lists are not polygons for culling and facing (like in the
      // SDK's IsPrimitivePolygonal): D3D draws them with whatever cull mode the
      // previous draws left (e.g. the full screen depth restore after the scene
      // resolve), and they always count as front facing.
      if (key.topology == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE && !key.rect_gs)
      {
        if (mode.cull_front && !mode.cull_back)
        {
          rs.CullMode = D3D12_CULL_MODE_FRONT;
        }
        else if (mode.cull_back && !mode.cull_front)
        {
          rs.CullMode = D3D12_CULL_MODE_BACK;
        }
      }
      rs.FrontCounterClockwise = mode.face ? FALSE : TRUE;
      rs.DepthClipEnable = (key.raster >> 31) ? FALSE : TRUE;
      rs.SlopeScaledDepthBias = key.depth_bias_slope;
      reg::RB_DEPTHCONTROL dc;
      dc.value = key.depth_control;
      auto &ds = d.DepthStencilState;
      if (key.ds_format)
      {
        ds.DepthEnable = dc.z_enable;
        ds.DepthWriteMask = dc.z_write_enable ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        ds.DepthFunc = Compare(dc.zfunc);
        ds.StencilEnable = dc.stencil_enable;
        ds.StencilReadMask = uint8_t(key.stencil_masks);
        ds.StencilWriteMask = uint8_t(key.stencil_masks >> 8);
        ds.FrontFace = {StencilOp(dc.stencilfail), StencilOp(dc.stencilzfail), StencilOp(dc.stencilzpass),
                        Compare(dc.stencilfunc)};
        if (dc.backface_enable && !key.rect_gs)
        {
          ds.BackFace = {StencilOp(dc.stencilfail_bf), StencilOp(dc.stencilzfail_bf),
                         StencilOp(dc.stencilzpass_bf), Compare(dc.stencilfunc_bf)};
        }
        else
        {
          ds.BackFace = ds.FrontFace;
        }
        d.DSVFormat = DXGI_FORMAT(key.ds_format);
      }
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE(key.topology);
      for (uint32_t i = 0; i < 4; ++i)
      {
        if (key.rt_formats[i])
        {
          d.NumRenderTargets = i + 1;
          d.RTVFormats[i] = DXGI_FORMAT(key.rt_formats[i]);
        }
      }
      d.SampleDesc.Count = key.samples;
    }

    // ------------------------------------------------------------ Pipeline storage

    // Reload shader variants before the guest starts drawing. ShaderCache
    // prepares them on its workers, and completed shaders feed the PSO worker.
    constexpr uint32_t kStorageMagic = 0x50324F41; // "AO2P"
    constexpr uint32_t kStorageVersion = 1;

    uint64_t StoredShaderId(uint8_t type, uint64_t hash, uint64_t modification)
    {
      return (hash ^ (uint64_t(type) << 63)) * 0x9E3779B97F4A7C15ull ^ modification;
    }

    uint64_t StoredPipelineId(const State::StoredPipeline &p)
    {
      const uint8_t *b = reinterpret_cast<const uint8_t *>(&p);
      uint64_t h = 0xCBF29CE484222325ull;
      for (size_t i = 0; i < sizeof(p); ++i)
      {
        h = (h ^ b[i]) * 0x100000001B3ull;
      }
      return h;
    }

    bool OpenStorageForAppend()
    {
      if (g.storage)
      {
        return true;
      }
      std::error_code ec;
      std::filesystem::create_directories("shader_cache", ec);
      bool fresh = !std::filesystem::exists(g.storage_path, ec) || std::filesystem::file_size(g.storage_path, ec) == 0;
      g.storage = std::fopen(g.storage_path, "ab");
      if (g.storage && fresh)
      {
        uint32_t header[3] = {kStorageMagic, kStorageVersion, uint32_t(sizeof(PipelineKey))};
        std::fwrite(header, sizeof(header), 1, g.storage);
      }
      return g.storage != nullptr;
    }

    void RecordShader(const CompiledShader *cs)
    {
      const auto &shader = *cs->shader;
      uint8_t type = uint8_t(shader.type());
      if (!g.stored_shaders.insert(StoredShaderId(type, shader.ucode_data_hash(), cs->modification)).second)
      {
        return;
      }
      uint32_t count = uint32_t(shader.ucode_data().size());
      uint64_t hash = shader.ucode_data_hash(), modification = cs->modification;
      std::fputc('S', g.storage);
      std::fputc(type, g.storage);
      std::fwrite(&hash, 8, 1, g.storage);
      std::fwrite(&modification, 8, 1, g.storage);
      std::fwrite(&count, 4, 1, g.storage);
      std::vector<uint32_t> be(shader.ucode_data());
      for (uint32_t &v : be)
      {
        v = __builtin_bswap32(v);
      }
      std::fwrite(be.data(), 4, count, g.storage);
    }

    void RecordPipeline(const PipelineKey &key, const CompiledShader *vs, const CompiledShader *ps)
    {
      if (!g.storage_loaded)
      {
        return; // not before the stored set is known (no duplicates)
      }
      State::StoredPipeline sp = {};
      sp.vs_hash = vs->shader->ucode_data_hash();
      sp.vs_modification = vs->modification;
      sp.ps_hash = ps ? ps->shader->ucode_data_hash() : 0;
      sp.ps_modification = ps ? ps->modification : 0;
      sp.key = key;
      sp.key.vs = sp.key.ps = nullptr;
      // A new combination of previously recorded shaders must open the
      // file too. RecordShader skips both writes in that case.
      const auto id = StoredPipelineId(sp);
      if (g.stored_pipelines.contains(id) || !OpenStorageForAppend())
      {
        return;
      }
      g.stored_pipelines.insert(id);
      RecordShader(vs);
      if (ps)
      {
        RecordShader(ps);
      }
      std::fputc('P', g.storage);
      std::fwrite(&sp, sizeof(sp), 1, g.storage);
      std::fflush(g.storage);
    }

    void LoadStorage(ShaderCache &shaders, const std::filesystem::path &path, bool learned,
                     std::unordered_set<uint64_t> *extraShaders = nullptr,
                     std::unordered_set<uint64_t> *extraPipelines = nullptr)
    {
      FILE *f = nullptr;
      if (_wfopen_s(&f, path.c_str(), L"rb"))
      {
        return;
      }
      uint32_t header[3] = {};
      bool valid = std::fread(header, sizeof(header), 1, f) == 1 && header[0] == kStorageMagic &&
                   header[1] == kStorageVersion && header[2] == sizeof(PipelineKey);
      while (valid)
      {
        int tag = std::fgetc(f);
        if (tag == 'S')
        {
          State::StoredShader st;
          int type = std::fgetc(f);
          uint32_t count = 0;
          if ((type != int(xenos::ShaderType::kVertex) && type != int(xenos::ShaderType::kPixel)) ||
              std::fread(&st.hash, 8, 1, f) != 1 || std::fread(&st.modification, 8, 1, f) != 1 ||
              std::fread(&count, 4, 1, f) != 1 || count == 0 || count > 65536)
          {
            break;
          }
          st.type = uint8_t(type);
          st.dwords.resize(count);
          if (std::fread(st.dwords.data(), 4, count, f) != count)
          {
            break;
          }
          const uint64_t id = StoredShaderId(st.type, st.hash, st.modification);
          if (extraShaders) extraShaders->insert(id);
          if (learned)
          {
            g.stored_shaders.insert(id);
          }
          if (!g.prewarm_compiled.contains(id))
          {
            g.prewarm_compiled.emplace(id, shaders.Get(xenos::ShaderType(st.type), st.dwords.data(),
                                                      count, st.hash, st.modification));
          }
        }
        else if (tag == 'P')
        {
          State::StoredPipeline sp;
          if (std::fread(&sp, sizeof(sp), 1, f) != 1)
          {
            break;
          }
          const auto id = StoredPipelineId(sp);
          if (extraPipelines ? (!g.stored_pipelines.contains(id) && extraPipelines->insert(id).second)
                             : g.stored_pipelines.insert(id).second)
          {
            g.prewarm_pipelines.push_back(sp);
          }
        }
        else
        {
          break;
        }
      }
      std::fclose(f);
      if (!valid && learned)
      {
        // Another layout: start over.
        std::error_code ec;
        std::filesystem::remove(path, ec);
      }
    }

    unsigned BackgroundPsoThreads()
    {
      return std::thread::hardware_concurrency() >= 8 ? 2u : 1u;
    }

    void PsoThreadMain(bool drain)
    {
      for (;;)
      {
        State::PsoJob job;
        {
          std::unique_lock lock(g.pso_mutex);
          if (drain && g.pso_jobs.empty())
            return;
          g.pso_cv.wait(lock, [] { return !g.draw_pso_jobs.empty() || !g.pso_jobs.empty(); });
          auto &queue = g.draw_pso_jobs.empty() ? g.pso_jobs : g.draw_pso_jobs;
          job = queue.front();
          g.catalog_jobs.erase(job.key);
          queue.pop_front();
        }
        ComPtr<ID3D12PipelineState> pso;
        if (FAILED(g.device->CreateGraphicsPipelineState(&job.desc, IID_PPV_ARGS(&pso))))
        {
          pso = nullptr;
        }
        std::lock_guard lock(g.pso_mutex);
        g.pso_done.emplace_back(job.key, std::move(pso));
        g.pso_results_ready.store(true, std::memory_order_release);
      }
    }

    void CollectPipelines()
    {
      // Keep disk writes and driver object releases out of the worker lock.
      static decltype(g.pso_done) completed;
      {
        std::lock_guard lock(g.pso_mutex);
        completed.swap(g.pso_done);
        g.pso_results_ready.store(false, std::memory_order_relaxed);
      }
      for (auto &done : completed)
      {
        const auto queued = g.pso_queued.extract(done.first);
        if (g.pipelines.find(done.first) != g.pipelines.end())
        {
          continue;
        }
        auto *vs = static_cast<const CompiledShader *>(done.first.vs);
        auto *ps = static_cast<const CompiledShader *>(done.first.ps);
        if (!done.second)
        {
          NativeLog("pipeline creation failed (background) vs=%016llX ps=%016llX\n",
                    (unsigned long long)vs->shader->ucode_data_hash(),
                    ps ? (unsigned long long)ps->shader->ucode_data_hash() : 0ull);
        }
        // Only a draw in this mode can teach its cache a new pipeline.
        // Joint startup also builds PSOs belonging exclusively to Versus.
        else if (g.storage_loaded && queued && queued.mapped())
        {
          RecordPipeline(done.first, vs, ps);
        }
        g.pipelines.emplace(done.first, std::move(done.second));
        ++g.prewarm_created;
      }
      completed.clear();
    }

    // Once per frame, hand off PSOs whose shaders are ready and collect results.
    void PrewarmStep(const ShaderCache *background)
    {
      if (background && g.prewarm_frame == g.frame_number)
      {
        return;
      }
      g.prewarm_frame = g.frame_number;
      CollectPipelines();
      if (g.defer_catalog)
      {
        // The curtain fades out on menu detection, with its own timeout.
        // Explicit blocking precompilation must always be able to drain.
        if (background && ao2::mp::TransitionVisible() &&
            std::chrono::steady_clock::now() - g.prewarm_start < std::chrono::seconds(8))
          return;
        g.defer_catalog = false;
        NativeLog("mode switch: resuming catalog after %.3f s, %zu pipelines ready\n",
                  std::chrono::duration<double>(std::chrono::steady_clock::now() - g.prewarm_start).count(),
                  g.pipelines.size());
      }
      if (g.waiting_pipelines.empty())
      {
        if (!g.prewarm_logged && g.pso_queued.empty() && !g.prewarm_compiled.empty() &&
            std::none_of(g.prewarm_compiled.begin(), g.prewarm_compiled.end(),
                         [](const auto &item) { return item.second->pending(); }))
        {
          g.prewarm_logged = true;
          NativeLog("pipeline storage: prepared %zu shaders, %u pipelines in %.1f s\n", g.prewarm_compiled.size(),
                    g.prewarm_created,
                    std::chrono::duration<double>(std::chrono::steady_clock::now() - g.prewarm_start).count());
        }
        return;
      }
      // Drain completed PSOs every frame, but only rescan the remaining
      // catalog when a shader has finished. Sample before scanning so a
      // completion during this pass will trigger another pass next frame.
      if (background)
      {
        const auto finished = background->finished_jobs();
        if (finished == g.prewarm_scanned_jobs)
          return;
        g.prewarm_scanned_jobs = finished;
      }
      // Compact only indices. Keep the resolved keys stable, even while
      // most shaders are still compiling on a cold cache.
      size_t kept = 0;
      for (uint32_t index : g.waiting_pipelines)
      {
        const PipelineKey &key = g.prewarm_pipelines[index].key;
        auto *vs = static_cast<const CompiledShader *>(key.vs);
        auto *ps = static_cast<const CompiledShader *>(key.ps);
        if (vs->pending() || (ps && ps->pending()))
        {
          g.waiting_pipelines[kept++] = index;
          continue;
        }
        if (vs->ok() && (!ps || ps->ok()) && !g.pipelines.contains(key))
          QueuePipeline(key, vs, ps, false);
      }
      g.waiting_pipelines.resize(kept);
      if (!kept)
        g.prewarm_pipelines.clear();
    }

    // Hands a pipeline to the background thread (once).
    void QueuePipeline(const PipelineKey &key, const CompiledShader *vs, const CompiledShader *ps, bool draw)
    {
      auto [entry, added] = g.pso_queued.emplace(key, draw);
      if (!added)
      {
        if (draw && !entry->second)
        {
          entry->second = true;
          std::lock_guard lock(g.pso_mutex);
          auto it = g.catalog_jobs.find(key);
          if (it != g.catalog_jobs.end())
          {
            g.draw_pso_jobs.splice(g.draw_pso_jobs.end(), g.pso_jobs, it->second);
            g.catalog_jobs.erase(it);
          }
        }
        return;
      }
      if (draw)
        ++g.frame_pso_queued;
      if (!g.pso_thread_started)
      {
        g.pso_thread_started = true;
        for (unsigned i = 0; i < BackgroundPsoThreads(); ++i)
          std::thread(PsoThreadMain, false).detach();
      }
      State::PsoJob job;
      job.key = key;
      BuildPipelineDesc(key, vs, ps, job.desc);
      {
        std::lock_guard lock(g.pso_mutex);
        if (draw)
          g.draw_pso_jobs.push_back(job);
        else
          g.catalog_jobs.emplace(key, g.pso_jobs.insert(g.pso_jobs.end(), job));
      }
      g.pso_cv.notify_one();
    }

    // ------------------------------------------------------------ Viewport

    struct Viewport
    {
      D3D12_VIEWPORT viewport;
      D3D12_RECT scissor;
      float ndc_scale[3], ndc_offset[3];
    };

    // Port of draw_util::GetHostViewportInfo / GetScissor (no resolution
    // scaling, top-left origin, no reverse Z). `ps_writes_depth`: the host
    // clamps SV_Depth to the viewport's depth range (the guest does not clamp
    // oDepth to it), so the range is applied in the vertex shader instead.
    Viewport ComputeViewport(const RegisterFile &r, uint32_t width, uint32_t height, bool ps_writes_depth,
                             uint32_t depth_pass_height)
    {
      Viewport out = {};
      auto clip = r.Get<reg::PA_CL_CLIP_CNTL>();
      auto vte = r.Get<reg::PA_CL_VTE_CNTL>();
      auto mode = r.Get<reg::PA_SU_SC_MODE_CNTL>();
      auto vtx = r.Get<reg::PA_SU_VTX_CNTL>();
      float scale_xy[2] = {vte.vport_x_scale_ena ? r.F(XE_GPU_REG_PA_CL_VPORT_XSCALE) : 1.0f,
                           vte.vport_y_scale_ena ? r.F(XE_GPU_REG_PA_CL_VPORT_YSCALE) : 1.0f};
      float scale_z = vte.vport_z_scale_ena ? r.F(XE_GPU_REG_PA_CL_VPORT_ZSCALE) : 1.0f;
      float offset_base_xy[2] = {vte.vport_x_offset_ena ? r.F(XE_GPU_REG_PA_CL_VPORT_XOFFSET) : 0.0f,
                                 vte.vport_y_offset_ena ? r.F(XE_GPU_REG_PA_CL_VPORT_YOFFSET) : 0.0f};
      float offset_z = vte.vport_z_offset_ena ? r.F(XE_GPU_REG_PA_CL_VPORT_ZOFFSET) : 0.0f;
      float offset_add_xy[2] = {};
      auto window_offset = r.Get<reg::PA_SC_WINDOW_OFFSET>();
      // Versus draws a full-height depth prepass, then replays geometry into
      // two MSAA color strips. Clipping the projection to each strip changes
      // vertex rounding and can reject the same triangle against its own Z.
      // Keep the depth pass transform, translate the D3D viewport in pixels
      // and leave the scissor in the actual render target's coordinates.
      const bool strip = depth_pass_height > height && !clip.clip_disable && mode.vtx_window_offset_enable &&
                         window_offset.window_y_offset <= 0 && std::abs(scale_xy[1]) * 2.0f > float(height);
      const float strip_y = strip ? float(window_offset.window_y_offset) : 0.0f;
      if (mode.vtx_window_offset_enable)
      {
        offset_add_xy[0] += float(window_offset.window_x_offset);
        offset_add_xy[1] += float(window_offset.window_y_offset) - strip_y;
      }
      if (vtx.pix_center == xenos::PixelCenter::kD3DZero)
      {
        offset_add_xy[0] += 0.5f;
        offset_add_xy[1] += 0.5f;
      }
      uint32_t xy_max[2] = {width, strip ? depth_pass_height : height};
      float z_min = 0.0f, z_max = 1.0f;
      uint32_t vp_offset[2] = {}, vp_extent[2] = {};
      if (clip.clip_disable)
      {
        for (uint32_t i = 0; i < 2; ++i)
        {
          vp_extent[i] = xy_max[i];
          float extent = float(xy_max[i]);
          float pixels_to_ndc = 2.0f / extent;
          out.ndc_scale[i] = scale_xy[i] * pixels_to_ndc;
          out.ndc_offset[i] = (offset_base_xy[i] - extent * 0.5f + offset_add_xy[i]) * pixels_to_ndc;
        }
        out.ndc_scale[2] = scale_z;
        out.ndc_offset[2] = offset_z;
      }
      else
      {
        for (uint32_t i = 0; i < 2; ++i)
        {
          float offset_axis = offset_base_xy[i] + offset_add_xy[i];
          float scale_abs = std::abs(scale_xy[i]);
          float axis_max = float(xy_max[i]);
          uint32_t a0 = uint32_t(std::clamp(offset_axis - scale_abs, 0.0f, axis_max));
          uint32_t a1 = uint32_t(std::clamp(offset_axis + scale_abs, 0.0f, axis_max));
          uint32_t extent = a1 - a0;
          vp_offset[i] = a0;
          vp_extent[i] = extent;
          if (extent)
          {
            float e = float(extent);
            out.ndc_scale[i] = scale_xy[i] * 2.0f / e;
            out.ndc_offset[i] = (offset_axis - (float(a0) + e * 0.5f)) * 2.0f / e;
          }
          else
          {
            out.ndc_scale[i] = 1.0f;
            out.ndc_offset[i] = 0.0f;
          }
        }
        float host_offset_z, host_scale_z;
        if (clip.dx_clip_space_def)
        {
          host_offset_z = offset_z;
          host_scale_z = scale_z;
          out.ndc_scale[2] = 1.0f;
          out.ndc_offset[2] = 0.0f;
        }
        else
        {
          host_offset_z = offset_z - scale_z;
          host_scale_z = scale_z * 2.0f;
          out.ndc_scale[2] = 0.5f;
          out.ndc_offset[2] = 0.5f;
        }
        z_min = std::clamp(host_offset_z, 0.0f, 1.0f);
        z_max = std::clamp(host_offset_z + host_scale_z, 0.0f, 1.0f);
        if (z_min > z_max)
        {
          std::swap(z_min, z_max);
          out.ndc_scale[2] = -out.ndc_scale[2];
          out.ndc_offset[2] = 1.0f - out.ndc_offset[2];
        }
        if (ps_writes_depth)
        {
          // Host NDC z -> z_min + z * (z_max - z_min) in the shader, viewport 0..1.
          float range = z_max - z_min;
          out.ndc_scale[2] *= range;
          out.ndc_offset[2] = out.ndc_offset[2] * range + z_min;
          z_min = 0.0f;
          z_max = 1.0f;
        }
      }
      // Guest Y points down in NDC like the window, host NDC Y points up
      // (origin_bottom_left in the SDK's GetHostViewportInfo).
      out.ndc_scale[1] = -out.ndc_scale[1];
      out.ndc_offset[1] = -out.ndc_offset[1];
      out.viewport = {float(vp_offset[0]), float(vp_offset[1]) + strip_y, float(vp_extent[0]),
                      float(vp_extent[1]), z_min, z_max};

      auto tl = r.Get<reg::PA_SC_WINDOW_SCISSOR_TL>();
      auto br = r.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
      int32_t x0 = int32_t(tl.tl_x), y0 = int32_t(tl.tl_y), x1 = int32_t(br.br_x), y1 = int32_t(br.br_y);
      if (!tl.window_offset_disable)
      {
        x0 += window_offset.window_x_offset;
        y0 += window_offset.window_y_offset;
        x1 += window_offset.window_x_offset;
        y1 += window_offset.window_y_offset;
      }
      x0 = std::clamp(x0, 0, int32_t(width));
      x1 = std::clamp(x1, 0, int32_t(width));
      y0 = std::clamp(y0, 0, int32_t(height));
      y1 = std::clamp(y1, 0, int32_t(height));
      out.scissor = {x0, y0, std::max(x0, x1), std::max(y0, y1)};
      return out;
    }

    // Pixel extent of small rectangle-list draws: D3D's clears and other
    // helpers set the viewport and scissor to the whole EDRAM surface, only
    // the vertices tell what is actually covered. Only for vertex shaders
    // that export the fetched x/y unchanged (w = 1); others (e.g. a depth
    // restore that turns 0..1 texture coordinates into the position) cover
    // the viewport and scissor.
    bool RectListExtent(const RegisterFile &r, const CompiledShader *vs, const DrawPacket &d, const Viewport &vp,
                        D3D12_RECT &out)
    {
      if (d.prim_type != xenos::PrimitiveType::kRectangleList || d.indexed || !d.index_count || d.index_count > 12)
      {
        return false;
      }
      const auto &pf = vs->position_passthrough;
      if (!pf.valid)
      {
        return false;
      }
      xenos::xe_gpu_vertex_fetch_t fetch;
      std::memcpy(&fetch, &r.v[0x4800 + pf.fetch_constant * 2], sizeof(fetch));
      uint32_t base = (fetch.address << 2) & 0x1FFFFFFF;
      uint32_t stride = pf.stride * 4;
      uint32_t first = r.v[XE_GPU_REG_VGT_INDX_OFFSET];
      if (!stride || !IsGuestPhysicalReadable(base + (first + 0) * stride, stride * d.index_count))
      {
        return false;
      }
      float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
      for (uint32_t i = 0; i < d.index_count; ++i)
      {
        const uint8_t *p = Mem()->TranslatePhysical(base + (first + i) * stride + uint32_t(pf.offset) * 4);
        float xy[2];
        for (uint32_t c = 0; c < 2; ++c)
        {
          uint32_t raw;
          std::memcpy(&raw, p + c * 4, 4);
          raw = SwapEndian(raw, fetch.endian);
          std::memcpy(&xy[c], &raw, 4);
        }
        float nx = xy[0] * vp.ndc_scale[0] + vp.ndc_offset[0];
        float ny = xy[1] * vp.ndc_scale[1] + vp.ndc_offset[1];
        float px = vp.viewport.TopLeftX + (nx * 0.5f + 0.5f) * vp.viewport.Width;
        float py = vp.viewport.TopLeftY + (0.5f - ny * 0.5f) * vp.viewport.Height;
        x0 = std::min(x0, px);
        y0 = std::min(y0, py);
        x1 = std::max(x1, px);
        y1 = std::max(y1, py);
      }
      if (!(x0 <= x1 && y0 <= y1) || std::abs(x0) > 65536.0f || std::abs(y1) > 65536.0f)
      {
        return false;
      }
      out.left = std::max<LONG>(LONG(std::floor(x0)), vp.scissor.left);
      out.top = std::max<LONG>(LONG(std::floor(y0)), vp.scissor.top);
      out.right = std::min<LONG>(LONG(std::ceil(x1)), vp.scissor.right);
      out.bottom = std::min<LONG>(LONG(std::ceil(y1)), vp.scissor.bottom);
      return true;
    }

    // Values written by D3D's clear rectangles (VS A6266DE8, in this game
    // EE89AEA4: position xyz at dword 0, color at dword 3 of each vertex;
    // PS 5C92B939 / 5BE83A44 outputs the color, or no PS for depth/stencil
    // clears), when all vertices agree.
    constexpr uint64_t kD3DClearVS[] = {0xA6266DE8A68D98CCull, 0xEE89AEA4D8D9836Cull};
    constexpr uint64_t kD3DClearPS[] = {0x5C92B939D26FC5C0ull, 0x5BE83A44992757E0ull};

    bool IsD3DClear(const uint64_t (&hashes)[2], uint64_t hash)
    {
      return hash == hashes[0] || hash == hashes[1];
    }

    struct ClearDrawValues
    {
      bool vertices_ok = false, depth_ok = false, color_ok = false;
      float z = 0.0f;
      float color[4] = {};
      float Depth(const Viewport &vp) const
      {
        float ndc = z * vp.ndc_scale[2] + vp.ndc_offset[2];
        float lo = std::min(vp.viewport.MinDepth, vp.viewport.MaxDepth), hi = std::max(vp.viewport.MinDepth,
                                                                                     vp.viewport.MaxDepth);
        return std::clamp(vp.viewport.MinDepth + ndc * (vp.viewport.MaxDepth - vp.viewport.MinDepth), lo, hi);
      }
    };

    void GetClearDrawValues(const RegisterFile &r, const CompiledShader *vs, const CompiledShader *ps,
                            const DrawPacket &d, const Viewport &vp, ClearDrawValues &out)
    {
      out = {};
      const auto &pf = vs->position_passthrough;
      if (!IsD3DClear(kD3DClearVS, vs->shader->ucode_data_hash()) || !pf.valid || pf.stride < 7 ||
          (ps && !IsD3DClear(kD3DClearPS, ps->shader->ucode_data_hash())) || d.indexed || !d.index_count || d.index_count > 12)
      {
        return;
      }
      xenos::xe_gpu_vertex_fetch_t fetch;
      std::memcpy(&fetch, &r.v[0x4800 + pf.fetch_constant * 2], sizeof(fetch));
      uint32_t base = (fetch.address << 2) & 0x1FFFFFFF;
      uint32_t stride = pf.stride * 4;
      uint32_t first = r.v[XE_GPU_REG_VGT_INDX_OFFSET];
      if (!IsGuestPhysicalReadable(base + first * stride, stride * d.index_count))
      {
        return;
      }
      uint32_t words[12][7];
      for (uint32_t i = 0; i < d.index_count; ++i)
      {
        const uint8_t *p = Mem()->TranslatePhysical(base + (first + i) * stride);
        for (uint32_t k = 0; k < 7; ++k)
        {
          uint32_t raw;
          std::memcpy(&raw, p + k * 4, 4);
          words[i][k] = SwapEndian(raw, fetch.endian);
        }
      }
      out.vertices_ok = true;
      out.depth_ok = out.color_ok = true;
      for (uint32_t i = 1; i < d.index_count; ++i)
      {
        out.depth_ok &= words[i][2] == words[0][2];
        for (uint32_t k = 3; k < 7; ++k)
        {
          out.color_ok &= words[i][k] == words[0][k];
        }
      }
      std::memcpy(&out.z, &words[0][2], 4);
      std::memcpy(out.color, &words[0][3], 16);
      out.color_ok &= ps != nullptr;
    }

    // ------------------------------------------------------------ Indices

    // Primitive types the host draws as is: vertex k of the draw is guest
    // index k (fetched by the vertex shader for indexed draws).
    D3D12_PRIMITIVE_TOPOLOGY DirectTopology(const DrawPacket &d, const RegisterFile &r, bool &rect)
    {
      rect = false;
      bool reset = d.indexed && r.Get<reg::PA_SU_SC_MODE_CNTL>().multi_prim_ib_ena;
      switch (d.prim_type)
      {
      case xenos::PrimitiveType::kPointList: return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
      case xenos::PrimitiveType::kLineList: return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
      case xenos::PrimitiveType::kTriangleList: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      case xenos::PrimitiveType::kRectangleList: rect = true; return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      case xenos::PrimitiveType::kLineStrip: return reset ? D3D_PRIMITIVE_TOPOLOGY_UNDEFINED : D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
      case xenos::PrimitiveType::kTriangleStrip:
        return reset ? D3D_PRIMITIVE_TOPOLOGY_UNDEFINED : D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
      default: return D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
      }
    }

    // Builds the host index list (uint32) for the draw, converting primitive
    // types D3D12 lacks. Returns the host topology.
    D3D12_PRIMITIVE_TOPOLOGY BuildIndices(const DrawPacket &d, std::vector<uint32_t> &out, bool &rect)
    {
      rect = false;
      uint32_t n = d.index_count;
      std::vector<uint32_t> src(n);
      if (d.indexed)
      {
        const uint8_t *p = Mem()->TranslatePhysical(d.index_base);
        bool is32 = d.index_format == xenos::IndexFormat::kInt32;
        uint32_t available = d.index_words * (is32 ? 1u : 2u);
        n = std::min(n, available ? available : n);
        src.resize(n);
        for (uint32_t i = 0; i < n; ++i)
        {
          if (is32)
          {
            uint32_t v;
            std::memcpy(&v, p + i * 4, 4);
            switch (d.index_endian)
            {
            case xenos::Endian::k8in32: v = __builtin_bswap32(v); break;
            case xenos::Endian::k16in32: v = (v >> 16) | (v << 16); break;
            case xenos::Endian::k8in16: v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu); break;
            default: break;
            }
            src[i] = v;
          }
          else
          {
            uint16_t v;
            std::memcpy(&v, p + i * 2, 2);
            if (d.index_endian == xenos::Endian::k8in16 || d.index_endian == xenos::Endian::k8in32)
            {
              v = uint16_t((v >> 8) | (v << 8));
            }
            src[i] = v;
          }
        }
      }
      else
      {
        for (uint32_t i = 0; i < n; ++i)
        {
          src[i] = i;
        }
      }
      out.clear();
      switch (d.prim_type)
      {
      case xenos::PrimitiveType::kPointList:
        out = std::move(src);
        return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
      case xenos::PrimitiveType::kLineList:
        out = std::move(src);
        return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
      case xenos::PrimitiveType::kLineStrip:
        out = std::move(src);
        return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
      case xenos::PrimitiveType::kTriangleList:
        out = std::move(src);
        return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      case xenos::PrimitiveType::kTriangleStrip:
        out = std::move(src);
        return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
      case xenos::PrimitiveType::kTriangleFan:
      case xenos::PrimitiveType::kPolygon:
        for (uint32_t i = 2; i < n; ++i)
        {
          out.insert(out.end(), {src[0], src[i - 1], src[i]});
        }
        return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      case xenos::PrimitiveType::kQuadList:
        for (uint32_t i = 0; i + 3 < n; i += 4)
        {
          out.insert(out.end(), {src[i], src[i + 1], src[i + 2], src[i], src[i + 2], src[i + 3]});
        }
        return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      case xenos::PrimitiveType::kQuadStrip:
        for (uint32_t i = 0; i + 3 < n; i += 2)
        {
          out.insert(out.end(), {src[i], src[i + 1], src[i + 3], src[i], src[i + 3], src[i + 2]});
        }
        return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      case xenos::PrimitiveType::kRectangleList:
        rect = true;
        out = std::move(src);
        return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      default:
        return D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
      }
    }

    D3D12_PRIMITIVE_TOPOLOGY_TYPE TopologyType(D3D12_PRIMITIVE_TOPOLOGY t)
    {
      switch (t)
      {
      case D3D_PRIMITIVE_TOPOLOGY_POINTLIST: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
      case D3D_PRIMITIVE_TOPOLOGY_LINELIST:
      case D3D_PRIMITIVE_TOPOLOGY_LINESTRIP: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
      default: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      }
    }

    // ------------------------------------------------------------ Textures

    // Submits the open command list, waits for the GPU and reopens the list on
    // the same frame resources (used when per-frame rings run out mid-frame).
    void FlushAndWait()
    {
      if (g.list_open)
      {
        if (CloseList())
        {
          ID3D12CommandList *lists[] = {g.list.Get()};
          g.queue->ExecuteCommandLists(1, lists);
        }
        g.list_open = false;
      }
      WaitIdle();
      CurrentFrame().fence_value = 0;
      ++g.flushes;
      g_flush_serial.fetch_add(1, std::memory_order_relaxed);
      BeginFrameIfNeeded();
    }

    uint64_t TextureKey(const GuestTextureDesc &d)
    {
      struct
      {
        uint32_t base_page, mip_page, width, height, depth, min_level, max_level, misc;
      } k = {d.base_page,
             d.mip_page,
             d.width,
             d.height,
             d.depth_or_array_size,
             d.min_level,
             d.max_level,
             uint32_t(d.format) | (uint32_t(d.fetch.endianness) << 6) | (uint32_t(d.fetch.tiled) << 8) |
                 (uint32_t(d.fetch.packed_mips) << 9) | (uint32_t(d.dimension) << 10) |
                 (uint32_t(d.fetch.pitch) << 12)};
      return XXH3_64bits(&k, sizeof(k));
    }

    // Empty allocations only. The normal upload/resolve path still supplies
    // all content, views and barriers on first use.
    struct LoadingResource
    {
      D3D12_RESOURCE_DESC desc;
      ComPtr<ID3D12Resource> resource;
    };
    std::vector<LoadingResource> loading_resources;

    ComPtr<ID3D12Resource> TakeLoadingResource(const D3D12_RESOURCE_DESC &desc)
    {
      if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1)
        return {};
      for (auto &entry : loading_resources)
      {
        const auto &d = entry.desc;
        if (d.Width == desc.Width && d.Height == desc.Height && d.MipLevels == desc.MipLevels &&
            d.Format == desc.Format && d.Flags == desc.Flags)
        {
          auto result = std::move(entry.resource);
          if (&entry != &loading_resources.back())
            entry = std::move(loading_resources.back());
          loading_resources.pop_back();
          return result;
        }
      }
      return {};
    }

    bool CreateTextureResource(CachedTexture &t)
    {
      const GuestTextureDesc &d = t.desc;
      const HostTextureFormat &host = *t.host;
      D3D12_RESOURCE_DESC rd = {};
      bool is_3d = d.dimension == xenos::DataDimension::k3D;
      rd.Dimension = is_3d ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      uint32_t align = host.host_block;
      rd.Width = (HostLevelWidth(d, 0) + align - 1) / align * align;
      rd.Height = (HostLevelHeight(d, 0) + align - 1) / align * align;
      rd.DepthOrArraySize = uint16_t(is_3d ? std::max(d.depth_or_array_size >> d.min_level, 1u)
                                           : d.depth_or_array_size);
      t.mip_levels = d.max_level - d.min_level + 1;
      rd.MipLevels = uint16_t(t.mip_levels);
      rd.Format = host.resource;
      rd.SampleDesc.Count = 1;
      D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
      t.state = D3D12_RESOURCE_STATE_COPY_DEST;
      ++g.resources_created;
      auto create_start = std::chrono::steady_clock::now();
      HRESULT hr = S_OK;
      if (REXCVAR_GET(ao2_native_gpu_placed_textures))
      {
        t.resource = TakeLoadingResource(rd);
        if (!t.resource)
          t.resource = CreatePlacedTexture(rd, t.state);
      }
      if (!t.resource)
      {
        hr = g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, t.state, nullptr,
                                               IID_PPV_ARGS(&t.resource));
      }
      g.frame_create_ns += Elapsed(create_start);
      if (FAILED(hr))
      {
        NativeLog("texture creation failed (0x%08X): fmt %u %ux%ux%u levels %u\n", unsigned(hr),
                  unsigned(d.format), unsigned(rd.Width), rd.Height, rd.DepthOrArraySize, t.mip_levels);
        return false;
      }
      t.array_size = is_3d ? 1 : d.depth_or_array_size;
      t.depth = is_3d ? rd.DepthOrArraySize : 1;
      return true;
    }

    // Texture conversions on worker threads (ao2_native_gpu_upload_threads):
    // UploadTexture records the copies at once and hands the conversion of
    // the guest data into upload memory to the pool; everything converted
    // must be there before the GPU sees the list, so CloseList waits for the
    // pool. A teleport's 100-250 new textures (15-35 ms on the command
    // thread) are converted side by side.
    struct ConvertJob
    {
      GuestTextureDesc desc;
      struct Sub
      {
        uint32_t level, slice, row_pitch, slice_pitch, rows, row_bytes, depth;
        uint8_t *dst;
      };
      std::vector<Sub> subs;
      bool padded = false;
    };
    void RunConvertJob(const ConvertJob &job)
    {
      for (const ConvertJob::Sub &s : job.subs)
      {
        if (job.padded)
        {
          std::memset(s.dst, 0, size_t(s.slice_pitch) * s.depth);
        }
        LoadGuestSubresource(job.desc, s.level, s.slice, s.dst, s.row_pitch, s.slice_pitch, s.rows, s.row_bytes);
      }
    }
    struct ConvertPool
    {
      std::mutex mutex;
      std::condition_variable work, done;
      std::deque<std::unique_ptr<ConvertJob>> queue;
      uint32_t busy = 0; // jobs queued or running
      std::vector<std::thread> threads;
      bool started = false;
    } g_convert;

    uint32_t ConvertThreads()
    {
      static const uint32_t n = [] {
        int32_t want = REXCVAR_GET(ao2_native_gpu_upload_threads);
        uint32_t cores = std::max(std::thread::hardware_concurrency(), 2u);
        return want > 0 ? uint32_t(std::min(want, 16)) : std::clamp(cores / 2, 1u, 6u);
      }();
      return n;
    }

    void ConvertWorker()
    {
      for (;;)
      {
        std::unique_ptr<ConvertJob> job;
        {
          std::unique_lock lock(g_convert.mutex);
          g_convert.work.wait(lock, [] { return !g_convert.queue.empty(); });
          job = std::move(g_convert.queue.front());
          g_convert.queue.pop_front();
        }
        RunConvertJob(*job);
        {
          std::lock_guard lock(g_convert.mutex);
          if (--g_convert.busy == 0)
          {
            g_convert.done.notify_all();
          }
        }
      }
    }

    void QueueConvert(std::unique_ptr<ConvertJob> job)
    {
      if (ConvertThreads() <= 1)
      {
        RunConvertJob(*job);
        return;
      }
      std::lock_guard lock(g_convert.mutex);
      if (!g_convert.started)
      {
        g_convert.started = true;
        for (uint32_t i = 0; i < ConvertThreads(); ++i)
        {
          g_convert.threads.emplace_back(ConvertWorker);
          SetThreadDescription(g_convert.threads.back().native_handle(), L"Native GPU texture convert");
          g_convert.threads.back().detach();
        }
      }
      ++g_convert.busy;
      g_convert.queue.push_back(std::move(job));
      g_convert.work.notify_one();
    }

    bool ConversionsPending()
    {
      std::lock_guard lock(g_convert.mutex);
      return g_convert.busy != 0;
    }

    // Before the GPU may read the upload memory: every queued conversion done.
    void WaitConversions()
    {
      std::unique_lock lock(g_convert.mutex);
      if (!g_convert.busy)
      {
        return;
      }
      auto start = std::chrono::steady_clock::now();
      g_convert.done.wait(lock, [] { return g_convert.busy == 0; });
      uint64_t ns = Elapsed(start);
      g.frame_convert_ns += ns;
      g.frame_upload_ns += ns;
      g.time_upload_ns += ns;
    }

    // Converts the guest data into upload memory and records the copies.
    bool UploadTexture(CachedTexture &t)
    {
      D3D12_RESOURCE_DESC rd = t.resource->GetDesc();
      uint32_t subresources = t.mip_levels * t.array_size;
      g.footprints.resize(subresources);
      g.footprint_rows.resize(subresources);
      g.footprint_row_bytes.resize(subresources);
      UINT64 total = 0;
      g.device->GetCopyableFootprints(&rd, 0, subresources, 0, g.footprints.data(), g.footprint_rows.data(),
                                      g.footprint_row_bytes.data(), &total);
      void *mapped = nullptr;
      D3D12_GPU_VIRTUAL_ADDRESS gpu = Upload(nullptr, total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, &mapped);
      if (!gpu && total <= kUploadSize / 2)
      {
        auto wait_start = std::chrono::steady_clock::now();
        FlushAndWait();
        g.frame_ring_wait_ns += Elapsed(wait_start);
        ++g.frame_ring_waits;
        gpu = Upload(nullptr, total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, &mapped);
      }
      if (!gpu)
      {
        return false;
      }
      uint64_t base_offset = gpu - CurrentFrame().upload->GetGPUVirtualAddress();
      bool padded = t.host->host_block > 1;
      auto convert_start = std::chrono::steady_clock::now();
      ++g.frame_uploads;
      g.frame_upload_bytes += total;
      Transition(t.resource.Get(), t.state, D3D12_RESOURCE_STATE_COPY_DEST);
      auto job = std::make_unique<ConvertJob>();
      job->desc = t.desc;
      job->padded = padded;
      job->subs.reserve(size_t(t.array_size) * t.mip_levels);
      for (uint32_t slice = 0; slice < t.array_size; ++slice)
      {
        for (uint32_t level = 0; level < t.mip_levels; ++level)
        {
          uint32_t sub = level + slice * t.mip_levels;
          D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = g.footprints[sub];
          uint8_t *dst = static_cast<uint8_t *>(mapped) + fp.Offset;
          uint32_t rows = g.footprint_rows[sub];
          uint32_t slice_pitch = fp.Footprint.RowPitch * rows;
          job->subs.push_back({level, slice, fp.Footprint.RowPitch, slice_pitch, rows,
                               uint32_t(g.footprint_row_bytes[sub]), fp.Footprint.Depth, dst});
          fp.Offset += base_offset;
          D3D12_TEXTURE_COPY_LOCATION dl = {t.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
          dl.SubresourceIndex = sub;
          D3D12_TEXTURE_COPY_LOCATION sl = {CurrentFrame().upload.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
          sl.PlacedFootprint = fp;
          GpuMark(kGpuUpload);
          Crumb("texture upload", uint64_t(t.resource.Get()), sub, fp.Footprint.Width, fp.Footprint.Height);
          g.list->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
        }
      }
      Transition(t.resource.Get(), t.state, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
      QueueConvert(std::move(job));
      g.frame_convert_ns += Elapsed(convert_start);
      g.texture_upload_bytes += total;
      ++g.texture_uploads;
      return true;
    }

    // Our picture (RGBA8, straight alpha) as the texture's resource, with mips.
    bool CreateReplacedTexture(CachedTexture &t, const std::shared_ptr<const ao2::prompts::Picture> &source)
    {
      // Input generation changes can leave this particular atlas unchanged.
      // The CPU cache returns immutable pictures. Don't pin evicted entries.
      if (t.replaced && t.uploaded_prompt.lock() == source)
        return true;
      DeferRelease(std::move(t.resource));
      const auto &picture = *source;
      const auto start = std::chrono::steady_clock::now();
      t.host = &GetHostTextureFormat(xenos::TextureFormat::k_8_8_8_8);
      const auto &levels = picture.levels;
      const auto width = picture.width, height = picture.height;
      // The title, menu and HUD use the same immutable key sheets at
      // different guest addresses. Keep just two large variants (menu and
      // gameplay). Original guest textures are never written into these.
      struct Sheet
      {
        std::weak_ptr<const ao2::prompts::Picture> picture;
        ComPtr<ID3D12Resource> resource;
      };
      static Sheet sheets[2];
      const bool large = width == 4096 && height == 2048;
      if (large)
      {
        for (auto &sheet : sheets)
        {
          if (sheet.picture.lock() != source)
            continue;
          t.resource = sheet.resource;
          t.state = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
          t.mip_levels = uint32_t(levels.size());
          t.array_size = t.depth = 1;
          t.replaced = t.loaded = true;
          t.uploaded_prompt = source;
          if (&sheet != &sheets[0])
            std::swap(sheets[0], sheets[1]);
          return true;
        }
      }
      D3D12_RESOURCE_DESC rd = {};
      rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      rd.Width = width;
      rd.Height = height;
      rd.DepthOrArraySize = 1;
      rd.MipLevels = uint16_t(levels.size());
      rd.Format = t.host->resource;
      rd.SampleDesc.Count = 1;
      D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
      t.state = D3D12_RESOURCE_STATE_COPY_DEST;
      ++g.resources_created;
      if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, t.state, nullptr,
                                                   IID_PPV_ARGS(&t.resource))))
      {
        return false;
      }
      t.mip_levels = uint32_t(levels.size());
      t.array_size = 1;
      t.depth = 1;

      uint32_t subresources = t.mip_levels;
      g.footprints.resize(subresources);
      g.footprint_rows.resize(subresources);
      g.footprint_row_bytes.resize(subresources);
      UINT64 total = 0;
      g.device->GetCopyableFootprints(&rd, 0, subresources, 0, g.footprints.data(), g.footprint_rows.data(),
                                      g.footprint_row_bytes.data(), &total);
      void *mapped = nullptr;
      D3D12_GPU_VIRTUAL_ADDRESS gpu = Upload(nullptr, total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, &mapped);
      if (!gpu)
      {
        FlushAndWait();
        gpu = Upload(nullptr, total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, &mapped);
      }
      if (!gpu)
      {
        return false;
      }
      uint64_t base_offset = gpu - CurrentFrame().upload->GetGPUVirtualAddress();
      Transition(t.resource.Get(), t.state, D3D12_RESOURCE_STATE_COPY_DEST);
      for (uint32_t level = 0; level < t.mip_levels; ++level)
      {
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp = g.footprints[level];
        const auto level_w = std::max(width >> level, 1u);
        const auto level_h = std::max(height >> level, 1u);
        auto *dst = static_cast<uint8_t *>(mapped) + fp.Offset;
        const size_t row = size_t(level_w) * 4;
        if (fp.Footprint.RowPitch == row)
          std::memcpy(dst, levels[level].data(), row * level_h);
        else
          for (uint32_t y = 0; y < level_h; ++y)
            std::memcpy(dst + size_t(y) * fp.Footprint.RowPitch, levels[level].data() + y * row, row);
        fp.Offset += base_offset;
        D3D12_TEXTURE_COPY_LOCATION dl = {t.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        dl.SubresourceIndex = level;
        D3D12_TEXTURE_COPY_LOCATION sl = {CurrentFrame().upload.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        sl.PlacedFootprint = fp;
        GpuMark(kGpuUpload);
        g.list->CopyTextureRegion(&dl, 0, 0, 0, &sl, nullptr);
      }
      Transition(t.resource.Get(), t.state, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
      if (large)
      {
        DeferRelease(std::move(sheets[1].resource));
        sheets[1] = std::move(sheets[0]);
        sheets[0] = {source, t.resource};
      }
      t.replaced = true;
      t.uploaded_prompt = source;
      t.loaded = true;
      if (REXCVAR_GET(ao2_native_gpu_frame_log))
        NativeLog("prompt upload: frame %llu %ux%u %.1f MB CPU %.2f ms\n",
                  (unsigned long long)g.frame_number, width, height, total / 1048576.0, Elapsed(start) / 1e6);
      return true;
    }

    std::shared_ptr<const ao2::prompts::Picture> ReplacementPicture(CachedTexture &t)
    {
      t.prompt_pending = false;
      const auto &desc = t.desc;
      if (!ao2::prompts::MayBeButton(uint32_t(desc.format), desc.width, desc.height) ||
          !IsGuestPhysicalReadable(desc.base_address, desc.base_size))
        return {};
      const uint8_t *data = Mem()->TranslatePhysical(desc.base_address);
      int index = ao2::prompts::PictureOf(uint32_t(desc.format), desc.width, desc.height, data, desc.base_size);
      if (index < 0)
        return {};
      auto picture = ao2::prompts::BuildPicture(index, data, !g_trace && REXCVAR_GET(ao2_native_gpu_async_pipelines));
      t.prompt_pending = !picture;
      return picture;
    }

    // Returns the host texture for a fetch constant, (re)loaded if the guest
    // memory changed since it was last checked (once per frame).
    CachedTexture *GetTextureSlow(const xenos::xe_gpu_texture_fetch_t &fetch);

    // Split-screen: the guest's own picture of a replaced texture, loaded
    // next to ours (and again when the guest's data changes).
    CachedTexture *GuestPicture(CachedTexture &t)
    {
      if (!t.guest)
      {
        auto own = std::make_unique<CachedTexture>();
        own->desc = t.desc;
        own->host = &GetHostTextureFormat(t.desc.format);
        own->cube = t.cube;
        if (!CreateTextureResource(*own))
        {
          return nullptr;
        }
        own->epoch = t.epoch - 1;
        t.guest = std::move(own);
      }
      CachedTexture &o = *t.guest;
      o.desc.fetch = t.desc.fetch;
      if (!o.loaded || o.epoch != t.epoch)
      {
        const GuestTextureDesc &d = o.desc;
        if (!IsGuestPhysicalReadable(d.base_address, d.base_size) || !IsGuestPhysicalReadable(d.mip_address, d.mip_size))
        {
          return o.loaded ? &o : nullptr;
        }
        o.loaded = UploadTexture(o);
        o.epoch = t.epoch;
      }
      return o.loaded ? &o : nullptr;
    }

    CachedTexture *GetTexture(const xenos::xe_gpu_texture_fetch_t &fetch)
    {
      // Same fetch constant already described and validated this frame.
      uint32_t words[6];
      std::memcpy(words, &fetch, sizeof(words));
      uint64_t fetch_key = XXH3_64bits(words, sizeof(words));
      auto cached = g.fetch_cache.find(fetch_key);
      if (cached != g.fetch_cache.end() && cached->second.frame == g.frame_number &&
          !std::memcmp(cached->second.words, words, sizeof(words)))
      {
        return cached->second.texture;
      }
      CachedTexture *result = GetTextureSlow(fetch);
      if (result && result->validated_frame == g.frame_number)
      {
        if (g.fetch_cache.size() > 16384)
        {
          g.fetch_cache.clear();
        }
        State::FetchCacheEntry &e = g.fetch_cache[fetch_key];
        std::memcpy(e.words, words, sizeof(words));
        e.texture = result;
        e.frame = g.frame_number;
      }
      return result;
    }

    CachedTexture *GetTextureSlow(const xenos::xe_gpu_texture_fetch_t &fetch)
    {
      GuestTextureDesc desc;
      if (!DescribeGuestTexture(fetch, desc))
      {
        return nullptr;
      }
      uint64_t key = TextureKey(desc);
      auto &slot = g.textures[key];
      if (!slot)
      {
        slot = std::make_unique<CachedTexture>();
        slot->desc = desc;
        slot->host = &GetHostTextureFormat(desc.format);
        slot->cube = desc.dimension == xenos::DataDimension::kCube;
        slot->prompts_generation = ao2::prompts::Generation();
        if (auto picture = ReplacementPicture(*slot))
        {
          slot->epoch = g.write_epoch.load(std::memory_order_relaxed);
          slot->checked_epoch = slot->epoch;
          WatchGuestRange(desc.base_address, desc.base_size);
          if (!CreateReplacedTexture(*slot, picture))
          {
            slot->failed = true;
          }
          NativeLog("texture %08X (%ux%u) replaced by our picture (%ux%u)\n", desc.base_address, desc.width,
                    desc.height, picture->width, picture->height);
        }
        else if (!CreateTextureResource(*slot))
        {
          slot->failed = true;
        }
      }
      CachedTexture &t = *slot;
      if (t.failed)
      {
        return nullptr;
      }
      t.desc.fetch = fetch;
      // The button pictures switched between the keys and the controller's
      // buttons: a texture that can be one is looked at again.
      uint32_t prompts_generation = ao2::prompts::Generation();
      bool prompts_switched = t.prompts_generation != prompts_generation;
      if (t.replaced && t.validated_frame != g.frame_number)
      {
        // Ours for as long as the guest's picture is there: memory reused for
        // another texture of the same shape gets that texture.
        t.validated_frame = g.frame_number;
        uint32_t now = g.write_epoch.load(std::memory_order_relaxed);
        if ((t.checked_epoch != now && WrittenSince(desc.base_address, desc.base_size, t.epoch)) || prompts_switched)
        {
          t.prompts_generation = prompts_generation;
          t.epoch = now;
          WatchGuestRange(desc.base_address, desc.base_size);
          auto picture = ReplacementPicture(t);
          if (!picture)
          {
            // Back to the guest's texture, in place (the fetch cache points at it).
            DeferRelease(std::move(t.resource));
            t.replaced = t.loaded = false;
            t.host = &GetHostTextureFormat(desc.format);
            t.validated_frame = UINT64_MAX;
            if (!CreateTextureResource(t))
            {
              t.failed = true;
              return nullptr;
            }
            return GetTextureSlow(fetch);
          }
          // Still ours, drawn again: other keys (a bind, a menu screen's
          // Enter / Esc) or another of the pictures in that memory.
          if (!CreateReplacedTexture(t, picture))
          {
            t.failed = true;
            return nullptr;
          }
        }
        t.checked_epoch = now;
      }
      if (t.replaced)
      {
        return &t;
      }
      if (t.validated_frame != g.frame_number)
      {
        // Once per frame: reload if the CPU wrote to the texture's pages.
        t.validated_frame = g.frame_number;
        uint32_t now = g.write_epoch.load(std::memory_order_relaxed);
        bool reload = !t.loaded;
        if (prompts_switched)
        {
          t.prompts_generation = prompts_generation;
          reload = reload || ao2::prompts::MayBeButton(uint32_t(desc.format), desc.width, desc.height);
        }
        if (!reload && t.checked_epoch != now)
        {
          uint64_t check_start = __rdtsc();
          reload = WrittenSince(desc.base_address, desc.base_size, t.epoch) ||
                   WrittenSince(desc.mip_address, desc.mip_size, t.epoch);
          g.time_hash_ns += TscElapsedNs(check_start);
          t.checked_epoch = now;
        }
        if (reload || t.prompt_pending)
        {
          if (!IsGuestPhysicalReadable(desc.base_address, desc.base_size) ||
              !IsGuestPhysicalReadable(desc.mip_address, desc.mip_size))
          {
            return t.loaded ? &t : nullptr;
          }
          // Polling for a replacement must not advance the original's write
          // epoch: its data has not been reloaded.
          if (reload)
          {
            t.epoch = g.write_epoch.load(std::memory_order_relaxed);
            WatchGuestRange(desc.base_address, desc.base_size);
            WatchGuestRange(desc.mip_address, desc.mip_size);
          }
          // Data that arrived after the texture was first seen can be one we
          // replace (a picture streamed into memory that held something else).
          if (auto picture = ReplacementPicture(t))
          {
            t.checked_epoch = t.epoch;
            if (!CreateReplacedTexture(t, picture))
            {
              t.failed = true;
              return nullptr;
            }
            NativeLog("texture %08X (%ux%u) replaced by our picture (%ux%u)\n", desc.base_address, desc.width,
                      desc.height, picture->width, picture->height);
            return &t;
          }
          // A pending picture alone does not invalidate the original texture.
          if (!reload)
            return &t;
          auto upload_start = std::chrono::steady_clock::now();
          RingOcclusion("texture upload", desc.base_address, desc.width, desc.height);
          t.loaded = UploadTexture(t);
          static uint64_t next_upload_id = 0;
          t.upload_id = t.loaded ? ++next_upload_id : 0;
          uint64_t upload_ns = Elapsed(upload_start);
          g.time_upload_ns += upload_ns;
          g.frame_upload_ns += upload_ns;
          t.checked_epoch = t.epoch;
          if (!t.loaded)
          {
            t.validated_frame = UINT64_MAX;
          }
        }
      }
      return t.loaded ? &t : nullptr;
    }

    // A resolve destination sampled as a texture, if the guest memory there
    // was not rewritten by the CPU since the resolve.
    HostTexture *GetResolvedTexture(uint32_t address)
    {
      auto it = g.resolved.find(address);
      if (it == g.resolved.end() || !it->second)
      {
        return nullptr;
      }
      HostTexture &t = *it->second;
      if (g.pending_hdr.serial == t.serial)
        g.pending_hdr = {};
      // Checked again only after some CPU write happened anywhere.
      uint32_t now = g.write_epoch.load(std::memory_order_relaxed);
      if (t.checked_epoch == now)
      {
        return &t;
      }
      t.checked_epoch = now;
      if (WrittenSince(address, t.guest_size, t.epoch))
      {
        if (g.resolved_dropped++ < 32)
        {
          uint32_t page = address >> kPageShift;
          while (g.page_epoch[page].load(std::memory_order_relaxed) <= t.epoch)
          {
            ++page;
          }
          NativeLog("resolved %08X (%u bytes) dropped: the CPU wrote page %08X (frame %llu)\n", address, t.guest_size,
                    page << kPageShift, (unsigned long long)g.frame_number);
        }
        DeferRelease(std::move(t.resource));
        DeferRelease(std::move(t.lowres));
        g.resolved.erase(it);
        return nullptr;
      }
      return &t;
    }

    // A depth texture sampled where no depth resolve starts: smaller views
    // resolve the four shadow cascades somewhere inside the 3200x800 shadow
    // texture - the letterboxed cutscenes 128 rows down (800x576 each), the
    // sniper scope 416 columns in (608x800 each). They merge into a texture
    // at the first cascade's address (see Resolve), while the shadow
    // texture's own address holds the previous frame's post-process picture
    // (sampled as depth: everything in shadow) or an old depth resolve
    // (shadows of another frame, moving with the camera). The newest depth
    // resolve of the texture's width at a whole 32x32 tile inside it is
    // copied to its place in a texture of the sampled size.
    struct DepthAtlas
    {
      std::unique_ptr<HostTexture> tex;
      const HostTexture *source = nullptr;
      uint64_t generation = UINT64_MAX; // of the source when copied
      uint32_t x = UINT32_MAX, y = UINT32_MAX; // where the source goes
    };
    std::unordered_map<uint32_t, DepthAtlas> g_depth_atlases;
    uint64_t g_resolve_serial = 0;

    // `direct`: what a resolve to the sampled address itself left (a depth
    // resolve there wins when it is newer than the ones inside the texture).
    HostTexture *GetDepthAtlas(uint32_t address, const xenos::xe_gpu_texture_fetch_t &fetch,
                               const HostTexture *direct)
    {
      if (fetch.format != xenos::TextureFormat::k_24_8 && fetch.format != xenos::TextureFormat::k_24_8_FLOAT)
      {
        return nullptr;
      }
      uint32_t width = fetch.size_2d.width + 1, height = fetch.size_2d.height + 1;
      uint32_t source_base = 0, x_offset = 0, y_offset = 0;
      const HostTexture *newest = nullptr;
      for (auto &[base, candidate] : g.resolved)
      {
        if (!candidate || !candidate->resource || !candidate->from_depth || base <= address ||
            candidate->width != width)
        {
          continue;
        }
        const uint32_t tile = 32 * 32 * BytesPerPixel(candidate->format);
        const uint32_t band = ((width + 31) & ~31u) / 32 * tile;
        uint32_t delta = base - address;
        uint32_t x = delta % band / tile * 32, y = delta / band * 32;
        if (delta % tile != 0 || x >= width || y >= height ||
            (direct && direct->from_depth && candidate->serial <= direct->serial) ||
            (newest && candidate->serial <= newest->serial))
        {
          continue;
        }
        newest = candidate.get();
        source_base = base;
        x_offset = x;
        y_offset = y;
      }
      HostTexture *source = newest ? GetResolvedTexture(source_base) : nullptr;
      if (!source)
      {
        return nullptr;
      }
      DepthAtlas &a = g_depth_atlases[address];
      if (!a.tex || a.tex->width != width || a.tex->height != height || a.tex->format != source->format ||
          a.tex->scale4 != source->scale4)
      {
        if (a.tex)
        {
          DeferRelease(std::move(a.tex->resource));
        }
        auto tex = std::make_unique<HostTexture>();
        D3D12_RESOURCE_DESC td = source->resource->GetDesc();
        td.Width = ScaleSize(width, source->scale4);
        td.Height = ScaleSize(height, source->scale4);
        td.Flags = D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
        tex->state = D3D12_RESOURCE_STATE_COPY_DEST;
        ++g.resources_created;
        if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, tex->state, nullptr,
                                                     IID_PPV_ARGS(&tex->resource))))
        {
          NativeLog("depth atlas creation failed (%ux%u)\n", width, height);
          g_depth_atlases.erase(address);
          return nullptr;
        }
        tex->format = source->format;
        tex->snorm = source->snorm;
        tex->swizzle = source->swizzle;
        tex->width = width;
        tex->height = height;
        tex->scale4 = source->scale4;
        tex->from_depth = true;
        a.tex = std::move(tex);
        a.source = nullptr;
      }
      if (a.source != source || a.x != x_offset || a.y != y_offset)
      {
        NativeLog("depth atlas %08X (%ux%u): depth resolve %08X at %u,%u\n", address, width, height, source_base,
                  x_offset, y_offset);
        a.x = x_offset;
        a.y = y_offset;
        a.source = nullptr;
      }
      if (a.source != source || a.generation != source->generation)
      {
        uint32_t columns = std::min(source->width, width - x_offset);
        uint32_t rows = std::min(source->height, height - y_offset);
        Transition(source->resource.Get(), source->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(a.tex->resource.Get(), a.tex->state, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION s = {source->resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION t = {a.tex->resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_BOX box = {0, 0, 0, UINT(ScaleSize(columns, source->scale4)), UINT(ScaleSize(rows, source->scale4)), 1};
        g.list->CopyTextureRegion(&t, UINT(ScaleSize(x_offset, source->scale4)), UINT(ScaleSize(y_offset, source->scale4)),
                                  0, &s, &box);
        a.source = source;
        a.generation = source->generation;
        ++a.tex->generation;
      }
      a.tex->last_frame = g.frame_number;
      return a.tex.get();
    }

    bool DimensionMatches(xenos::FetchOpDimension shader, xenos::DataDimension texture, bool stacked)
    {
      switch (shader)
      {
      case xenos::FetchOpDimension::k1D:
      case xenos::FetchOpDimension::k2D:
        return (texture == xenos::DataDimension::k1D || texture == xenos::DataDimension::k2DOrStacked) &&
               !stacked;
      case xenos::FetchOpDimension::k3DOrStacked:
        return texture == xenos::DataDimension::k3D;
      case xenos::FetchOpDimension::kCube:
        return texture == xenos::DataDimension::kCube;
      }
      return false;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE NullView(xenos::FetchOpDimension dimension)
    {
      switch (dimension)
      {
      case xenos::FetchOpDimension::k3DOrStacked: return g.null_srv_3d;
      case xenos::FetchOpDimension::kCube: return g.null_srv_cube;
      default: return g.null_srv_2d;
      }
    }

    // Textures of one shader resolved for a draw (phase 1, may flush the
    // command list while uploading), written to a descriptor table later.
    struct TextureTable
    {
      uint64_t plane_uploads[3] = {};
      ID3D12Resource *resources[kMaxTextureBindings] = {};
      // Only slots in used are read. Depth-only draws often have none.
      D3D12_SHADER_RESOURCE_VIEW_DESC views[kMaxTextureBindings];
      D3D12_CPU_DESCRIPTOR_HANDLE nulls[kMaxTextureBindings] = {};
      bool any = false;
      // Bindings the shader declares: the only slots it reads (and the only
      // ones written to the descriptor heap).
      uint32_t used = 0;
      // Split-screen: slots with a replaced picture, and the guest's own
      // picture for them (the gamepad player's part of the screen).
      uint32_t dual = 0;
      ID3D12Resource *guest_resources[kMaxTextureBindings] = {};
      D3D12_SHADER_RESOURCE_VIEW_DESC guest_views[kMaxTextureBindings];
    };

    bool EnsureLowres(HostTexture &t);

    // The mission-failure effect reads the frozen scene from a full-size
    // resolve. Only the local viewport's part of that texture was drawn.
    constexpr uint64_t kMissionFailureShader = 0x84D12D45047CB921ull;
    constexpr uint64_t kSceneBloomBrightPassShader = 0x1D7DD77AD7376D02ull;
    constexpr uint64_t kSceneToneMapShader = 0xB7489F2F7490DD64ull;
    constexpr uint64_t kSceneToneMapWithoutLutShader = 0x70A83DB156739367ull;

    // The tone mapper replaces the HDR surface with an opaque LDR quad.
    // Validate its two triangles before dropping the old contents. This VS
    // passes through float4 position at byte 0 of fetch 95, stride 32.
    bool ToneMapCoversScissor(const RegisterFile &r, const DrawPacket &d, const Viewport &vp)
    {
      auto mode = r.Get<reg::PA_SU_SC_MODE_CNTL>();
      auto depth = r.Get<reg::RB_DEPTHCONTROL>();
      if (mode.cull_front || mode.cull_back || depth.z_enable || depth.stencil_enable ||
          r.Get<reg::PA_CL_CLIP_CNTL>().ucp_ena || r.Get<reg::RB_COLORCONTROL>().alpha_test_enable ||
          d.prim_type != xenos::PrimitiveType::kTriangleList || !d.indexed || d.index_count != 6 ||
          d.index_format == xenos::IndexFormat::kInt32 || d.index_words < 3 || (d.index_base & 3) ||
          r.v[XE_GPU_REG_VGT_INDX_OFFSET] || r.v[XE_GPU_REG_VGT_MIN_VTX_INDX] ||
          r.v[XE_GPU_REG_VGT_MAX_VTX_INDX] < 3 || !IsGuestPhysicalReadable(d.index_base, 12))
        return false;
      uint16_t indices[6];
      std::memcpy(indices, Mem()->TranslatePhysical(d.index_base), sizeof(indices));
      constexpr uint16_t expected[] = {0, 1, 3, 0, 3, 2};
      for (int i = 0; i < 6; ++i)
      {
        if (d.index_endian == xenos::Endian::k8in16 || d.index_endian == xenos::Endian::k8in32)
          indices[i] = __builtin_bswap16(indices[i]);
        if (indices[i] != expected[i])
          return false;
      }
      auto fetch = r.Get<xenos::xe_gpu_vertex_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 95 * 2);
      uint32_t base = (fetch.address << 2) & 0x1FFFFFFF;
      if (fetch.type != xenos::FetchConstantType::kVertex || fetch.size != 32 || !IsGuestPhysicalReadable(base, 128))
        return false;
      const auto &v = vp.viewport;
      for (int i = 0; i < 4; ++i)
      {
        uint32_t raw[4];
        std::memcpy(raw, Mem()->TranslatePhysical(base + 32 * i), sizeof(raw));
        auto component = [&](int j) { return std::bit_cast<float>(SwapEndian(raw[j], fetch.endian)); };
        if (component(2) != 0.0f || component(3) != 1.0f || !(vp.ndc_offset[2] >= 0 && vp.ndc_offset[2] <= 1))
          return false;
        float x = component(0) * vp.ndc_scale[0] + vp.ndc_offset[0];
        float y = component(1) * vp.ndc_scale[1] + vp.ndc_offset[1];
        float px = v.TopLeftX + (0.5f + 0.5f * x) * v.Width;
        float py = v.TopLeftY + (0.5f - 0.5f * y) * v.Height;
        // Less than a quarter of a pixel even at the maximum 4x scale.
        if (!(std::abs(px - ((i & 1) ? vp.scissor.right : vp.scissor.left)) < 0.05f &&
              std::abs(py - ((i & 2) ? vp.scissor.bottom : vp.scissor.top)) < 0.05f))
          return false;
      }
      return true;
    }
    constexpr uint64_t kCinematicBlurCompositeShader = 0x6669C7E4F8323F5Dull;

    // `lowres`: the draw renders into a small target (see SmallTarget).
    void PrepareTextures(const CompiledShader *s, const RegisterFile &r, TextureTable &table,
                         uint32_t tex_info[16][4], float tex_size[16][4], uint32_t &tex_info_used, bool lowres)
    {
      if (!s)
      {
        return;
      }
      // The cinematic blur composite generates full-width UVs from the
      // local viewport, but its three inputs are still pitched for 1280.
      // On a narrow full-width view only the left part contains this frame.
      const uint32_t width = ao2::aspect::GuestWidth();
      const bool narrow_cinematic = s->shader->ucode_data_hash() == kCinematicBlurCompositeShader && width < 1280 &&
                                    r.F(XE_GPU_REG_PA_CL_VPORT_XSCALE) == float(width) * 0.5f &&
                                    r.F(XE_GPU_REG_PA_CL_VPORT_XOFFSET) == float(width) * 0.5f;
      uint32_t &seen = table.used;
      for (const auto &b : s->shader->texture_bindings())
      {
        uint32_t index = uint32_t(b.binding_index);
        if (index >= kMaxTextureBindings || (seen & (1u << index)))
        {
          continue;
        }
        // getGradients names a fetch constant but reads no texture (ddx/ddy
        // of its operand): whatever the constant was left pointing at must
        // not be loaded. The shadow depth shaders leave the scene depth
        // texture there, 3.7 MB converted from guest memory on every write.
        if (b.fetch_instr.opcode == ucode::FetchOpcode::kGetTextureGradients)
        {
          continue;
        }
        seen |= 1u << index;
        table.any = true;
        auto fetch = r.Get<xenos::xe_gpu_texture_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 +
                                                          b.fetch_constant * 6);
        auto dimension = b.fetch_instr.dimension;
        uint32_t signs = texture_util::SwizzleSigns(fetch);
        float exp_scale = std::ldexp(1.0f, fetch.exp_adjust);
        // Guest texture size / host resource size (resolved textures are pitch x height).
        float uv_scale[2] = {1.0f, 1.0f};
        D3D12_SHADER_RESOURCE_VIEW_DESC &sd = table.views[index];
        sd = {};
        if (fetch.type == xenos::FetchConstantType::kTexture)
        {
          HostTexture *resolved = (dimension == xenos::FetchOpDimension::k2D)
                                      ? GetResolvedTexture((fetch.base_address & 0x1FFFF) << 12)
                                      : nullptr;
          if (dimension == xenos::FetchOpDimension::k2D)
          {
            if (HostTexture *atlas = GetDepthAtlas((fetch.base_address & 0x1FFFF) << 12, fetch, resolved))
            {
              resolved = atlas;
            }
          }
          if (resolved && resolved->resource)
          {
            bool use_snorm = texture_util::IsAnySignSigned(uint8_t(signs)) && resolved->snorm != DXGI_FORMAT_UNKNOWN;
            bool guest_res = (lowres || resolved->small_source) && !use_snorm && !resolved->from_depth && EnsureLowres(*resolved);
            ID3D12Resource *resource = guest_res ? resolved->lowres.Get() : resolved->resource.Get();
            D3D12_RESOURCE_STATES &state = guest_res ? resolved->lowres_state : resolved->state;
            // Host texels per guest texel (in quarters) and the part of the
            // host resource the guest texture's texels take.
            uint32_t texel4 = guest_res ? 4u : resolved->scale4;
            uint32_t sample_width = fetch.size_2d.width + 1;
            uint32_t sample_height = fetch.size_2d.height + 1;
            if (narrow_cinematic && (sample_width == 1280 || sample_width == 640))
            {
              sample_width = sample_width * width / 1280;
            }
            if (b.fetch_constant == 0 && s->shader->ucode_data_hash() == kMissionFailureShader &&
                ao2::coop::NetworkStatsActive())
            {
              sample_width = std::min(sample_width, ao2::aspect::GuestWidth());
              sample_height = std::min(sample_height, ao2::aspect::GuestHeight());
            }
            uv_scale[0] = std::min(float(sample_width * texel4) /
                                       float(ScaleSize(resolved->width, texel4) * 4), 1.0f);
            uv_scale[1] = std::min(float(sample_height * texel4) /
                                       float(ScaleSize(resolved->height, texel4) * 4), 1.0f);
            // MP sun PCF (e.g. BFABEFE112F945BD) uses tfetch offsets
            // -1/0/+1, not shader constants. Use adjacent host depth texels
            // for the kernel, keeping the cascade bounds and UVs unchanged.
            const bool sun_atlas = resolved->from_depth && sample_width == 3200 &&
                                   sample_height == 800 && ao2::mp::IsVersus();
            signs |= (sun_atlas ? 4u : texel4) << 16;
            sd.Format = use_snorm ? resolved->snorm : resolved->format;
            if (use_snorm)
            {
              for (uint32_t i = 0; i < 4; ++i)
              {
                if (((signs >> (i * 2)) & 3) == uint32_t(xenos::TextureSign::kSigned))
                {
                  signs &= ~(3u << (i * 2));
                }
              }
            }
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Texture2D.MipLevels = 1;
            sd.Shader4ComponentMapping = HostSwizzle(fetch.swizzle, resolved->swizzle) |
                                         D3D12_SHADER_COMPONENT_MAPPING_ALWAYS_SET_BIT_AVOIDING_ZEROMEM_MISTAKES;
            Transition(resource, state, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
            table.resources[index] = resource;
            ++g.resolved_binds;
          }
          else if (DimensionMatches(dimension, fetch.dimension, fetch.stacked))
          {
            CachedTexture *t = GetTexture(fetch);
            const bool tone_map_lut = dimension == xenos::FetchOpDimension::k3DOrStacked && b.fetch_constant == 0 &&
                                      s->shader->ucode_data_hash() == kSceneToneMapShader;
            if (t && g_trace && t->loaded && (t->desc.height <= 4 || tone_map_lut) && g.traced_textures.insert(t).second)
            {
              // Lookup tables: capture what the loader made of them.
              const auto &gd = t->desc;
              Trace("    texture %08X %ux%u levels %u-%u packed %u base %08X+%X mip %08X+%X fetch %08X %08X %08X "
                    "%08X %08X %08X\n",
                    gd.base_address, gd.width, gd.height, gd.min_level, gd.max_level, unsigned(fetch.packed_mips),
                    gd.base_address, gd.base_size, gd.mip_address, gd.mip_size, r.v[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6],
                    r.v[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6 + 1],
                    r.v[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6 + 2],
                    r.v[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6 + 3],
                    r.v[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6 + 4],
                    r.v[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + b.fetch_constant * 6 + 5]);
              char name[64];
              if (tone_map_lut)
              {
                const auto desc = t->resource->GetDesc();
                Trace("    tone-map LUT %llux%ux%u host format %u\n", (unsigned long long)desc.Width,
                      desc.Height, desc.DepthOrArraySize, unsigned(t->host->unorm));
                std::snprintf(name, sizeof(name), "%03llu_tone_map_lut", (unsigned long long)g.capture_index++);
              }
              else
              {
                std::snprintf(name, sizeof(name), "%03llu_tex_%08X", (unsigned long long)g.capture_index++,
                              gd.base_address);
              }
              CaptureTexture(t->resource.Get(), t->state, t->host->unorm, name);
              Transition(t->resource.Get(), t->state, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
            }
            if (t)
            {
              bool use_snorm = texture_util::IsAnySignSigned(uint8_t(signs)) && t->host->snorm != DXGI_FORMAT_UNKNOWN;
              sd.Format = use_snorm ? t->host->snorm : t->host->unorm;
              if (use_snorm)
              {
                // Signed components come from the SNORM view.
                for (uint32_t i = 0; i < 4; ++i)
                {
                  if (((signs >> (i * 2)) & 3) == uint32_t(xenos::TextureSign::kSigned))
                  {
                    signs &= ~(3u << (i * 2));
                  }
                }
              }
              sd.Shader4ComponentMapping = HostSwizzle(fetch.swizzle, t->host->swizzle) |
                                           D3D12_SHADER_COMPONENT_MAPPING_ALWAYS_SET_BIT_AVOIDING_ZEROMEM_MISTAKES;
              switch (dimension)
              {
              case xenos::FetchOpDimension::k3DOrStacked:
                sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
                sd.Texture3D.MipLevels = t->mip_levels;
                break;
              case xenos::FetchOpDimension::kCube:
                sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
                sd.TextureCube.MipLevels = t->mip_levels;
                break;
              default:
                sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                sd.Texture2D.MipLevels = t->mip_levels;
                break;
              }
              table.resources[index] = t->resource.Get();
              if (index < 3 && !t->replaced)
                table.plane_uploads[index] = t->upload_id;
              ++g.texture_binds;
              float split_keys[4], split_pad[4];
              CachedTexture *o = t->replaced && dimension == xenos::FetchOpDimension::k2D &&
                                         ao2::prompts::SplitRegions(split_keys, split_pad)
                                     ? GuestPicture(*t)
                                     : nullptr;
              if (o)
              {
                D3D12_SHADER_RESOURCE_VIEW_DESC &gv = table.guest_views[index];
                gv = sd;
                gv.Format = o->host->unorm;
                gv.Shader4ComponentMapping = HostSwizzle(fetch.swizzle, o->host->swizzle) |
                                             D3D12_SHADER_COMPONENT_MAPPING_ALWAYS_SET_BIT_AVOIDING_ZEROMEM_MISTAKES;
                gv.Texture2D.MipLevels = o->mip_levels;
                table.guest_resources[index] = o->resource.Get();
                table.dual |= 1u << index;
              }
            }
          }
        }
        if (!table.resources[index])
        {
          table.nulls[index] = NullView(dimension);
          ++g.null_binds;
        }
        if (!(tex_info_used & (1u << index)))
        {
          tex_info_used |= 1u << index;
          tex_info[index][0] = signs;
          std::memcpy(&tex_info[index][1], &exp_scale, 4);
          std::memcpy(&tex_info[index][2], uv_scale, 8);
          // What GetDimensions gives: the bound resource's top level (no
          // resource: a null view, 0).
          if (ID3D12Resource *res = table.resources[index])
          {
            D3D12_RESOURCE_DESC rd = res->GetDesc();
            tex_size[index][0] = float(rd.Width);
            tex_size[index][1] = float(rd.Height);
            tex_size[index][2] = float(rd.DepthOrArraySize);
          }
        }
      }
    }

    // Phase 2: writes the table into the frame's shader-visible ring.
    bool SameView(const D3D12_SHADER_RESOURCE_VIEW_DESC &a, const D3D12_SHADER_RESOURCE_VIEW_DESC &b)
    {
      if (a.Format != b.Format || a.ViewDimension != b.ViewDimension ||
          a.Shader4ComponentMapping != b.Shader4ComponentMapping)
      {
        return false;
      }
      switch (a.ViewDimension)
      {
      case D3D12_SRV_DIMENSION_TEXTURE2D:
        return a.Texture2D.MostDetailedMip == b.Texture2D.MostDetailedMip &&
               a.Texture2D.MipLevels == b.Texture2D.MipLevels && a.Texture2D.PlaneSlice == b.Texture2D.PlaneSlice &&
               a.Texture2D.ResourceMinLODClamp == b.Texture2D.ResourceMinLODClamp;
      case D3D12_SRV_DIMENSION_TEXTURE3D:
        return a.Texture3D.MostDetailedMip == b.Texture3D.MostDetailedMip &&
               a.Texture3D.MipLevels == b.Texture3D.MipLevels &&
               a.Texture3D.ResourceMinLODClamp == b.Texture3D.ResourceMinLODClamp;
      case D3D12_SRV_DIMENSION_TEXTURECUBE:
        return a.TextureCube.MostDetailedMip == b.TextureCube.MostDetailedMip &&
               a.TextureCube.MipLevels == b.TextureCube.MipLevels &&
               a.TextureCube.ResourceMinLODClamp == b.TextureCube.ResourceMinLODClamp;
      default:
        return false;
      }
    }

    bool SameTable(const TextureTable &a, const TextureTable &b)
    {
      if (a.any != b.any || a.used != b.used)
      {
        return false;
      }
      for (uint32_t used = a.used; used; used &= used - 1)
      {
        uint32_t i = uint32_t(__builtin_ctz(used));
        if (a.resources[i] != b.resources[i])
        {
          return false;
        }
        if (a.resources[i] ? !SameView(a.views[i], b.views[i]) : a.nulls[i].ptr != b.nulls[i].ptr)
        {
          return false;
        }
      }
      return true;
    }

    // The table last written for a stage since the view ring started over:
    // consecutive draws with the same textures (one material) reuse it.
    struct LastTable
    {
      TextureTable table;
      D3D12_GPU_DESCRIPTOR_HANDLE gpu = {};
      uint64_t generation = ~0ull; // g.view_ring_generation
    };
    LastTable g_last_tables[2];

    D3D12_GPU_DESCRIPTOR_HANDLE WriteTextureTableNew(const TextureTable &table);

    // Tables written since the view ring started over, by content (materials
    // recur all over a frame; the frame's descriptor range stays valid until
    // its fence). A FlushAndWait mid-frame starts the ring over: tables kept
    // past it pointed at slots the next tables took (other textures, ~1% of
    // the frames with the partner camera up).
    std::unordered_map<uint64_t, D3D12_GPU_DESCRIPTOR_HANDLE, FastHash> g_frame_tables;
    uint64_t g_frame_tables_generation = ~0ull;

    uint64_t TableKey(const TextureTable &table)
    {
      struct Slot
      {
        ID3D12Resource *resource;
        uint64_t null_or_format;
        uint32_t dimension, mapping, mips, slot;
      } slots[kMaxTextureBindings];
      uint32_t n = 0;
      for (uint32_t used = table.used; used; used &= used - 1)
      {
        uint32_t i = uint32_t(__builtin_ctz(used));
        const D3D12_SHADER_RESOURCE_VIEW_DESC &v = table.views[i];
        Slot &sl = slots[n++];
        sl.resource = table.resources[i];
        sl.null_or_format = sl.resource ? uint64_t(v.Format) : table.nulls[i].ptr;
        sl.dimension = sl.resource ? uint32_t(v.ViewDimension) : 0;
        sl.mapping = sl.resource ? v.Shader4ComponentMapping : 0;
        // MipLevels sits at the same offset for 2D, 3D and cube views.
        sl.mips = sl.resource ? v.Texture2D.MipLevels : 0;
        sl.slot = i;
      }
      return XXH3_64bits(slots, n * sizeof(Slot)) ^ table.used;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE WriteTextureTable(const TextureTable &table, uint32_t stage)
    {
      LastTable &last = g_last_tables[stage];
      if (last.generation == g.view_ring_generation && SameTable(last.table, table))
      {
        return last.gpu;
      }
      if (g_frame_tables_generation != g.view_ring_generation)
      {
        g_frame_tables.clear();
        g_frame_tables_generation = g.view_ring_generation;
      }
      uint64_t key = table.any ? TableKey(table) : 0;
      D3D12_GPU_DESCRIPTOR_HANDLE written;
      if (auto it = table.any ? g_frame_tables.find(key) : g_frame_tables.end(); it != g_frame_tables.end())
      {
        written = it->second;
      }
      else
      {
        written = WriteTextureTableNew(table);
        if (table.any)
        {
          g_frame_tables.emplace(key, written);
        }
      }
      last.table.used = table.used;
      last.table.any = table.any;
      for (uint32_t used = table.used; used; used &= used - 1)
      {
        uint32_t i = std::countr_zero(used);
        last.table.resources[i] = table.resources[i];
        if (table.resources[i])
          last.table.views[i] = table.views[i];
        else
          last.table.nulls[i] = table.nulls[i];
      }
      last.gpu = written;
      last.generation = g.view_ring_generation;
      return written;
    }

    D3D12_GPU_DESCRIPTOR_HANDLE WriteTextureTableNew(const TextureTable &table)
    {
      Frame &f = CurrentFrame();
      uint32_t base;
      bool shared_null = !table.any || f.views_used + kMaxTextureBindings > kViewsPerFrame;
      if (shared_null)
      {
        // Shared table of 2D null descriptors past the per-frame rings.
        base = kViewsPerFrame * kFrameCount;
        if (g.null_table_ready)
        {
          D3D12_GPU_DESCRIPTOR_HANDLE gpu = g.view_heap->GetGPUDescriptorHandleForHeapStart();
          gpu.ptr += uint64_t(base) * g.view_size;
          return gpu;
        }
        g.null_table_ready = true;
      }
      else
      {
        base = g.frame_index * kViewsPerFrame + f.views_used;
        f.views_used += kMaxTextureBindings;
      }
      // Only the slots the shader declares are read; the rest of the range
      // keeps whatever an earlier frame left there.
      for (uint32_t used = shared_null ? (1u << kMaxTextureBindings) - 1 : table.used; used; used &= used - 1)
      {
        uint32_t i = uint32_t(__builtin_ctz(used));
        D3D12_CPU_DESCRIPTOR_HANDLE dst = g.view_heap->GetCPUDescriptorHandleForHeapStart();
        dst.ptr += uint64_t(base + i) * g.view_size;
        if (!shared_null && table.resources[i])
        {
          g.device->CreateShaderResourceView(table.resources[i], &table.views[i], dst);
        }
        else
        {
          g.device->CopyDescriptorsSimple(1, dst, shared_null ? g.null_srv_2d : table.nulls[i],
                                          D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }
      }
      D3D12_GPU_DESCRIPTOR_HANDLE gpu = g.view_heap->GetGPUDescriptorHandleForHeapStart();
      gpu.ptr += uint64_t(base) * g.view_size;
      return gpu;
    }

    // ------------------------------------------------------------ Samplers

    D3D12_TEXTURE_ADDRESS_MODE AddressMode(xenos::ClampMode m)
    {
      switch (m)
      {
      case xenos::ClampMode::kRepeat: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
      case xenos::ClampMode::kMirroredRepeat: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
      case xenos::ClampMode::kMirrorClampToEdge:
      case xenos::ClampMode::kMirrorClampToHalfway: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
      case xenos::ClampMode::kClampToBorder:
      case xenos::ClampMode::kMirrorClampToBorder: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
      default: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      }
    }

    // ao2_anisotropy the samplers were made with (0, 2, 4, 8, 16).
    int32_t g_samplers_anisotropy = 0;

    // Sampler state of a binding: fetch constant with instruction overrides.
    uint32_t SamplerKey(const xenos::xe_gpu_texture_fetch_t &f, const rex::graphics::ParsedTextureFetchInstruction &instr)
    {
      const auto &a = instr.attributes;
      auto pick = [](xenos::TextureFilter i, xenos::TextureFilter c) {
        return uint32_t(i == xenos::TextureFilter::kUseFetchConst ? c : i);
      };
      uint32_t mag = pick(a.mag_filter, f.mag_filter) & 1;
      uint32_t min = pick(a.min_filter, f.min_filter) & 1;
      uint32_t mip = pick(a.mip_filter, f.mip_filter);
      uint32_t aniso = uint32_t(a.aniso_filter == xenos::AnisoFilter::kUseFetchConst ? f.aniso_filter
                                                                                      : a.aniso_filter);
      if (aniso > uint32_t(xenos::AnisoFilter::kMax_16_1))
      {
        aniso = 0;
      }
      return uint32_t(f.clamp_x) | (uint32_t(f.clamp_y) << 3) | (uint32_t(f.clamp_z) << 6) | (mag << 9) |
             (min << 10) | ((mip & 3) << 11) | (aniso << 13) |
             (uint32_t(f.border_color == xenos::BorderColor::k_ABGR_White) << 16) |
             ((uint32_t(f.lod_bias) & 0x3FF) << 17);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE SamplerDescriptor(uint32_t key)
    {
      int32_t made_with = g_samplers_anisotropy;
      auto it = g.sampler_descriptors.find(key);
      if (it == g.sampler_descriptors.end())
      {
        uint32_t index = uint32_t(g.sampler_descriptors.size());
        if (index >= kCpuSamplerCount)
        {
          index = kCpuSamplerCount - 1; // exhausted: reuse the last one
        }
        D3D12_SAMPLER_DESC sd = {};
        uint32_t aniso = (key >> 13) & 7;
        uint32_t mip = (key >> 11) & 3;
        bool base_map = mip == uint32_t(xenos::TextureFilter::kBaseMap);
        // Forced: only the textures the game filters fully linearly
        // (magnification, minification and mips). Point magnification is
        // encoded data (lightmaps and the like): blended texels decode to
        // garbage colours, which forcing it on every mip-mapped sampler did.
        bool force = made_with > 0 && !base_map && ((key >> 9) & 1) && ((key >> 10) & 1) && (mip & 1);
        if (aniso > uint32_t(xenos::AnisoFilter::kMax_1_1) || force)
        {
          sd.Filter = D3D12_FILTER_ANISOTROPIC;
          uint32_t game = aniso > uint32_t(xenos::AnisoFilter::kMax_1_1) ? 1u << (aniso - 1) : 1u;
          sd.MaxAnisotropy = std::max(game, uint32_t(made_with));
        }
        else
        {
          sd.Filter = D3D12_ENCODE_BASIC_FILTER((key >> 10) & 1, (key >> 9) & 1, base_map ? 0 : (mip & 1),
                                                D3D12_FILTER_REDUCTION_TYPE_STANDARD);
          sd.MaxAnisotropy = 1;
        }
        sd.AddressU = AddressMode(xenos::ClampMode(key & 7));
        sd.AddressV = AddressMode(xenos::ClampMode((key >> 3) & 7));
        sd.AddressW = AddressMode(xenos::ClampMode((key >> 6) & 7));
        int32_t bias = int32_t(key << 5) >> 22; // signed 10 bits at 17
        sd.MipLODBias = float(bias) / 32.0f;
        sd.MinLOD = 0.0f;
        sd.MaxLOD = base_map ? 0.0f : D3D12_FLOAT32_MAX;
        float border = ((key >> 16) & 1) ? 1.0f : 0.0f;
        sd.BorderColor[0] = sd.BorderColor[1] = sd.BorderColor[2] = sd.BorderColor[3] = border;
        D3D12_CPU_DESCRIPTOR_HANDLE h = g.cpu_sampler_heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += uint64_t(index) * g.sampler_size;
        g.device->CreateSampler(&sd, h);
        it = g.sampler_descriptors.emplace(key, index).first;
      }
      D3D12_CPU_DESCRIPTOR_HANDLE h = g.cpu_sampler_heap->GetCPUDescriptorHandleForHeapStart();
      h.ptr += uint64_t(it->second) * g.sampler_size;
      return h;
    }

    // Switch before either stage gets its GPU handle. Never overwrite a
    // table referenced by in-flight commands. Bound the number of heaps
    // even for a frame with pathological sampler churn.
    void RotateSamplerHeap()
    {
      auto &retired = CurrentFrame().retired_samplers;
      ComPtr<ID3D12DescriptorHeap> next;
      constexpr size_t kMaxRetiredPerFrame = 4;
      if (retired.size() < kMaxRetiredPerFrame && !g.free_sampler_heaps.empty())
      {
        next = std::move(g.free_sampler_heaps.back());
        g.free_sampler_heaps.pop_back();
      }
      else if (retired.size() < kMaxRetiredPerFrame)
      {
        const auto desc = g.sampler_heap->GetDesc();
        g.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&next));
      }
      if (next)
      {
        retired.push_back(std::move(g.sampler_heap));
        g.sampler_heap = std::move(next);
        ID3D12DescriptorHeap *heaps[] = {g.view_heap.Get(), g.sampler_heap.Get()};
        g.list->SetDescriptorHeaps(2, heaps);
        g.bound.valid = false; // rebind both SRV and sampler root tables
        ++g.sampler_switches;
      }
      else
      {
        ++g.sampler_fallbacks;
        FlushAndWait();
      }
      g.sampler_tables.clear();
      g.samplers_used = 0;
    }

    void ReserveSamplerTables(uint32_t count)
    {
      int32_t forced = REXCVAR_GET(ao2_anisotropy);
      forced = forced >= 16 ? 16 : forced >= 8 ? 8 : forced >= 4 ? 4 : forced >= 2 ? 2 : 0;
      if (forced != g_samplers_anisotropy)
      {
        if (g.samplers_used)
          RotateSamplerHeap();
        g_samplers_anisotropy = forced;
        g.sampler_descriptors.clear();
        NativeLog("anisotropic filtering: %s\n", forced ? std::to_string(forced).c_str() : "the game's");
      }
      if (g.samplers_used + count * kMaxTextureBindings > kSamplerHeapSize)
        RotateSamplerHeap();
    }

    // Returns a shader-visible sampler table for the shader's bindings, reusing
    // identical tables.
    D3D12_GPU_DESCRIPTOR_HANDLE BindSamplers(const CompiledShader *s, const RegisterFile &r)
    {
      uint32_t keys[kMaxTextureBindings] = {};
      uint32_t count = 1;
      if (s)
      {
        for (const auto &b : s->shader->texture_bindings())
        {
          if (b.binding_index >= kMaxTextureBindings)
          {
            continue;
          }
          auto fetch = r.Get<xenos::xe_gpu_texture_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 +
                                                            b.fetch_constant * 6);
          keys[b.binding_index] = SamplerKey(fetch, b.fetch_instr);
          count = std::max(count, uint32_t(b.binding_index) + 1);
        }
      }
      uint64_t table_key = XXH3_64bits(keys, count * sizeof(uint32_t)) ^ count;
      auto it = g.sampler_tables.find(table_key);
      if (it == g.sampler_tables.end())
      {
        uint32_t base = g.samplers_used;
        g.samplers_used += kMaxTextureBindings;
        for (uint32_t i = 0; i < kMaxTextureBindings; ++i)
        {
          D3D12_CPU_DESCRIPTOR_HANDLE dst = g.sampler_heap->GetCPUDescriptorHandleForHeapStart();
          dst.ptr += uint64_t(base + i) * g.sampler_size;
          g.device->CopyDescriptorsSimple(1, dst, SamplerDescriptor(keys[i < count ? i : 0]),
                                          D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        }
        it = g.sampler_tables.emplace(table_key, base).first;
      }
      D3D12_GPU_DESCRIPTOR_HANDLE gpu = g.sampler_heap->GetGPUDescriptorHandleForHeapStart();
      gpu.ptr += uint64_t(it->second) * g.sampler_size;
      return gpu;
    }

    // ------------------------------------------------------------ Constants

    void FillSystemConstants(const RegisterFile &r, const Viewport &vp, const uint32_t tex_info[16][4],
                             const float tex_size[16][4], const DrawPacket *index_fetch, uint32_t scale4,
                             XeSystemConstants &c)
    {
      std::memset(&c, 0, sizeof(c));
      auto vte = r.Get<reg::PA_CL_VTE_CNTL>();
      if (vte.vtx_w0_fmt)
      {
        c.flags |= kSysFlagWNotReciprocal;
      }
      if (vte.vtx_xy_fmt)
      {
        c.flags |= kSysFlagXYDividedByW;
      }
      if (vte.vtx_z_fmt)
      {
        c.flags |= kSysFlagZDividedByW;
      }
      auto colorcontrol = r.Get<reg::RB_COLORCONTROL>();
      if (colorcontrol.alpha_test_enable)
      {
        c.flags |= kSysFlagAlphaTest;
      }
      auto clip_cntl = r.Get<reg::PA_CL_CLIP_CNTL>();
      if (!clip_cntl.clip_disable && clip_cntl.ucp_ena)
      {
        c.flags |= uint32_t(clip_cntl.ucp_ena) << kSysFlagUserClipPlaneShift;
        for (uint32_t i = 0; i < 6; ++i)
        {
          for (uint32_t j = 0; j < 4; ++j)
          {
            c.user_clip_plane[i][j] = r.F(XE_GPU_REG_PA_CL_UCP_0_X + i * 4 + j);
          }
        }
      }
      c.alpha_func = uint32_t(colorcontrol.alpha_func);
      c.alpha_ref = r.F(XE_GPU_REG_RB_ALPHA_REF);
      c.vertex_index_offset = r.v[XE_GPU_REG_VGT_INDX_OFFSET];
      c.vertex_index_range[0] = r.v[XE_GPU_REG_VGT_MIN_VTX_INDX];
      c.vertex_index_range[1] = r.v[XE_GPU_REG_VGT_MAX_VTX_INDX];
      if (c.vertex_index_range[1] < c.vertex_index_range[0])
      {
        c.vertex_index_range[0] = 0;
        c.vertex_index_range[1] = 0xFFFFFF;
      }
      if (index_fetch)
      {
        // The vertex shader reads the guest index buffer (see the translator).
        c.vertex_index_range[2] = index_fetch->index_base & 0x1FFFFFFF;
        c.vertex_index_range[3] = 1u | (index_fetch->index_format == xenos::IndexFormat::kInt32 ? 2u : 0u) |
                                  ((uint32_t(index_fetch->index_endian) & 3u) << 2);
      }
      for (uint32_t i = 0; i < 3; ++i)
      {
        c.ndc_scale[i] = vp.ndc_scale[i];
        c.ndc_offset[i] = vp.ndc_offset[i];
      }
      for (uint32_t i = 0; i < 4; ++i)
      {
        auto ci = r.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[i]);
        // 16-bit fixed surfaces hold -32...32: stored /32 in the host snorm
        // target so the bits match the guest's (resolves copy them raw).
        c.color_exp_bias[i] = std::ldexp(1.0f, int(ci.color_exp_bias) - (IsFixed16(ci.color_format) ? 5 : 0));
      }
      c.resolution_scale[0] = float(scale4) * 0.25f;
      c.resolution_scale[1] = 4.0f / float(scale4);
      c.resolution_scale[2] = float(scale4);
      std::memcpy(c.bool_loop, &r.v[0x4900], sizeof(c.bool_loop));
      std::memcpy(c.tex_info, tex_info, sizeof(c.tex_info));
      std::memcpy(c.tex_size, tex_size, sizeof(c.tex_size));
      std::memcpy(c.vfetch, &r.v[0x4800], sizeof(c.vfetch));
    }

    std::array<float, 2> SmoothSceneExposure(const uint32_t *values, bool bright_pass)
    {
      // MP still varies the tone curve even with a fixed HDR encoding range.
      // Keep both passes at unity before applying the user's exposure scale.
      if (ao2::mp::IsVersus() && !REXCVAR_GET(ao2_mp_auto_exposure))
      {
        return {1.0f, 1.0f};
      }
      constexpr uint32_t kExposure = 7 * 4 + 2;
      std::array<float, 2> raw = {std::bit_cast<float>(values[kExposure]),
                                  std::bit_cast<float>(values[kExposure + 1])};
      struct ViewExposure
      {
        std::array<float, 2> stops{};
        std::array<float, 2> filtered{};
        std::chrono::steady_clock::time_point last_update{};
        uint64_t frame = UINT64_MAX;
      };
      static std::array<ViewExposure, 2> views;
      static uint64_t frame = UINT64_MAX;
      static uint32_t bright_passes = 0, tone_maps = 0;
      if (frame != g.frame_number)
      {
        frame = g.frame_number;
        bright_passes = tone_maps = 0;
      }
      // The bright pass precedes the tone mapper. Pair draws by view so
      // split-screen players keep their own adaptation and bloom agrees.
      uint32_t view_index = bright_pass ? bright_passes++ : tone_maps++;
      const bool valid = raw[0] > 0.0f && raw[1] > 0.0f && std::isfinite(raw[0]) && std::isfinite(raw[1]);
      if (view_index >= views.size())
      {
        return valid ? raw : std::array<float, 2>{1.0f, 1.0f};
      }
      auto &view = views[view_index];
      if (view.frame == frame)
      {
        return view.filtered;
      }
      const auto now = std::chrono::steady_clock::now();
      const bool reset = view.frame == UINT64_MAX || frame - view.frame > 60;
      // Hold the previous curve on invalid samples. Cache the fallback for
      // both passes and keep the rate limit when the histogram recovers.
      if (!valid)
      {
        if (reset)
        {
          view.stops = {};
          view.filtered = {1.0f, 1.0f};
        }
      }
      else
      {
        // Limit both exposure and exposure * shoulder in log space.
        const float stops = std::log2(raw[0]);
        const std::array<float, 2> target = {stops, stops + std::log2(raw[1])};
        if (reset)
        {
          view.stops = target;
        }
        else
        {
          constexpr float kHalfLifeSeconds = 0.35f;
          constexpr float kStopsPerSecond = 1.0f;
          // A hitch still presents just one frame. It must not bypass the limit.
          const float seconds = std::min(std::chrono::duration<float>(now - view.last_update).count(), 1.0f / 30.0f);
          const float blend = 1.0f - std::exp2(-seconds / kHalfLifeSeconds);
          const float limit = seconds * kStopsPerSecond;
          for (size_t i = 0; i < target.size(); ++i)
          {
            view.stops[i] += std::clamp((target[i] - view.stops[i]) * blend, -limit, limit);
          }
        }
        view.filtered = {std::exp2(view.stops[0]), std::exp2(view.stops[1] - view.stops[0])};
      }
      view.frame = frame;
      view.last_update = now;
      return view.filtered;
    }

    D3D12_GPU_VIRTUAL_ADDRESS UploadFloatConstants(const RegisterFile &r, bool pixel, uint64_t shader_hash = 0)
    {
      uint32_t base = pixel ? (r.v[XE_GPU_REG_SQ_PS_CONST] & 0x1FF) : (r.v[XE_GPU_REG_SQ_VS_CONST] & 0x1FF);
      base = std::min(base, 256u);
      const uint32_t *values = &r.v[0x4000 + base * 4];
      // UE3 applies the profile gamma halfway through level loading. The
      // loading artwork starts at gamma 2.2. Keep that curve for the whole
      // canvas, including tips, without changing the fade or guest registers.
      if (pixel && shader_hash == 0x83D32B762D3D0AFBull)
      {
        static uint64_t loading_frame = UINT64_MAX;
        if (g.draws <= 2 && r.Get<reg::RB_SURFACE_INFO>().surface_pitch == 1280)
        {
          // The first canvas quad after the clear is the 720p DXT1 backdrop.
          // An intro movie may have been decoded before the clear.
          const auto f = r.Get<xenos::xe_gpu_texture_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0);
          if (unsigned(f.format) == 18 && f.tiled && f.size_2d.width == 1279 && f.size_2d.height == 719)
            loading_frame = g.frame_number;
        }
        constexpr unsigned kGamma = 7 * 4;
        constexpr auto kDefaultGamma = std::bit_cast<uint32_t>(1.0f / 2.2f);
        if (loading_frame == g.frame_number && values[kGamma] != kDefaultGamma)
        {
          std::array<uint32_t, 256 * 4> constants;
          std::memcpy(constants.data(), values, sizeof(constants));
          std::fill_n(constants.data() + kGamma, 4, kDefaultGamma);
          return Upload(constants.data(), sizeof(constants));
        }
      }
      uint32_t bloom_component = 0;
      float bloom_scale = 1.0f;
      const bool bloom_bright_pass = pixel && shader_hash == kSceneBloomBrightPassShader;
      const bool tone_map =
          pixel && (shader_hash == kSceneToneMapShader || shader_hash == kSceneToneMapWithoutLutShader);
      // The partner inset (208x156, pitch 240) runs a standalone tone
      // map on intermittent frames, before the main view's bloom. Counting
      // it as a player shifts the main tone map to another exposure history.
      // Keep its guest constants and reserve both histories for player views.
      if (tone_map && r.Get<reg::RB_SURFACE_INFO>().surface_pitch == 240)
      {
        return Upload(values, 256 * 4 * sizeof(uint32_t));
      }
      if (bloom_bright_pass)
      {
        // The bright pass subtracts c8.z from tone-mapped luminance.
        bloom_component = 8 * 4 + 2;
        bloom_scale = float(REXCVAR_GET(ao2_bloom_threshold_scale));
      }
      else if (tone_map)
      {
        // The tone mapper multiplies the decoded bloom by c8.x.
        bloom_component = 8 * 4;
        bloom_scale = float(REXCVAR_GET(ao2_bloom_strength));
      }
      if (bloom_bright_pass || tone_map)
      {
        // Leave the guest registers and the cached constants for other draws alone.
        std::array<uint32_t, 256 * 4> constants;
        std::memcpy(constants.data(), values, sizeof(constants));
        const auto exposure = SmoothSceneExposure(values, bloom_bright_pass);
        constexpr uint32_t kExposureComponent = 7 * 4 + 2;
        constants[kExposureComponent] =
            std::bit_cast<uint32_t>(exposure[0] * float(REXCVAR_GET(ao2_scene_exposure)));
        constants[kExposureComponent + 1] = std::bit_cast<uint32_t>(exposure[1]);
        Trace("    filtered exposure c7.zw = %g %g\n", std::bit_cast<float>(constants[kExposureComponent]), exposure[1]);
        if (tone_map)
        {
          // Keep the range between reports: a single sample can miss a short blackout.
          static uint64_t next_report = 0;
          static float low = INFINITY, high = -INFINITY;
          const float raw = std::bit_cast<float>(values[kExposureComponent]);
          low = std::min(low, raw);
          high = std::max(high, raw);
          if (g.frame_number >= next_report)
          {
            NativeLog("tone map frame %llu ps=%016llX raw=%g..%g c7.zw=%g,%g output brightness=%g contrast=%g AO=%d\n",
                      (unsigned long long)g.frame_number, (unsigned long long)shader_hash, low, high,
                      std::bit_cast<float>(constants[kExposureComponent]), exposure[1],
                      REXCVAR_GET(ao2_brightness), REXCVAR_GET(ao2_contrast), int(REXCVAR_GET(ao2_ambient_occlusion)));
            next_report = g.frame_number + 120;
            low = INFINITY;
            high = -INFINITY;
          }
        }
        if (bloom_scale != 1.0f)
        {
          constants[bloom_component] =
              std::bit_cast<uint32_t>(std::bit_cast<float>(constants[bloom_component]) * bloom_scale);
        }
        return Upload(constants.data(), sizeof(constants));
      }
      State::ConstantUpload &c = g.constant_uploads[pixel ? 1 : 0];
      // A 256-register window touches both banks only when unaligned.
      if (c.generation == g.upload_generation && c.base == base && (base == 256 || c.version0 == r.float_version[0]) &&
          (base == 0 || c.version1 == r.float_version[1]) && c.address)
      {
        return c.address;
      }
      c.address = Upload(values, 256 * 16);
      c.generation = g.upload_generation;
      c.base = base;
      c.version0 = r.float_version[0];
      c.version1 = r.float_version[1];
      return c.address;
    }
    // ------------------------------------------------------------ EDRAM ownership

    // Render targets are separate host textures, but on the guest they are
    // views of the same 10 MB of EDRAM: games reinterpret surfaces (D3D clears
    // color by drawing into a depth surface aliasing it, passes reuse memory
    // with other formats/pitches). Every 32bpp-cell tile remembers which host
    // render target wrote it last; when another one is used over those tiles,
    // their contents are transferred with the bits re-packed (like the SDK's
    // render target cache transfers).
    constexpr uint32_t kEdramTiles = 2048;

    struct EdramLayout
    {
      uint32_t base, pitch_tiles, scale_x, scale_y, tile_w; // tile_w in samples (80 or 40 for 64bpp)
    };

    EdramLayout GetEdramLayout(const RenderTarget &rt)
    {
      EdramLayout l;
      l.base = rt.edram_base;
      l.scale_x = rt.samples >= 4 ? 2 : 1;
      l.scale_y = rt.samples >= 2 ? 2 : 1;
      l.tile_w = rt.is_64bpp ? 40 : 80;
      l.pitch_tiles = ((rt.edram_pitch * l.scale_x + 79) / 80) << (rt.is_64bpp ? 1 : 0);
      return l;
    }

    // Calls fn(tile) for each EDRAM tile covering the pixel rectangle of `rt`.
    template <typename F>
    void ForEachTile(const RenderTarget &rt, const D3D12_RECT &rect, F &&fn)
    {
      EdramLayout l = GetEdramLayout(rt);
      int32_t x1 = std::min<int32_t>(rect.right, int32_t(rt.width));
      int32_t y1 = std::min<int32_t>(rect.bottom, int32_t(rt.height));
      if (rect.left >= x1 || rect.top >= y1)
      {
        return;
      }
      uint32_t c0 = uint32_t(rect.left) * l.scale_x / l.tile_w, c1 = (uint32_t(x1) * l.scale_x - 1) / l.tile_w;
      uint32_t r0 = uint32_t(rect.top) * l.scale_y / 16, r1 = (uint32_t(y1) * l.scale_y - 1) / 16;
      for (uint32_t row = r0; row <= r1; ++row)
      {
        for (uint32_t col = c0; col <= c1; ++col)
        {
          fn((l.base + row * l.pitch_tiles + col) % kEdramTiles);
        }
      }
    }

    // Pixel rectangle of an EDRAM tile in `rt` (32bpp surfaces).
    D3D12_RECT TileRect(const RenderTarget &rt, uint32_t tile)
    {
      EdramLayout l = GetEdramLayout(rt);
      uint32_t rel = (tile + kEdramTiles - l.base) % kEdramTiles;
      uint32_t row = rel / l.pitch_tiles, col = rel % l.pitch_tiles;
      return {LONG(col * l.tile_w / l.scale_x), LONG(row * 16 / l.scale_y), LONG((col + 1) * l.tile_w / l.scale_x),
              LONG((row + 1) * 16 / l.scale_y)};
    }

    // Host-pixel rectangles covering `tiles` of `rt` within `clip` (tiles in
    // row-major order; neighbours in a row are merged).
    void TileRects(const RenderTarget &rt, const std::vector<uint32_t> &tiles, const D3D12_RECT &clip,
                   std::vector<D3D12_RECT> &out)
    {
      out.clear();
      for (uint32_t tile : tiles)
      {
        D3D12_RECT t = TileRect(rt, tile);
        t = {std::max(t.left, clip.left), std::max(t.top, clip.top), std::min(t.right, clip.right),
             std::min(t.bottom, clip.bottom)};
        if (t.left >= t.right || t.top >= t.bottom)
        {
          continue;
        }
        if (!out.empty() && out.back().top == t.top && out.back().bottom == t.bottom && out.back().right == t.left)
        {
          out.back().right = t.right;
        }
        else
        {
          out.push_back(t);
        }
      }
      // Rows with the same extent stack into one rectangle.
      size_t merged = 0;
      for (size_t i = 0; i < out.size(); ++i)
      {
        if (merged && out[merged - 1].left == out[i].left && out[merged - 1].right == out[i].right &&
            out[merged - 1].bottom == out[i].top)
        {
          out[merged - 1].bottom = out[i].bottom;
        }
        else
        {
          out[merged++] = out[i];
        }
      }
      out.resize(merged);
      for (D3D12_RECT &r : out)
      {
        r = ScaleRect(r, rt.scale4);
      }
    }

    // Clears with many rectangles crash the NVIDIA driver (stack buffer
    // overrun inside nvwgf2umx): issue them a few at a time.
    constexpr size_t kMaxClearRects = 8;

    void ClearRtvRects(D3D12_CPU_DESCRIPTOR_HANDLE view, const float color[4], const std::vector<D3D12_RECT> &rects)
    {
      for (size_t i = 0; i < rects.size(); i += kMaxClearRects)
      {
        g.list->ClearRenderTargetView(view, color, UINT(std::min(kMaxClearRects, rects.size() - i)), &rects[i]);
      }
    }

    void ClearDsvRects(D3D12_CPU_DESCRIPTOR_HANDLE view, D3D12_CLEAR_FLAGS flags, float depth, uint8_t stencil,
                       const std::vector<D3D12_RECT> &rects)
    {
      for (size_t i = 0; i < rects.size(); i += kMaxClearRects)
      {
        g.list->ClearDepthStencilView(view, flags, depth, stencil, UINT(std::min(kMaxClearRects, rects.size() - i)),
                                      &rects[i]);
      }
    }

    // Tiles of `rect` (guest pixels) completely inside it.
    // ForEachTile's walk with each tile's rectangle from its row and column
    // (TileRect's divisions per tile were a few % of the GPU thread); a
    // surface running past the end of EDRAM wraps, as TileRect sees it.
    void TilesInside(const RenderTarget &rt, const D3D12_RECT &rect, std::vector<uint32_t> &out)
    {
      out.clear();
      EdramLayout l = GetEdramLayout(rt);
      int32_t x1 = std::min<int32_t>(rect.right, int32_t(rt.width));
      int32_t y1 = std::min<int32_t>(rect.bottom, int32_t(rt.height));
      if (rect.left >= x1 || rect.top >= y1)
      {
        return;
      }
      uint32_t c0 = uint32_t(rect.left) * l.scale_x / l.tile_w, c1 = (uint32_t(x1) * l.scale_x - 1) / l.tile_w;
      uint32_t r0 = uint32_t(rect.top) * l.scale_y / 16, r1 = (uint32_t(y1) * l.scale_y - 1) / 16;
      auto inside = [&](const D3D12_RECT &t) {
        LONG right = std::min(t.right, LONG(rt.width)), bottom = std::min(t.bottom, LONG(rt.height));
        return t.left >= rect.left && t.top >= rect.top && right <= rect.right && bottom <= rect.bottom;
      };
      for (uint32_t row = r0; row <= r1; ++row)
      {
        LONG top = LONG(row * 16 / l.scale_y), bottom = LONG((row + 1) * 16 / l.scale_y);
        for (uint32_t col = c0; col <= c1; ++col)
        {
          uint32_t index = row * l.pitch_tiles + col;
          uint32_t tile = (l.base + index) % kEdramTiles;
          D3D12_RECT t = index < kEdramTiles && col < l.pitch_tiles ? D3D12_RECT{LONG(col * l.tile_w / l.scale_x), top,
                                                          LONG((col + 1) * l.tile_w / l.scale_x), bottom}
                                             : TileRect(rt, tile);
          if (inside(t))
          {
            out.push_back(tile);
          }
        }
      }
    }

    // Records that `tiles` of component `c` of `rt` now hold `value`; tiles
    // with another remembered value are forgotten.
    void SetUniform(RenderTarget &rt, uint32_t c, const std::vector<uint32_t> &tiles, uint32_t value)
    {
      if (rt.is_64bpp)
      {
        return;
      }
      if (rt.uniform_value[c] != value)
      {
        rt.uniform_tiles[c].reset();
        rt.uniform_value[c] = value;
      }
      for (uint32_t tile : tiles)
      {
        rt.uniform_tiles[c].set(tile);
      }
    }

    void ForgetMirrors(RenderTarget &rt, uint32_t c, const D3D12_RECT &rect);

    // Forgets the uniform state of component `c` under `rect` (written by
    // something else than a recognized clear).
    void ForgetUniform(RenderTarget &rt, uint32_t c, const D3D12_RECT &rect)
    {
      if (rt.uniform_tiles[c].any())
      {
        ForEachTile(rt, rect, [&](uint32_t tile) { rt.uniform_tiles[c].reset(tile); });
      }
      ForgetMirrors(rt, c, rect);
    }

    // Component `c` of `rt` under `rect` was written: other surfaces no
    // longer hold a copy of it.
    void ForgetMirrors(RenderTarget &rt, uint32_t c, const D3D12_RECT &rect)
    {
      if (!rt.mirror_count[c])
      {
        return;
      }
      ForEachTile(rt, rect, [&](uint32_t tile) {
        if (g.edram_owner[tile] == &rt && g.edram_mirror[tile][c])
        {
          g.edram_mirror[tile][c] = nullptr;
          --rt.mirror_count[c];
        }
      });
    }

    // Sets the mirrors of `tile`, whose owner goes from `from` to `to`.
    void SetMirrors(uint32_t tile, RenderTarget *from, RenderTarget &to, RenderTarget *m0, RenderTarget *m1)
    {
      RenderTarget **m = g.edram_mirror[tile];
      if (from)
      {
        from->mirror_count[0] -= m[0] ? 1u : 0u;
        from->mirror_count[1] -= m[1] ? 1u : 0u;
      }
      m[0] = m0;
      m[1] = m1;
      to.mirror_count[0] += m0 ? 1u : 0u;
      to.mirror_count[1] += m1 ? 1u : 0u;
    }

    // A transfer from `a` to `b` and back gives the same bits.
    bool LosslessPair(const RenderTarget &a, const RenderTarget &b)
    {
      return a.depth == b.depth && a.edram_format == b.edram_format && a.format == b.format &&
             a.is_64bpp == b.is_64bpp && a.scale4 == b.scale4 && a.fixed16 == b.fixed16;
    }

    // Raw 32-bit EDRAM cells <-> host render target values (ports of the
    // transfer shader's PackColor/UnpackColor) for the formats clears are
    // propagated through: 8_8_8_8, 2_10_10_10 (+AS), 7e3 (+AS), 32_FLOAT.
    bool UniformColorFormat(uint32_t format)
    {
      return format == 0 || format == 2 || format == 10 || format == 3 || format == 12 || format == 14;
    }

    uint32_t Encode7e3(float f)
    {
      f = std::clamp(f, 0.0f, 31.875f);
      uint32_t b;
      std::memcpy(&b, &f, 4);
      uint32_t biased =
          b < 0x3E800000u ? ((b & 0x7FFFFFu) | 0x800000u) >> std::min(125u - (b >> 23), 24u) : b + 0xC2000000u;
      return ((biased + 0x7FFFu + ((biased >> 16) & 1u)) >> 16) & 0x3FFu;
    }

    uint32_t PackColorRaw(const float c[4], uint32_t format)
    {
      auto unorm = [](float v, float max) { return uint32_t(std::lround(std::clamp(v, 0.0f, 1.0f) * max)); };
      switch (format)
      {
      case 2:
      case 10:
        return unorm(c[0], 1023.0f) | (unorm(c[1], 1023.0f) << 10) | (unorm(c[2], 1023.0f) << 20) |
               (unorm(c[3], 3.0f) << 30);
      case 3:
      case 12:
        return Encode7e3(c[0]) | (Encode7e3(c[1]) << 10) | (Encode7e3(c[2]) << 20) | (unorm(c[3], 3.0f) << 30);
      case 14:
      {
        uint32_t v;
        std::memcpy(&v, &c[0], 4);
        return v;
      }
      default:
        return unorm(c[0], 255.0f) | (unorm(c[1], 255.0f) << 8) | (unorm(c[2], 255.0f) << 16) |
               (unorm(c[3], 255.0f) << 24);
      }
    }

    void UnpackColorRaw(uint32_t v, uint32_t format, float out[4])
    {
      switch (format)
      {
      case 2:
      case 10:
        for (uint32_t i = 0; i < 3; ++i)
        {
          out[i] = float((v >> (i * 10)) & 0x3FF) / 1023.0f;
        }
        out[3] = float(v >> 30) / 3.0f;
        break;
      case 3:
      case 12:
        for (uint32_t i = 0; i < 3; ++i)
        {
          out[i] = xenos::Float7e3To32((v >> (i * 10)) & 0x3FF);
        }
        out[3] = float(v >> 30) / 3.0f;
        break;
      case 14:
        std::memcpy(&out[0], &v, 4);
        out[1] = out[2] = out[3] = 0.0f;
        break;
      default:
        for (uint32_t i = 0; i < 4; ++i)
        {
          out[i] = float((v >> (i * 8)) & 0xFF) / 255.0f;
        }
        break;
      }
    }

    uint32_t EncodeDepth24(float depth, uint32_t format)
    {
      depth = std::clamp(depth, 0.0f, 1.0f);
      return format == 1 ? xenos::Float32To20e4(depth, true) : uint32_t(std::lround(depth * 16777215.0f));
    }

    float DecodeDepth24(uint32_t d24, uint32_t format)
    {
      return format == 1 ? xenos::Float20e4To32(d24) : float(d24) / 16777215.0f;
    }

    constexpr char kFloat7e3Hlsl[] = R"(
uint Encode7e3(float f) {
  uint b = asuint(clamp(f, 0.0, 31.875));
  uint biased = b < 0x3E800000u ? ((b & 0x7FFFFFu) | 0x800000u) >> min(125u - (b >> 23), 24u) : b + 0xC2000000u;
  return ((biased + 0x7FFFu + ((biased >> 16) & 1u)) >> 16) & 0x3FFu;
}
float Decode7e3(uint v) {
  uint m = v & 0x7Fu, e = (v >> 7) & 7u;
  return e == 0u ? float(m) / 512.0 : (1.0 + float(m) / 128.0) * exp2(float(e) - 3.0);
}
)";

    const std::string kTransferShader = std::string(kFloat7e3Hlsl) + R"(
cbuffer c : register(b0) {
  uint dst_base; uint dst_pitch_tiles; uint dst_samples; uint dst_format;
  uint src_base; uint src_pitch_tiles; uint src_samples; uint src_format;
  uint owner_id; uint swap_halves; uint stencil_bit;
  uint scales; // host pixels per guest pixel in quarters: destination | source << 8
  uint tile_w; // samples per tile row: 80, or 40 for 64bpp surfaces (copied as is)
  uint exact_depth24; uint clear_left; uint clear_top; uint clear_right; uint clear_bottom;
};
ByteAddressBuffer owners : register(t0, space1);
#if SRC_DEPTH
#if SRC_MS
Texture2DMS<float> src_depth : register(t0);
Texture2DMS<uint2> src_stencil : register(t1);
#define LOAD_DEPTH(p, s) src_depth.Load(int2(p), s)
#define LOAD_STENCIL(p, s) src_stencil.Load(int2(p), s).g
#else
Texture2D<float> src_depth : register(t0);
Texture2D<uint2> src_stencil : register(t1);
#define LOAD_DEPTH(p, s) src_depth.Load(int3(p, 0))
#define LOAD_STENCIL(p, s) src_stencil.Load(int3(p, 0)).g
#endif
#else
#if SRC_MS
Texture2DMS<float4> src_color : register(t0);
#define LOAD_COLOR(p, s) src_color.Load(int2(p), s)
#else
Texture2D<float4> src_color : register(t0);
#define LOAD_COLOR(p, s) src_color.Load(int3(p, 0))
#endif
#endif

float4 vs(uint id : SV_VertexID) : SV_Position {
  float2 uv = float2((id << 1) & 2, id & 2);
  return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

// Xenos 20e4 (D24FS8 depth).
uint Encode20e4(float f) {
  uint b = asuint(clamp(f, 0.0, 1.99999988));
  uint biased = b < 0x38800000u ? ((b & 0x7FFFFFu) | 0x800000u) >> min(113u - (b >> 23), 24u) : b + 0xC8000000u;
  return ((biased + 3u + ((biased >> 3) & 1u)) >> 3) & 0xFFFFFFu;
}

// Raw 32-bit EDRAM cell <-> host values (formats are ColorRenderTargetFormat;
// 16-bit fixed surfaces hold value/32 on the host, i.e. the raw snorm16).
uint PackColor(float4 c, uint format) {
  switch (format) {
    case 2u: case 10u: {
      uint3 rgb = uint3(round(saturate(c.rgb) * 1023.0));
      return rgb.r | (rgb.g << 10) | (rgb.b << 20) | (uint(round(saturate(c.a) * 3.0)) << 30);
    }
    case 3u: case 12u:
      return Encode7e3(c.r) | (Encode7e3(c.g) << 10) | (Encode7e3(c.b) << 20) | (uint(round(saturate(c.a) * 3.0)) << 30);
    case 4u: {
      uint2 s = uint2(int2(round(clamp(c.rg, -1.0, 1.0) * 32767.0))) & 0xFFFFu;
      return s.r | (s.g << 16);
    }
    case 6u: return f32tof16(c.r) | (f32tof16(c.g) << 16);
    case 14u: return asuint(c.r);
    default: {
      uint4 b = uint4(round(saturate(c) * 255.0));
      return b.r | (b.g << 8) | (b.b << 16) | (b.a << 24);
    }
  }
}
float4 UnpackColor(uint v, uint format) {
  switch (format) {
    case 2u: case 10u:
      return float4(float(v & 0x3FFu), float((v >> 10) & 0x3FFu), float((v >> 20) & 0x3FFu), 0.0) /
             float4(1023.0, 1023.0, 1023.0, 1.0) + float4(0.0, 0.0, 0.0, float(v >> 30) / 3.0);
    case 3u: case 12u:
      return float4(Decode7e3(v & 0x3FFu), Decode7e3((v >> 10) & 0x3FFu), Decode7e3((v >> 20) & 0x3FFu),
                    float(v >> 30) / 3.0);
    case 4u: {
      int2 s = int2(v << 16, v) >> 16;
      return float4(max(float2(s) / 32767.0, -1.0), 0.0, 0.0);
    }
    case 6u: return float4(f16tof32(v), f16tof32(v >> 16), 0.0, 0.0);
    case 14u: return float4(asfloat(v), 0.0, 0.0, 0.0);
    default:
      return float4(float(v & 0xFFu), float((v >> 8) & 0xFFu), float((v >> 16) & 0xFFu), float(v >> 24)) / 255.0;
  }
}

// EDRAM sample position <-> host pixel and sample (2x: samples stacked
// vertically, 4x: 2x2).
uint2 SamplePos(uint2 px, uint s, uint samples) {
  if (samples >= 4u) return uint2(px.x * 2u + (s & 1u), px.y * 2u + (s >> 1));
  if (samples == 2u) return uint2(px.x, px.y * 2u + s);
  return px;
}
void PixelOf(uint2 sp, uint samples, out uint2 px, out uint s) {
  if (samples >= 4u) { px = sp >> 1; s = (sp.x & 1u) | ((sp.y & 1u) << 1); }
  else if (samples == 2u) { px = uint2(sp.x, sp.y >> 1); s = sp.y & 1u; }
  else { px = sp; s = 0u; }
}

float Decode20e4(uint v) {
  uint m = v & 0xFFFFFu, e = v >> 20;
  return e == 0u ? float(m) * exp2(-34.0) : (1.0 + float(m) / 1048576.0) * exp2(float(e) - 15.0);
}

#if DST_DEPTH
struct PsOut {
  float depth : SV_Depth;
#if EXPORT_STENCIL
  uint stencil : SV_StencilRef;
#endif
};
PsOut ps(float4 pos : SV_Position, uint sample : SV_SampleIndex) {
#else
float4 ps(float4 pos : SV_Position, uint sample : SV_SampleIndex) : SV_Target {
#endif
  // The EDRAM as the host has it: a surface's host samples are a grid `scale`
  // times finer than its guest samples (a tile is a whole number of them at
  // any scale in quarters), and the same place of that grid is the same
  // sample in every surface of that scale.
  uint dst_scale4 = scales & 0xFFu, src_scale4 = scales >> 8;
  uint2 hs = SamplePos(uint2(pos.xy), sample, dst_samples);
  uint2 dst_tile = uint2(tile_w, 16u) * dst_scale4 / 4u;
  uint2 tc = hs / dst_tile;
  uint tile = (dst_base + tc.y * dst_pitch_tiles + tc.x) & 2047u;
  if (owners.Load(tile * 4u) != owner_id) { discard; }
  uint2 in_tile = hs - tc * dst_tile;
  uint2 src_tile = uint2(tile_w, 16u) * src_scale4 / 4u;
  // Another scale (small render targets, see SmallTarget): the nearest sample.
  if (src_scale4 != dst_scale4) { in_tile = (in_tile * 2u + 1u) * src_scale4 / (dst_scale4 * 2u); }
  // Depth tiles store their two halves swapped relative to color.
  if (swap_halves != 0u) { in_tile.x = (in_tile.x + (src_tile.x >> 1)) % src_tile.x; }
  uint rel = (tile + 2048u - src_base) & 2047u;
  uint2 ss = uint2(rel % src_pitch_tiles, rel / src_pitch_tiles) * src_tile + in_tile;
  uint2 sp; uint si;
  PixelOf(ss, src_samples, sp, si);
#if SRC_DEPTH
  float d = LOAD_DEPTH(sp, si);
  uint d24 = src_format == 1u ? Encode20e4(d) : uint(round(saturate(d) * 16777215.0));
  // Fast clears can alias color memory. Keep the guest's exact bits at
  // partial tiles too, where the normal uniform-tile shortcut cannot help.
  if (sp.x >= clear_left && sp.x < clear_right && sp.y >= clear_top && sp.y < clear_bottom) {
    d24 = exact_depth24;
  }
  uint raw = (d24 << 8) | (LOAD_STENCIL(sp, si) & 0xFFu);
#else
  float4 color = LOAD_COLOR(sp, si);
#if !DST_DEPTH
  // 64bpp: both surfaces have the same format.
  if (tile_w == 40u) { return color; }
#endif
  uint raw = PackColor(color, src_format);
#endif
#if DST_DEPTH
  // Depth pass (stencil_bit == 0), then one pass per stencil bit.
  if (stencil_bit != 0u && (raw & stencil_bit) == 0u) { discard; }
  PsOut o;
#if EXPORT_STENCIL
  o.stencil = raw & 255u;
#endif
  o.depth = dst_format == 1u ? Decode20e4(raw >> 8) : float(raw >> 8) / 16777215.0;
  return o;
#else
  return UnpackColor(raw, dst_format);
#endif
}
)";

    bool InitTransferPipelines()
    {
      D3D12_DESCRIPTOR_RANGE range = {};
      range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      range.NumDescriptors = 2;
      D3D12_ROOT_PARAMETER p[3] = {};
      p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      p[0].DescriptorTable.NumDescriptorRanges = 1;
      p[0].DescriptorTable.pDescriptorRanges = &range;
      p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      p[1].Constants.Num32BitValues = 18;
      p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      p[2].Descriptor.RegisterSpace = 1;
      p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_ROOT_SIGNATURE_DESC desc = {};
      desc.NumParameters = 3;
      desc.pParameters = p;
      ComPtr<ID3DBlob> blob, error;
      if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) ||
          FAILED(g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g.transfer_root))))
      {
        return false;
      }
      g.transfer_vs = Compile(kTransferShader.c_str(), "vs", "vs_5_1");
      D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
      const bool export_stencil = SUCCEEDED(g.device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS,
          &options, sizeof(options))) && options.PSSpecifiedStencilRefSupported;
      for (uint32_t variant = 0; variant < (export_stencil ? 12u : 8u); ++variant)
      {
        D3D_SHADER_MACRO macros[] = {{"SRC_DEPTH", (variant & 2) ? "1" : "0"},
                                     {"SRC_MS", (variant & 1) ? "1" : "0"},
                                     {"DST_DEPTH", variant >= 4 ? "1" : "0"},
                                     {"EXPORT_STENCIL", variant >= 8 ? "1" : "0"},
                                     {nullptr, nullptr}};
        ComPtr<ID3DBlob> code, errors;
        if (FAILED(ShaderCompiler()(kTransferShader.data(), kTransferShader.size(), nullptr, macros, nullptr, "ps", "ps_5_1",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
        {
          NativeLog("transfer shader %u failed: %s\n", variant,
                    errors ? static_cast<const char *>(errors->GetBufferPointer()) : "?");
          if (variant >= 8)
            continue;
          return false;
        }
        auto *b = static_cast<const uint8_t *>(code->GetBufferPointer());
        g.transfer_ps[variant].assign(b, b + code->GetBufferSize());
      }
      return !g.transfer_vs.empty();
    }

    // 0 = color/depth, 1..8 = individual bits, 9 = depth + stencil, 10 = stencil only.
    ID3D12PipelineState *GetTransferPipeline(uint32_t variant, DXGI_FORMAT format, uint32_t samples,
                                             uint32_t stencil_bit_index)
    {
      uint32_t key = (stencil_bit_index << 24) | (variant << 16) | (samples << 8) | uint32_t(format);
      auto it = g.transfer_pipelines.find(key);
      if (it != g.transfer_pipelines.end())
      {
        return it->second.Get();
      }
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
      d.pRootSignature = g.transfer_root.Get();
      d.VS = {g.transfer_vs.data(), g.transfer_vs.size()};
      const auto &ps = g.transfer_ps[stencil_bit_index >= 9 ? variant + 4 : variant];
      d.PS = {ps.data(), ps.size()};
      d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      d.SampleMask = UINT_MAX;
      d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.DepthClipEnable = TRUE;
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      if (variant & 4)
      {
        d.DSVFormat = format;
        auto &dss = d.DepthStencilState;
        if (!stencil_bit_index || stencil_bit_index == 9)
        {
          dss.DepthEnable = TRUE;
          dss.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
          dss.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        }
        if (stencil_bit_index)
        {
          dss.StencilEnable = TRUE;
          dss.StencilReadMask = 0xFF;
          dss.StencilWriteMask = stencil_bit_index >= 9 ? 0xFF : uint8_t(1u << (stencil_bit_index - 1));
          dss.FrontFace = {D3D12_STENCIL_OP_REPLACE, D3D12_STENCIL_OP_REPLACE, D3D12_STENCIL_OP_REPLACE,
                           D3D12_COMPARISON_FUNC_ALWAYS};
          dss.BackFace = dss.FrontFace;
        }
      }
      else
      {
        d.NumRenderTargets = 1;
        d.RTVFormats[0] = format;
      }
      d.SampleDesc.Count = samples;
      ComPtr<ID3D12PipelineState> pso;
      const auto internal_start = std::chrono::steady_clock::now();
      if (FAILED(g.device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
      {
        NativeLog("transfer pipeline failed (variant %u format %u samples %u)\n", variant, unsigned(format), samples);
      }
      g.frame_internal_pso_ns += Elapsed(internal_start);
      g.transfer_pipelines.emplace(key, pso);
      return pso.Get();
    }

    // Copies the tiles of `rect` currently owned by `src` into `dst`.
    // `do_depth` / `do_stencil` select the parts of a depth destination;
    // `stencil_rects` (host pixels) are the source's tiles, where the
    // stencil is cleared before the per-bit passes.
    void TransferTiles(RenderTarget &dst, RenderTarget &src, const D3D12_RECT &rect, D3D12_GPU_VIRTUAL_ADDRESS owners,
                       bool do_depth = true, bool do_stencil = true,
                       const std::vector<D3D12_RECT> *stencil_rects = nullptr)
    {
      Frame &f = CurrentFrame();
      if (f.views_used + 2 > kViewsPerFrame)
      {
        return;
      }
      uint32_t variant = (dst.depth ? 4u : 0u) | (src.depth ? 2u : 0u) | (src.samples > 1 ? 1u : 0u);
      // On capable devices write all eight stencil bits in one pass. The
      // tile-owner discard preserves neighbouring tiles without a preclear.
      ID3D12PipelineState *single = dst.depth && do_stencil && !g.transfer_ps[variant + 4].empty()
          ? GetTransferPipeline(variant, dst.format, dst.samples, do_depth ? 9 : 10) : nullptr;
      ID3D12PipelineState *pso = single ? single : GetTransferPipeline(variant, dst.format, dst.samples, 0);
      if (!pso)
      {
        return;
      }
      uint32_t slot = g.frame_index * kViewsPerFrame + f.views_used;
      f.views_used += 2;
      D3D12_CPU_DESCRIPTOR_HANDLE cpu = g.view_heap->GetCPUDescriptorHandleForHeapStart();
      cpu.ptr += uint64_t(slot) * g.view_size;
      D3D12_GPU_DESCRIPTOR_HANDLE gpu = g.view_heap->GetGPUDescriptorHandleForHeapStart();
      gpu.ptr += uint64_t(slot) * g.view_size;
      bool ms = src.samples > 1;
      D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
      sd.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
      sd.Texture2D.MipLevels = 1;
      sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      if (src.depth)
      {
        bool f32 = src.format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        sd.Format = f32 ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS : DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
        g.device->CreateShaderResourceView(src.resource.Get(), &sd, cpu);
        sd.Format = f32 ? DXGI_FORMAT_X32_TYPELESS_G8X24_UINT : DXGI_FORMAT_X24_TYPELESS_G8_UINT;
        if (!ms)
        {
          sd.Texture2D.PlaneSlice = 1;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE cpu1 = cpu;
        cpu1.ptr += g.view_size;
        g.device->CreateShaderResourceView(src.resource.Get(), &sd, cpu1);
      }
      else
      {
        sd.Format = src.format;
        g.device->CreateShaderResourceView(src.resource.Get(), &sd, cpu);
        D3D12_CPU_DESCRIPTOR_HANDLE cpu1 = cpu;
        cpu1.ptr += g.view_size;
        g.device->CopyDescriptorsSimple(1, cpu1, g.null_srv_2d, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
      }
      EdramLayout dl = GetEdramLayout(dst), sl = GetEdramLayout(src);
      const D3D12_RECT clear = ScaleRect(src.exact_depth_clear, src.scale4);
      uint32_t constants[] = {dl.base,      dl.pitch_tiles, dst.samples,                 dst.edram_format,
                                sl.base,      sl.pitch_tiles, src.samples,                 src.edram_format,
                                src.edram_id, uint32_t(src.depth != dst.depth), 0, dst.scale4 | (src.scale4 << 8),
                                dl.tile_w, src.exact_depth24, uint32_t(clear.left), uint32_t(clear.top),
                                uint32_t(clear.right), uint32_t(clear.bottom)};
      Transition(src.resource.Get(), src.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(dst.resource.Get(), dst.state,
                 dst.depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET);
      auto *list = g.list.Get();
      if (dst.depth)
      {
        g.bound.valid = false;
        list->OMSetRenderTargets(0, nullptr, FALSE, &dst.view);
      }
      else
      {
        g.bound.valid = false;
        list->OMSetRenderTargets(1, &dst.view, FALSE, nullptr);
      }
      D3D12_VIEWPORT vp = {0.0f, 0.0f, float(ScaleSize(dst.width, dst.scale4)),
                           float(ScaleSize(dst.height, dst.scale4)), 0.0f, 1.0f};
      D3D12_RECT host_rect = ScaleRect(rect, dst.scale4);
      list->RSSetViewports(1, &vp);
      list->RSSetScissorRects(1, &host_rect);
      list->SetGraphicsRootSignature(g.transfer_root.Get());
      list->SetPipelineState(pso);
      list->SetGraphicsRootDescriptorTable(0, gpu);
      list->SetGraphicsRoot32BitConstants(1, UINT(std::size(constants)), constants, 0);
      list->SetGraphicsRootShaderResourceView(2, owners);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      GpuMark(kGpuTransfer);
      uint32_t stamp_begin = g_trace ? GpuStamp(kGpuTransfer) : UINT32_MAX;
      Crumb("transfer", uint64_t(src.resource.Get()), uint64_t(dst.resource.Get()), variant,
            (uint64_t(rect.right) << 32) | uint64_t(rect.bottom));
      if (!dst.depth || do_depth || single)
      {
        list->DrawInstanced(3, 1, 0, 0);
      }
      if (dst.depth && do_stencil && !single)
      {
        // Stencil: cleared, then one pass per bit (no shader stencil export).
        Crumb("transfer stencil clear", uint64_t(dst.resource.Get()), uint64_t(rect.right), uint64_t(rect.bottom));
        if (stencil_rects && !stencil_rects->empty())
        {
          ClearDsvRects(dst.view, D3D12_CLEAR_FLAG_STENCIL, 0.0f, 0, *stencil_rects);
        }
        else if (RectFits(dst.resource.Get(), host_rect, "transfer stencil clear"))
        {
          list->ClearDepthStencilView(dst.view, D3D12_CLEAR_FLAG_STENCIL, 0.0f, 0, 1, &host_rect);
        }
        list->OMSetStencilRef(0xFF);
        for (uint32_t bit = 0; bit < 8; ++bit)
        {
          ID3D12PipelineState *stencil_pso = GetTransferPipeline(variant, dst.format, dst.samples, bit + 1);
          if (!stencil_pso)
          {
            break;
          }
          constants[10] = 1u << bit;
          list->SetPipelineState(stencil_pso);
          list->SetGraphicsRoot32BitConstants(1, UINT(std::size(constants)), constants, 0);
          list->DrawInstanced(3, 1, 0, 0);
        }
      }
      if (stamp_begin != UINT32_MAX)
      {
        uint32_t stamp_end = GpuStamp(kGpuTransfer);
        if (stamp_end != UINT32_MAX)
        {
          // Listed with the draw it precedes: "vs" 0xE, "ps" the destination's base, format and parts.
          g.draw_timings_slot = g.frame_index;
          g.draw_timings.push_back({g.draws, 0xEull,
                                    (uint64_t(dst.edram_base) << 32) | (uint64_t(dst.edram_format) << 8) |
                                        (dst.depth ? 1u : 0u) | (do_depth ? 2u : 0u) | (do_stencil ? 4u : 0u),
                                    stamp_begin, stamp_end,
                                    uint32_t(rect.right - rect.left) * uint32_t(rect.bottom - rect.top)});
        }
      }
      ++g.transfers;
      Trace("  transfer -> %s base %u fmt %u pitch %u x%u <- %s base %u fmt %u pitch %u x%u rect %d,%d-%d,%d\n",
            dst.depth ? "depth" : "color", dst.edram_base, dst.edram_format, dst.edram_pitch, dst.samples,
            src.depth ? "depth" : "color", src.edram_base, src.edram_format, src.edram_pitch, src.samples,
            int(rect.left), int(rect.top), int(rect.right), int(rect.bottom));
    }

    // True if `rect` of `rt` consists of whole EDRAM tiles (up to the surface edge).
    bool TileAligned(const RenderTarget &rt, const D3D12_RECT &rect)
    {
      EdramLayout l = GetEdramLayout(rt);
      auto aligned = [](LONG v, LONG edge, uint32_t scale, uint32_t tile) {
        return v >= edge || (uint32_t(v) * scale) % tile == 0;
      };
      return aligned(rect.left, LONG(rt.width), l.scale_x, l.tile_w) &&
             aligned(rect.right, LONG(rt.width), l.scale_x, l.tile_w) &&
             aligned(rect.top, LONG(rt.height), l.scale_y, 16) && aligned(rect.bottom, LONG(rt.height), l.scale_y, 16);
    }

    // Brings what `src` left in `tiles` (owned by it, inside `clip`) into
    // `dst`: the parts in `needed` (1 = color / depth, 2 = stencil). Tiles
    // holding a known uniform value are cleared; only the others are
    // transferred, over their bounding rectangle.
    void TransferOrClear(RenderTarget &dst, RenderTarget &src, const std::vector<uint32_t> &tiles,
                         const D3D12_RECT &clip, uint32_t needed)
    {
      if (tiles.empty() || !needed)
      {
        return;
      }
      static std::vector<uint32_t> clear_tiles, pass_tiles;
      static std::vector<D3D12_RECT> rects;
      clear_tiles.clear();
      pass_tiles.clear();
      bool can_clear = !src.is_64bpp && !dst.is_64bpp && (src.depth || UniformColorFormat(src.edram_format)) &&
                       (dst.depth || UniformColorFormat(dst.edram_format));
      // Known bits of the raw cell: 8..31 (color / depth) and 0..7 (stencil).
      auto high_known = [&](uint32_t tile) { return src.uniform_tiles[0][tile]; };
      auto low_known = [&](uint32_t tile) { return src.uniform_tiles[src.depth ? 1 : 0][tile]; };
      bool want_high = !dst.depth || (needed & 1), want_low = !dst.depth || (needed & 2);
      for (uint32_t tile : tiles)
      {
        bool known = can_clear && (!want_high || high_known(tile)) && (!want_low || low_known(tile));
        (known ? clear_tiles : pass_tiles).push_back(tile);
      }
      uint32_t raw = src.depth ? ((src.uniform_value[0] & ~0xFFu) | (src.uniform_value[1] & 0xFFu)) : src.uniform_value[0];
      if (!clear_tiles.empty())
      {
        TileRects(dst, clear_tiles, clip, rects);
        GpuMark(kGpuClear);
        if (!dst.depth)
        {
          float c[4];
          UnpackColorRaw(raw, dst.edram_format, c);
          Transition(dst.resource.Get(), dst.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          ClearRtvRects(dst.view, c, rects);
          SetUniform(dst, 0, clear_tiles, raw);
        }
        else
        {
          Transition(dst.resource.Get(), dst.state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
          D3D12_CLEAR_FLAGS flags = D3D12_CLEAR_FLAGS(((needed & 1) ? D3D12_CLEAR_FLAG_DEPTH : 0) |
                                                      ((needed & 2) ? D3D12_CLEAR_FLAG_STENCIL : 0));
          ClearDsvRects(dst.view, flags, DecodeDepth24(raw >> 8, dst.edram_format), uint8_t(raw & 0xFF), rects);
          if (needed & 1)
          {
            SetUniform(dst, 0, clear_tiles, raw & ~0xFFu);
          }
          if (needed & 2)
          {
            SetUniform(dst, 1, clear_tiles, raw & 0xFFu);
          }
        }
        ++g.transfers_cleared;
      }
      if (pass_tiles.empty())
      {
        return;
      }
      // The rest: a real transfer limited to these tiles (owner snapshot with
      // only them) and their bounding rectangle.
      void *mapped = nullptr;
      D3D12_GPU_VIRTUAL_ADDRESS owners = Upload(nullptr, kEdramTiles * 4, 256, &mapped);
      if (!owners)
      {
        return;
      }
      auto *ids = static_cast<uint32_t *>(mapped);
      std::memset(ids, 0, kEdramTiles * 4);
      D3D12_RECT bounds = TileRect(dst, pass_tiles[0]);
      for (uint32_t tile : pass_tiles)
      {
        ids[tile] = src.edram_id;
        D3D12_RECT t = TileRect(dst, tile);
        bounds = {std::min(bounds.left, t.left), std::min(bounds.top, t.top), std::max(bounds.right, t.right),
                  std::max(bounds.bottom, t.bottom)};
      }
      bounds = {std::max(bounds.left, clip.left), std::max(bounds.top, clip.top), std::min(bounds.right, clip.right),
                std::min(bounds.bottom, clip.bottom)};
      if (bounds.left >= bounds.right || bounds.top >= bounds.bottom)
      {
        return;
      }
      if (!dst.depth)
      {
        TransferTiles(dst, src, bounds, owners);
        for (uint32_t tile : pass_tiles)
        {
          dst.uniform_tiles[0].reset(tile);
        }
        return;
      }
      // Depth destination: parts uniform in all of these tiles are cleared.
      bool high_all = can_clear, low_all = can_clear;
      for (uint32_t tile : pass_tiles)
      {
        high_all = high_all && high_known(tile);
        low_all = low_all && low_known(tile);
      }
      bool pass_depth = (needed & 1) && !high_all, pass_stencil = (needed & 2) && !low_all;
      TileRects(dst, pass_tiles, clip, rects);
      TransferTiles(dst, src, bounds, owners, pass_depth, pass_stencil, &rects);
      if (((needed & 1) && high_all) || ((needed & 2) && low_all))
      {
        GpuMark(kGpuClear);
        D3D12_CLEAR_FLAGS flags = D3D12_CLEAR_FLAGS((((needed & 1) && high_all) ? D3D12_CLEAR_FLAG_DEPTH : 0) |
                                                    (((needed & 2) && low_all) ? D3D12_CLEAR_FLAG_STENCIL : 0));
        ClearDsvRects(dst.view, flags, DecodeDepth24(raw >> 8, dst.edram_format), uint8_t(raw & 0xFF), rects);
      }
      for (uint32_t c = 0; c < 2; ++c)
      {
        if (!(needed & (1u << c)))
        {
          continue;
        }
        bool known = c == 0 ? high_all : low_all;
        if (known)
        {
          SetUniform(dst, c, pass_tiles, c == 0 ? (raw & ~0xFFu) : (raw & 0xFFu));
        }
        else
        {
          for (uint32_t tile : pass_tiles)
          {
            dst.uniform_tiles[c].reset(tile);
          }
        }
      }
    }

    // Makes `rt` the owner of the EDRAM tiles under `rect`, first bringing in
    // the contents other render targets left there - except the parts the
    // caller overwrites (`overwrite`: 1 = color / depth, 2 = stencil) in the
    // tiles `rect` covers completely, and the stencil of depth surfaces no
    // draw ever tested.
    void ClaimEdram(RenderTarget &rt, D3D12_RECT rect, uint32_t overwrite = 0)
    {
      rect.left = std::max<LONG>(rect.left, 0);
      rect.top = std::max<LONG>(rect.top, 0);
      rect.right = std::min<LONG>(rect.right, LONG(rt.width));
      rect.bottom = std::min<LONG>(rect.bottom, LONG(rt.height));
      if (rect.left >= rect.right || rect.top >= rect.bottom)
      {
        return;
      }
      rt.exact_depth_clear = {};
      // Transfers between unrelated surfaces leave this claim intact.
      if (rect.left >= rt.claimed.left &&
          rect.top >= rt.claimed.top && rect.right <= rt.claimed.right && rect.bottom <= rt.claimed.bottom)
      {
        return;
      }
      RenderTarget *sources[8] = {};
      uint32_t source_count = 0;
      bool changed = false;
      ForEachTile(rt, rect, [&](uint32_t tile) {
        RenderTarget *owner = g.edram_owner[tile];
        if (owner == &rt)
        {
          return;
        }
        changed = true;
        if (owner && source_count < 8 && std::find(sources, sources + source_count, owner) == sources + source_count)
        {
          sources[source_count++] = owner;
        }
      });
      uint32_t needed = rt.depth ? (rt.stencil_used ? 3u : 1u) : 1u;
      // 64bpp surfaces exchange contents only with 64bpp surfaces of the same
      // format (no re-packing); otherwise they only take ownership.
      static std::bitset<2048> handled;
      handled.reset();
      if (source_count)
      {
        static std::vector<uint32_t> inside, need_tiles[4];
        static std::bitset<2048> inside_mask;
        inside_mask.reset();
        if (overwrite)
        {
          TilesInside(rt, rect, inside);
          for (uint32_t tile : inside)
          {
            inside_mask.set(tile);
          }
        }
        for (uint32_t i = 0; i < source_count; ++i)
        {
          RenderTarget &src = *sources[i];
          if (src.is_64bpp != rt.is_64bpp ||
              (rt.is_64bpp && (src.depth || rt.depth || src.edram_format != rt.edram_format || src.format != rt.format)))
          {
            continue;
          }
          // Tiles by the parts they need: what the caller does not overwrite
          // and `rt` does not still hold itself (an unchanged mirror).
          bool lossless = REXCVAR_GET(ao2_native_gpu_edram_mirrors) && LosslessPair(rt, src);
          for (auto &bucket : need_tiles)
          {
            bucket.clear();
          }
          bool any_interior = false;
          ForEachTile(rt, rect, [&](uint32_t tile) {
            if (g.edram_owner[tile] != &src)
            {
              return;
            }
            uint32_t want = inside_mask[tile] ? needed & ~overwrite : needed;
            any_interior = any_interior || inside_mask[tile];
            uint32_t held = 0;
            if (lossless)
            {
              held = (g.edram_mirror[tile][0] == &rt ? 1u : 0u) | (g.edram_mirror[tile][1] == &rt ? 2u : 0u);
              g.transfers_mirrored += std::popcount(want & held);
            }
            need_tiles[want & ~held].push_back(tile);
            // Afterwards `src` holds what `rt` has in the parts brought in or
            // already held. A stencil `rt` never uses stays where it was:
            // in `src` if it used it, else in the surface mirroring it.
            uint32_t same = lossless ? (want | held) & needed : 0;
            RenderTarget *stencil = nullptr;
            if (lossless && rt.depth)
            {
              RenderTarget *kept = src.stencil_used ? &src : g.edram_mirror[tile][1];
              stencil = (needed & 2) ? ((same & 2) ? &src : nullptr) : (kept != &rt ? kept : nullptr);
            }
            SetMirrors(tile, &src, rt, (same & 1) ? &src : nullptr, stencil);
            handled.set(tile);
          });
          if (any_interior && !(needed & ~overwrite))
          {
            ++g.transfers_skipped;
          }
          for (uint32_t parts = 1; parts < 4; ++parts)
          {
            TransferOrClear(rt, src, need_tiles[parts], rect, parts);
          }
        }
      }
      if (changed)
      {
        Trace("  claim %s base %u fmt %u pitch %u x%u rect %d,%d-%d,%d from %u owners\n", rt.depth ? "depth" : "color",
              rt.edram_base, rt.edram_format, rt.edram_pitch, rt.samples, int(rect.left), int(rect.top),
              int(rect.right), int(rect.bottom), source_count);
        ForEachTile(rt, rect, [&](uint32_t tile) {
          if (g.edram_owner[tile] != &rt && !handled[tile])
          {
            SetMirrors(tile, g.edram_owner[tile], rt, nullptr, nullptr);
          }
          if (auto *old = g.edram_owner[tile]; old && old != &rt)
            old->claimed = {};
          g.edram_owner[tile] = &rt;
        });
      }
      rt.claimed = rect;
    }

    // The full scene Z/S clear and bloom's black clear also use a 4x
    // alias, then immediately return to the 1x surface. For whole tiles,
    // both layouts clear exactly the same samples. Preserve the depth
    // conversion that TransferOrClear would perform on the change of owner.
    bool ClearAlias(RenderTarget &alias, const D3D12_RECT &rect, uint32_t depth24, uint8_t stencil)
    {
      if (alias.samples != 4 || rect.left || rect.top || !TileAligned(alias, rect) ||
          rect.right <= 0 || rect.bottom <= 0 || rect.right > LONG(alias.width) || rect.bottom > LONG(alias.height))
        return false;
      if (alias.depth)
      {
        if (alias.edram_base || alias.edram_pitch != 640 || rect.right != 640 || rect.bottom != 360 ||
            alias.edram_format != 1)
          return false;
      }
      else if (alias.edram_base != 1624 || !alias.fixed16 || !alias.is_64bpp ||
               (alias.edram_pitch != 200 && alias.edram_pitch != 120 && alias.edram_pitch != 40))
        return false;
      auto *dst = GetRenderTarget(alias.edram_base, alias.edram_format, alias.depth, alias.edram_pitch * 2,
                                  xenos::MsaaSamples::k1X);
      D3D12_RECT area = {0, 0, rect.right * 2, rect.bottom * 2};
      if (!dst || !LosslessPair(alias, *dst) || area.bottom > LONG(dst->height) || !TileAligned(*dst, area) ||
          GetEdramLayout(*dst).pitch_tiles != GetEdramLayout(alias).pitch_tiles)
        return false;
      D3D12_RECT host = ScaleRect(area, dst->scale4);
      if (dst->depth)
        dst->stencil_used = true;
      ClaimEdram(*dst, area, dst->depth ? 3u : 1u);
      ForgetUniform(*dst, 0, area);
      GpuMark(kGpuClear);
      if (dst->depth)
      {
        ForgetUniform(*dst, 1, area);
        Transition(dst->resource.Get(), dst->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        g.list->ClearDepthStencilView(dst->view, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                      DecodeDepth24(depth24, dst->edram_format), stencil, 1, &host);
        static std::vector<uint32_t> tiles;
        TilesInside(*dst, area, tiles);
        SetUniform(*dst, 0, tiles, depth24 << 8);
        SetUniform(*dst, 1, tiles, stencil);
        dst->exact_depth_clear = area;
        dst->exact_depth24 = depth24;
      }
      else
      {
        Transition(dst->resource.Get(), dst->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        constexpr float black[4] = {};
        g.list->ClearRenderTargetView(dst->view, black, 1, &host);
      }
      Trace("    direct alias clear base %u pitch %u\n", dst->edram_base, dst->edram_pitch);
      return true;
    }

    // D3D clears the stencil through a 4x alias of the live 1x depth
    // surface. A whole 4x pixel covers a 2x2 block in the same EDRAM
    // tiles. Keep the 1x surface authoritative instead of transferring
    // depth to the alias and back for a stencil-only operation.
    bool ClearSceneStencil(RenderTarget &alias, const D3D12_RECT &rect, uint8_t value)
    {
      if (alias.samples != 4 || alias.edram_base != 0 || alias.edram_pitch != 640 ||
          rect.left || rect.top || rect.right != 640 || rect.bottom != 360)
        return false;
      RenderTarget *owner = g.edram_owner[0];
      if (!owner || !owner->depth || owner->samples != 1 || owner->edram_base != 0 ||
          owner->edram_pitch != 1280 || owner->height < 720 || !LosslessPair(alias, *owner))
        return false;
      // 1280/80 tiles per row, 720/16 rows. Both ends are tile aligned.
      constexpr uint32_t count = (1280 / 80) * (720 / 16);
      for (uint32_t t = 0; t < count; ++t)
        if (g.edram_owner[t] != owner)
          return false;
      const D3D12_RECT scene = {0, 0, 1280, 720};
      D3D12_RECT host = ScaleRect(scene, owner->scale4);
      Transition(owner->resource.Get(), owner->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
      GpuMark(kGpuClear);
      g.list->ClearDepthStencilView(owner->view, D3D12_CLEAR_FLAG_STENCIL, 0.0f, value, 1, &host);
      owner->stencil_used = true;
      ForgetMirrors(*owner, 1, scene);
      if (owner->uniform_value[1] != value)
      {
        owner->uniform_tiles[1].reset();
        owner->uniform_value[1] = value;
      }
      for (uint32_t t = 0; t < count; ++t)
        owner->uniform_tiles[1].set(t);
      Trace("    stencil clear in scene depth, value %u\n", unsigned(value));
      return true;
    }

    // ------------------------------------------------------------ Resolve write back

    // Scaled destinations up to this size (guest texels) are written back
    // from their guest-sized copies; of larger ones (a full pass each for a
    // few texels) the host texel at each texel's centre is taken.
    constexpr uint32_t kWritebackReducedTexels = 256 * 256;

    // Copies texels [x0, x1) x [y0, y1) of a resolve destination (of scale
    // `scale4`) to the frame's readback buffer, to be stored to guest memory
    // when done.
    void SnapshotWriteback(Writeback &wb);

    void QueueWriteback(ID3D12Resource *texture, D3D12_RESOURCE_STATES &state, DXGI_FORMAT format, uint32_t scale4,
                        uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, uint32_t dest_base, uint32_t dest_pitch,
                        uint32_t bytes_per_texel, xenos::Endian128 endian)
    {
      Frame &f = CurrentFrame();
      D3D12_RECT host = ScaleRect(D3D12_RECT{LONG(x0), LONG(y0), LONG(x1), LONG(y1)}, scale4);
      uint32_t w = uint32_t(host.right - host.left), h = uint32_t(host.bottom - host.top);
      uint32_t row_pitch = (w * bytes_per_texel + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                           ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
      uint64_t offset = (f.readback_offset + D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1) &
                        ~uint64_t(D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1);
      if (offset + uint64_t(row_pitch) * h > kReadbackSize)
      {
        return;
      }
      f.readback_offset = offset + uint64_t(row_pitch) * h;
      Transition(texture, state, D3D12_RESOURCE_STATE_COPY_SOURCE);
      D3D12_TEXTURE_COPY_LOCATION dst = {f.readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
      dst.PlacedFootprint.Offset = offset;
      dst.PlacedFootprint.Footprint = {format, w, h, 1, row_pitch};
      D3D12_TEXTURE_COPY_LOCATION src = {texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
      D3D12_BOX box = {UINT(host.left), UINT(host.top), 0, UINT(host.right), UINT(host.bottom), 1};
      GpuMark(kGpuCopy);
      Crumb("writeback copy", uint64_t(texture), format, (uint64_t(x1) << 32) | x0, (uint64_t(y1) << 32) | y0);
      if (!BoxFits(texture, box, "writeback copy"))
      {
        f.readback_offset = offset;
        return;
      }
      g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
      f.writebacks.push_back({offset, row_pitch, x0, y0, x1 - x0, y1 - y0, dest_base, dest_pitch, bytes_per_texel,
                              endian, scale4, uint32_t(host.left), uint32_t(host.top), {}, {}});
      SnapshotWriteback(f.writebacks.back());
      ++g.writebacks;
    }

    uint32_t SwapWord(uint32_t v, xenos::Endian128 endian)
    {
      switch (endian)
      {
      case xenos::Endian128::k8in16: return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
      case xenos::Endian128::k8in32: return __builtin_bswap32(v);
      case xenos::Endian128::k16in32: return (v >> 16) | (v << 16);
      default: return v;
      }
    }

    // Guest address of texel (x, y) of a write-back (tiled destination).
    uint32_t WritebackAddress(const Writeback &wb, uint32_t x, uint32_t y)
    {
      uint32_t bpp_log2 = wb.bytes_per_texel == 16 ? 4 : (wb.bytes_per_texel == 8 ? 3 : (wb.bytes_per_texel == 2 ? 1 : 2));
      uint32_t pitch_aligned = (std::max(wb.dest_pitch, 1u) + 31) & ~31u;
      return wb.dest_base +
             uint32_t(texture_util::GetTiledOffset2D(int32_t(wb.x0 + x), int32_t(wb.y0 + y), pitch_aligned, bpp_log2));
    }

    // Texel addresses and what the destination holds now, texel by texel
    // (unreadable texels: zeros). Readability is checked once for the whole
    // range when it is all there (the usual case), texel by texel otherwise.
    void SnapshotWriteback(Writeback &wb)
    {
      size_t texels = size_t(wb.width) * wb.height;
      wb.addresses.resize(texels);
      wb.before.assign(texels * wb.bytes_per_texel, 0);
      uint32_t lowest = UINT32_MAX, highest = 0;
      for (uint32_t y = 0, i = 0; y < wb.height; ++y)
      {
        for (uint32_t x = 0; x < wb.width; ++x, ++i)
        {
          uint32_t address = WritebackAddress(wb, x, y);
          wb.addresses[i] = address;
          lowest = std::min(lowest, address);
          highest = std::max(highest, address + wb.bytes_per_texel);
        }
      }
      bool all = texels && IsGuestPhysicalReadable(lowest, highest - lowest);
      uint8_t *out = wb.before.data();
      rex::memory::Memory *mem = Mem();
      for (uint32_t &address : wb.addresses)
      {
        if (all || IsGuestPhysicalReadable(address, wb.bytes_per_texel))
        {
          std::memcpy(out, mem->TranslatePhysical(address), wb.bytes_per_texel);
        }
        else
        {
          address = UINT32_MAX;
        }
        out += wb.bytes_per_texel;
      }
      wb.lowest = texels ? lowest : 0;
      wb.highest = texels ? highest : 0;
    }

    // Bytes the last write-back to each destination stored (texel order): the
    // next frames' resolves to the same place were recorded before it landed.
    std::unordered_map<uint32_t, std::vector<uint8_t>> g_written_back;

    // Stores the read back texels of a completed frame into guest memory
    // (tiled, endian-swapped like the GPU's resolve would have). This runs
    // frames after the guest saw the resolve done: texels the CPU changed in
    // the meantime (the memory was freed and reused, e.g. by the heap) keep
    // the CPU's data. Unchanged = as recorded, or as our last write-back left it.
    void ApplyWritebacks(Frame &f)
    {
      rex::memory::Memory *mem = Mem();
      for (const Writeback &wb : f.writebacks)
      {
        // The memory may have been released since the resolve.
        if (wb.highest > wb.lowest && !IsGuestPhysicalReadable(wb.lowest, wb.highest - wb.lowest))
        {
          continue;
        }
        const uint32_t *address = wb.addresses.data();
        const uint8_t *before = wb.before.data();
        std::vector<uint8_t> &last = g_written_back[wb.dest_base];
        const uint8_t *ours = last.size() == wb.before.size() ? last.data() : nullptr;
        std::vector<uint8_t> written = wb.before;
        uint8_t *record = written.data();
        bool stale = false;
        // Read back at another scale than the guest's (see
        // kWritebackReducedTexels): of a texel's host texels the one nearest
        // to its centre is stored.
        for (uint32_t y = 0; y < wb.height; ++y)
        {
          const uint8_t *row = f.readback_mapped + wb.offset +
                               uint64_t(CenterPixel(wb.y0 + y, wb.scale4) - wb.host_y0) * wb.row_pitch;
          for (uint32_t x = 0; x < wb.width; ++x, ++address, before += wb.bytes_per_texel,
                        record += wb.bytes_per_texel, ours = ours ? ours + wb.bytes_per_texel : nullptr)
          {
            if (*address == UINT32_MAX)
            {
              continue;
            }
            uint8_t *dst = mem->TranslatePhysical(*address);
            if (std::memcmp(dst, before, wb.bytes_per_texel) != 0 &&
                (!ours || std::memcmp(dst, ours, wb.bytes_per_texel) != 0))
            {
              ++g.writeback_stale;
              stale = true;
              continue;
            }
            const uint8_t *src = row + (CenterPixel(wb.x0 + x, wb.scale4) - wb.host_x0) * wb.bytes_per_texel;
            for (uint32_t k = 0; k + 4 <= wb.bytes_per_texel; k += 4)
            {
              uint32_t v;
              std::memcpy(&v, src + k, 4);
              v = SwapWord(v, wb.endian);
              std::memcpy(dst + k, &v, 4);
            }
            std::memcpy(record, dst, wb.bytes_per_texel);
          }
        }
        // After a CPU change nothing counts as ours any more.
        if (stale)
        {
          last.clear();
        }
        else
        {
          last = std::move(written);
        }
      }
      f.writebacks.clear();
      f.readback_offset = 0;
    }

    // ------------------------------------------------------------ Resolve helpers

    // Host format of a resolve destination (the guest texture format the
    // resolve writes): resource (possibly typeless), views for unsigned and
    // signed sampling, the format the resolve pass renders with, and the
    // swizzle that replicates missing components like the guest formats do.
    struct ResolveFormat
    {
      DXGI_FORMAT resource, unorm, snorm, rtv;
      uint32_t swizzle;
      bool fixed16; // 16-bit normalized: the view depends on the copy number format
    };

    ResolveFormat GetResolveFormat(uint32_t dest_format, bool depth)
    {
      const uint32_t rrrr = xenos::XE_GPU_TEXTURE_SWIZZLE_RRRR, rggg = xenos::XE_GPU_TEXTURE_SWIZZLE_RGGG,
                     rgbb = xenos::XE_GPU_TEXTURE_SWIZZLE_RGBB, rgba = xenos::XE_GPU_TEXTURE_SWIZZLE_RGBA;
      if (depth)
      {
        return {DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R32_FLOAT, rrrr, false};
      }
      using T = xenos::TextureFormat;
      switch (T(dest_format))
      {
      case T::k_8:
      case T::k_8_A:
      case T::k_8_B:
        return {DXGI_FORMAT_R8_TYPELESS, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8_SNORM, DXGI_FORMAT_R8_UNORM, rrrr, false};
      case T::k_8_8:
        return {DXGI_FORMAT_R8G8_TYPELESS, DXGI_FORMAT_R8G8_UNORM, DXGI_FORMAT_R8G8_SNORM, DXGI_FORMAT_R8G8_UNORM,
                rggg, false};
      case T::k_2_10_10_10:
      case T::k_2_10_10_10_AS_16_16_16_16:
        return {DXGI_FORMAT_R10G10B10A2_TYPELESS, DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_UNKNOWN,
                DXGI_FORMAT_R10G10B10A2_UNORM, rgba, false};
      case T::k_10_11_11:
      case T::k_11_11_10:
      case T::k_10_11_11_AS_16_16_16_16:
      case T::k_11_11_10_AS_16_16_16_16:
        return {DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_UNKNOWN,
                DXGI_FORMAT_R16G16B16A16_UNORM, rgbb, false};
      case T::k_16:
        return {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM, DXGI_FORMAT_R16_SNORM, DXGI_FORMAT_R16_SNORM, rrrr,
                true};
      case T::k_16_16:
        return {DXGI_FORMAT_R16G16_TYPELESS, DXGI_FORMAT_R16G16_UNORM, DXGI_FORMAT_R16G16_SNORM,
                DXGI_FORMAT_R16G16_SNORM, rggg, true};
      case T::k_16_16_16_16:
        return {DXGI_FORMAT_R16G16B16A16_TYPELESS, DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_SNORM,
                DXGI_FORMAT_R16G16B16A16_SNORM, rgba, true};
      case T::k_16_FLOAT:
        return {DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_R16_FLOAT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R16_FLOAT, rrrr, false};
      case T::k_16_16_FLOAT:
        return {DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R16G16_FLOAT,
                rggg, false};
      case T::k_16_16_16_16_FLOAT:
        return {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_UNKNOWN,
                DXGI_FORMAT_R16G16B16A16_FLOAT, rgba, false};
      case T::k_32_FLOAT:
        return {DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R32_FLOAT, rrrr, false};
      case T::k_32_32_FLOAT:
        return {DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_R32G32_FLOAT,
                rggg, false};
      case T::k_32_32_32_32_FLOAT:
        return {DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_UNKNOWN,
                DXGI_FORMAT_R32G32B32A32_FLOAT, rgba, false};
      default: // k_8_8_8_8 and anything unusual
        return {DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_SNORM,
                DXGI_FORMAT_R8G8B8A8_UNORM, rgba, false};
      }
    }

    // Resolve pass: one fullscreen triangle per destination, the scissor
    // limits it to the resolved rectangle; source texel = destination pixel.
    const std::string kResolveShader = R"(
cbuffer c : register(b0) {
  float scale; uint sample_mask; uint sample_count; uint swap_red_blue; int2 dest_offset; uint quantize_7e3;
};
float4 vs(uint id : SV_VertexID) : SV_Position {
  float2 uv = float2((id << 1) & 2, id & 2);
  return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
// The host keeps these EDRAM targets in FP16. Restore the guest's 7e3 RGB
// and 2-bit UNORM alpha before averaging or applying the copy exponent.
float4 EdramSample(float4 c) {
  [branch] if (quantize_7e3 != 0u) {
    // FP16 source. Round normals directly to seven fraction bits (ties
    // to even). Below 0.25 the guest's subnormal spacing is 1/512.
    float3 rgb = clamp(c.rgb, 0.0, 31.875);
    uint3 bits = asuint(rgb);
    float3 normal = asfloat((bits + 0x7FFFu + ((bits >> 16) & 1u)) & 0xFFFF0000u);
    c.rgb = rgb < 0.25 ? round(rgb * 512.0) / 512.0 : normal;
    c.a = round(saturate(c.a) * 3.0) / 3.0;
  }
  return c;
}
#if VARIANT == 0
Texture2D<float4> src : register(t0);
float4 ps(float4 p : SV_Position) : SV_Target {
  float4 c = EdramSample(src.Load(int3(int2(p.xy) - dest_offset, 0))) * scale;
  return swap_red_blue != 0u ? c.bgra : c;
}
#elif VARIANT == 1
Texture2DMS<float4> src : register(t0);
float4 ps(float4 p : SV_Position) : SV_Target {
  float4 sum = 0.0; uint n = 0u;
  [unroll] for (uint i = 0u; i < 4u; ++i) {
    if (i < sample_count && ((sample_mask >> i) & 1u) != 0u) {
      sum += EdramSample(src.Load(int2(p.xy) - dest_offset, i));
      ++n;
    }
  }
  float4 c = sum / float(max(n, 1u)) * scale;
  return swap_red_blue != 0u ? c.bgra : c;
}
#elif VARIANT == 2
Texture2D<float> src : register(t0);
float ps(float4 p : SV_Position) : SV_Target { return src.Load(int3(int2(p.xy) - dest_offset, 0)); }
#elif VARIANT == 3
Texture2DMS<float> src : register(t0);
float ps(float4 p : SV_Position) : SV_Target { return src.Load(int2(p.xy) - dest_offset, 0); }
#else
// Box downscale by the resolution scale (sample_count = scale in quarters):
// guest-sized copy of a scaled resolve destination. Each guest pixel is the
// average of the host pixels under it, weighted by how much of them it covers
// (in quarters: at 1.5x a whole pixel and half of the one shared with the
// neighbour).
Texture2D<float4> src : register(t0);
// Whole scales cover exactly n*n texels with identical box weights.
// Keep the accumulation order of the fractional path.
float4 WholeBox(int2 p, int n) {
  float4 sum = 0.0;
  [unroll] for (int y = 0; y < n; ++y) {
    [unroll] for (int x = 0; x < n; ++x)
      sum += src.Load(int3(p * n + int2(x, y), 0)) * 16.0;
  }
  return sum / float(16 * n * n);
}
float4 ps(float4 p : SV_Position) : SV_Target {
  int s = int(sample_count);
  [branch] if (s == 8) return WholeBox(int2(p.xy), 2);
  [branch] if (s == 12) return WholeBox(int2(p.xy), 3);
  [branch] if (s == 16) return WholeBox(int2(p.xy), 4);
  int2 lo = int2(p.xy) * s, hi = lo + s;
  // At 2.25x all four phases span exactly three texels per axis.
  // The middle texel is whole, the outer two share five quarters.
  [branch] if (s == 9) {
    int2 base = lo >> 2;
    int2 phase = lo & 3;
    float3 wx = float3(4 - phase.x, 4, 1 + phase.x);
    float3 wy = float3(4 - phase.y, 4, 1 + phase.y);
    float4 box = 0.0;
    [unroll] for (int j = 0; j < 3; ++j) {
      [unroll] for (int i = 0; i < 3; ++i)
        box += src.Load(int3(base + int2(i, j), 0)) * (wx[i] * wy[j]);
    }
    return box / 81.0;
  }
  float4 sum = 0.0;
  for (int y = lo.y >> 2; y * 4 < hi.y; ++y) {
    float wy = float(min(y * 4 + 4, hi.y) - max(y * 4, lo.y));
    for (int x = lo.x >> 2; x * 4 < hi.x; ++x) {
      sum += src.Load(int3(x, y, 0)) * (wy * float(min(x * 4 + 4, hi.x) - max(x * 4, lo.x)));
    }
  }
  return sum / float(s * s);
}
#endif
)";

    bool InitResolvePipelines()
    {
      D3D12_INDIRECT_ARGUMENT_DESC arg = {};
      arg.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
      D3D12_COMMAND_SIGNATURE_DESC draw = {};
      draw.ByteStride = sizeof(D3D12_DRAW_ARGUMENTS);
      draw.NumArgumentDescs = 1;
      draw.pArgumentDescs = &arg;
      if (FAILED(g.device->CreateCommandSignature(&draw, nullptr, IID_PPV_ARGS(&g.resolve_draw))))
        NativeLog("HDR indirect draw unavailable, using direct resolves\n");
      D3D12_DESCRIPTOR_RANGE range = {};
      range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      range.NumDescriptors = 1;
      D3D12_ROOT_PARAMETER p[2] = {};
      p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      p[0].DescriptorTable.NumDescriptorRanges = 1;
      p[0].DescriptorTable.pDescriptorRanges = &range;
      p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      p[1].Constants.Num32BitValues = 7;
      p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_ROOT_SIGNATURE_DESC desc = {};
      desc.NumParameters = 2;
      desc.pParameters = p;
      ComPtr<ID3DBlob> blob, error;
      if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) ||
          FAILED(g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g.resolve_root))))
      {
        return false;
      }
      g.resolve_vs = Compile(kResolveShader.c_str(), "vs", "vs_5_1");
      for (uint32_t variant = 0; variant < 5; ++variant)
      {
        char value[2] = {char('0' + variant), 0};
        D3D_SHADER_MACRO macros[] = {{"VARIANT", value}, {nullptr, nullptr}};
        ComPtr<ID3DBlob> code, errors;
        if (FAILED(ShaderCompiler()(kResolveShader.data(), kResolveShader.size(), nullptr, macros, nullptr, "ps", "ps_5_1",
                              D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors)))
        {
          NativeLog("resolve shader %u failed: %s\n", variant,
                    errors ? static_cast<const char *>(errors->GetBufferPointer()) : "?");
          return false;
        }
        auto *b = static_cast<const uint8_t *>(code->GetBufferPointer());
        g.resolve_ps[variant].assign(b, b + code->GetBufferSize());
      }
      return !g.resolve_vs.empty();
    }

    ID3D12PipelineState *GetResolvePipeline(uint32_t variant, DXGI_FORMAT format)
    {
      uint32_t key = (variant << 8) | uint32_t(format);
      auto it = g.resolve_pipelines.find(key);
      if (it != g.resolve_pipelines.end())
      {
        return it->second.Get();
      }
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
      d.pRootSignature = g.resolve_root.Get();
      d.VS = {g.resolve_vs.data(), g.resolve_vs.size()};
      d.PS = {g.resolve_ps[variant].data(), g.resolve_ps[variant].size()};
      d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      d.SampleMask = UINT_MAX;
      d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.DepthClipEnable = TRUE;
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      d.NumRenderTargets = 1;
      d.RTVFormats[0] = format;
      d.SampleDesc.Count = 1;
      ComPtr<ID3D12PipelineState> pso;
      const auto internal_start = std::chrono::steady_clock::now();
      if (FAILED(g.device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
      {
        NativeLog("resolve pipeline failed (variant %u format %u)\n", variant, unsigned(format));
      }
      g.frame_internal_pso_ns += Elapsed(internal_start);
      g.resolve_pipelines.emplace(key, pso);
      return pso.Get();
    }

    // Draws `rect` of the render target into the destination with the
    // exponent bias / sample averaging / format conversion applied.
    // `rect`: the destination rectangle; the source rectangle is it moved
    // back by the destination offset (guest texels).
    template <class Source, class Destination>
    bool ResolveWithShader(Source &src, Destination &dest, DXGI_FORMAT rtv_format, const D3D12_RECT &rect,
                           float scale, xenos::CopySampleSelect sample_select, bool swap_red_blue,
                           uint32_t dest_x_offset, uint32_t dest_y_offset, bool quantize_7e3, bool border_only = false,
                           uint64_t cancellable_serial = 0)
    {
      Frame &f = CurrentFrame();
      if (f.views_used >= kViewsPerFrame)
      {
        return false;
      }
      uint32_t samples = 1;
      bool depth = false;
      if constexpr (std::is_same_v<Source, RenderTarget>)
      {
        samples = src.samples;
        depth = src.depth;
      }
      bool ms = samples > 1;
      uint32_t variant = (depth ? 2u : 0u) + (ms ? 1u : 0u);
      ID3D12PipelineState *pso = GetResolvePipeline(variant, rtv_format);
      if (!pso)
      {
        return false;
      }
      uint32_t slot = g.frame_index * kViewsPerFrame + f.views_used++;
      D3D12_CPU_DESCRIPTOR_HANDLE srv = g.view_heap->GetCPUDescriptorHandleForHeapStart();
      srv.ptr += uint64_t(slot) * g.view_size;
      D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu = g.view_heap->GetGPUDescriptorHandleForHeapStart();
      srv_gpu.ptr += uint64_t(slot) * g.view_size;
      D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
      sd.Format = depth ? DepthSrvFormat(src.format) : src.format;
      sd.ViewDimension = ms ? D3D12_SRV_DIMENSION_TEXTURE2DMS : D3D12_SRV_DIMENSION_TEXTURE2D;
      sd.Texture2D.MipLevels = 1;
      sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      g.device->CreateShaderResourceView(src.resource.Get(), &sd, srv);

      // Transient RTV: render target descriptors are consumed when recorded.
      D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.transient_rtv_heap->GetCPUDescriptorHandleForHeapStart();
      rtv.ptr += uint64_t(g.transient_rtvs_used++ % kTransientRtvCount) * g.rtv_size;
      D3D12_RENDER_TARGET_VIEW_DESC rd = {};
      rd.Format = rtv_format;
      rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      g.device->CreateRenderTargetView(dest.resource.Get(), &rd, rtv);

      static const uint32_t kSampleMasks[] = {1, 2, 4, 8, 3, 12, 15, 15};
      uint32_t constants[7];
      std::memcpy(&constants[0], &scale, 4);
      constants[1] = kSampleMasks[uint32_t(sample_select) & 7];
      constants[2] = samples;
      constants[3] = swap_red_blue ? 1u : 0u;
      constants[4] = ScaleSize(dest_x_offset, dest.scale4);
      constants[5] = ScaleSize(dest_y_offset, dest.scale4);
      constants[6] = quantize_7e3 ? 1u : 0u;

      Transition(src.resource.Get(), src.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(dest.resource.Get(), dest.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      auto *list = g.list.Get();
      g.bound.valid = false;
      list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
      // The destination has the render target's scale: host pixel for host pixel.
      D3D12_VIEWPORT vp = {0.0f, 0.0f, float(ScaleSize(dest.width, dest.scale4)),
                           float(ScaleSize(dest.height, dest.scale4)), 0.0f, 1.0f};
      D3D12_RECT host_rect = ScaleRect(rect, dest.scale4);
      list->RSSetViewports(1, &vp);
      list->RSSetScissorRects(1, &host_rect);
      list->SetGraphicsRootSignature(g.resolve_root.Get());
      list->SetPipelineState(pso);
      list->SetGraphicsRootDescriptorTable(0, srv_gpu);
      list->SetGraphicsRoot32BitConstants(1, uint32_t(std::size(constants)), constants, 0);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      GpuMark(kGpuResolve);
      Crumb("resolve draw", uint64_t(src.resource.Get()), uint64_t(dest.resource.Get()), variant, rtv_format);
      if (border_only)
      {
        D3D12_RECT top = {0, 0, host_rect.right, ScaleEdge(1, dest.scale4)};
        D3D12_RECT left = {0, top.bottom, top.bottom, host_rect.bottom};
        list->RSSetScissorRects(1, &top);
        list->DrawInstanced(3, 1, 0, 0);
        list->RSSetScissorRects(1, &left);
      }
      if (cancellable_serial)
      {
        D3D12_DRAW_ARGUMENTS draw = {3, 1, 0, 0};
        void *args = nullptr;
        if (auto gpu = Upload(&draw, sizeof(draw), 16, &args))
        {
          g.pending_hdr = {cancellable_serial, args, g.draws};
          ++g.hdr_candidates;
          list->ExecuteIndirect(g.resolve_draw.Get(), 1, f.upload.Get(),
                                gpu - f.upload->GetGPUVirtualAddress(), nullptr, 0);
          return true;
        }
      }
      list->DrawInstanced(3, 1, 0, 0);
      return true;
    }

    // A movie frame is often displayed for several scene frames. Its previous
    // resolve already contains the converted RGBA pixels. Restore them to
    // EDRAM (including the inverse channel swap) and refresh only the edges
    // that may still contain pixels from the previous EDRAM owner.
    struct VideoInputs
    {
      uint64_t uploads[3];
      uint32_t fetches[18], constants[24];
      int32_t anisotropy;
      uint32_t scale4;
    };
    struct VideoHistory
    {
      VideoInputs inputs = {};
      uint64_t serial = 0;
      uint32_t address = 0;
    } g_video;
    struct VideoDraw
    {
      VideoInputs inputs = {};
      RenderTarget *target = nullptr;
      uint64_t frame = 0, restored = 0;
    } g_video_draw;

    bool RestoreVideo(const RegisterFile &r, const DrawPacket &d, const Viewport &vp,
                      const TextureTable &textures, RenderTarget &rt)
    {
      if (d.indexed || d.index_count != 4 || d.prim_type != xenos::PrimitiveType::kTriangleStrip ||
          rt.samples != 1 || rt.format != DXGI_FORMAT_R8G8B8A8_UNORM || rt.scale4 < 8 ||
          vp.scissor.left || vp.scissor.top || vp.scissor.right != 1280 || vp.scissor.bottom != 720 ||
          vp.viewport.TopLeftX || vp.viewport.TopLeftY || vp.viewport.Width != 1280 || vp.viewport.Height < 720 ||
          r.v[XE_GPU_REG_VGT_INDX_OFFSET] || r.v[XE_GPU_REG_VGT_MIN_VTX_INDX] || r.v[XE_GPU_REG_VGT_MAX_VTX_INDX] < 3 ||
          r.v[XE_GPU_REG_PA_SU_SC_MODE_CNTL] != 0x18000 || r.v[XE_GPU_REG_PA_CL_VTE_CNTL] != 0x400 ||
          r.v[XE_GPU_REG_PA_SU_VTX_CNTL] != 4 || r.v[XE_GPU_REG_PA_CL_CLIP_CNTL] != 0x90000 ||
          r.v[XE_GPU_REG_PA_SC_WINDOW_OFFSET] || textures.used != 7 || !textures.plane_uploads[0] ||
          !textures.plane_uploads[1] || !textures.plane_uploads[2])
        return false;
      const auto fetch = r.Get<xenos::xe_gpu_vertex_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + 95 * 2);
      uint32_t base = (fetch.address << 2) & 0x1FFFFFFF;
      if (fetch.type != xenos::FetchConstantType::kVertex || fetch.size != 20 || !IsGuestPhysicalReadable(base, 80))
        return false;
      constexpr float quad[] = {0, 0, 0, 0, 0, 1280, 0, 0, 1, 0, 0, 720, 0, 0, 1, 1280, 720, 0, 1, 1};
      uint32_t vertices[20];
      std::memcpy(vertices, Mem()->TranslatePhysical(base), sizeof(vertices));
      for (size_t i = 0; i < std::size(vertices); ++i)
        if (std::bit_cast<float>(SwapEndian(vertices[i], fetch.endian)) != quad[i])
          return false;
      const uint32_t *c = &r.v[0x4000 + 4 * std::min(r.v[XE_GPU_REG_SQ_PS_CONST] & 511u, 256u)];
      const auto control = r.Get<reg::RB_COLORCONTROL>();
      // Output alpha is saturate(c3.w). Require the test to pass everywhere.
      if (control.alpha_test_enable && (c[15] != 0x3F800000 || r.F(XE_GPU_REG_RB_ALPHA_REF) != 0 ||
          uint32_t(control.alpha_func) < 4))
        return false;
      VideoInputs &inputs = g_video_draw.inputs;
      std::memcpy(inputs.uploads, textures.plane_uploads, sizeof(inputs.uploads));
      std::memcpy(inputs.fetches, &r.v[XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0], sizeof(inputs.fetches));
      std::memcpy(inputs.constants, c, 5 * 16);
      std::memcpy(inputs.constants + 20, c + 255 * 4, 16);
      inputs.anisotropy = g_samplers_anisotropy;
      inputs.scale4 = rt.scale4;
      g_video_draw.target = &rt;
      g_video_draw.frame = g.frame_number;
      g_video_draw.restored = 0;
      if (!g_video.serial || std::memcmp(&inputs, &g_video.inputs, sizeof(inputs)))
        return false;
      auto it = g.resolved.find(g_video.address);
      if (it == g.resolved.end() || !it->second || it->second->serial != g_video.serial)
        return false;
      auto &saved = *it->second;
      if (!ResolveWithShader(saved, rt, rt.format, {1, 1, 1280, 720}, 1.0f, xenos::CopySampleSelect::k0,
                             saved.red_blue_swapped, 0, 0, false))
        return false;
      g_video_draw.restored = saved.serial;
      Trace("    restored unchanged video %08X\n", g_video.address);
      return true;
    }

    // Brings the guest-sized copy of a resolve destination up to date (box
    // filter over the host pixels under each guest pixel).
    bool EnsureLowres(HostTexture &t)
    {
      if (t.lowres && t.lowres_generation == t.generation)
      {
        return true;
      }
      Frame &f = CurrentFrame();
      if (f.views_used >= kViewsPerFrame)
      {
        return false;
      }
      ID3D12PipelineState *pso = GetResolvePipeline(4, t.format);
      if (!pso)
      {
        return false;
      }
      if (!t.lowres)
      {
        D3D12_RESOURCE_DESC td = t.resource->GetDesc();
        td.Width = t.width;
        td.Height = t.height;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
        t.lowres_state = D3D12_RESOURCE_STATE_RENDER_TARGET;
        ++g.resources_created;
        if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, t.lowres_state, nullptr,
                                                     IID_PPV_ARGS(&t.lowres))))
        {
          NativeLog("guest-resolution copy creation failed (%ux%u fmt %u)\n", t.width, t.height, unsigned(td.Format));
          t.lowres.Reset();
          return false;
        }
      }
      uint32_t slot = g.frame_index * kViewsPerFrame + f.views_used++;
      D3D12_CPU_DESCRIPTOR_HANDLE srv = g.view_heap->GetCPUDescriptorHandleForHeapStart();
      srv.ptr += uint64_t(slot) * g.view_size;
      D3D12_GPU_DESCRIPTOR_HANDLE srv_gpu = g.view_heap->GetGPUDescriptorHandleForHeapStart();
      srv_gpu.ptr += uint64_t(slot) * g.view_size;
      D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
      sd.Format = t.format;
      sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
      sd.Texture2D.MipLevels = 1;
      sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
      g.device->CreateShaderResourceView(t.resource.Get(), &sd, srv);
      D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.transient_rtv_heap->GetCPUDescriptorHandleForHeapStart();
      rtv.ptr += uint64_t(g.transient_rtvs_used++ % kTransientRtvCount) * g.rtv_size;
      D3D12_RENDER_TARGET_VIEW_DESC rd = {};
      rd.Format = t.format;
      rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      g.device->CreateRenderTargetView(t.lowres.Get(), &rd, rtv);
      uint32_t constants[4] = {0, 0, t.scale4, 0};

      Transition(t.resource.Get(), t.state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(t.lowres.Get(), t.lowres_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      auto *list = g.list.Get();
      g.bound.valid = false;
      list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
      D3D12_VIEWPORT vp = {0.0f, 0.0f, float(t.width), float(t.height), 0.0f, 1.0f};
      D3D12_RECT rect = {0, 0, LONG(t.width), LONG(t.height)};
      list->RSSetViewports(1, &vp);
      list->RSSetScissorRects(1, &rect);
      list->SetGraphicsRootSignature(g.resolve_root.Get());
      list->SetPipelineState(pso);
      list->SetGraphicsRootDescriptorTable(0, srv_gpu);
      list->SetGraphicsRoot32BitConstants(1, 4, constants, 0);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      GpuMark(kGpuDownsample);
      Crumb("guest-resolution copy", uint64_t(t.resource.Get()), uint64_t(t.lowres.Get()), t.width, t.height);
      list->DrawInstanced(3, 1, 0, 0);
      t.lowres_generation = t.generation;
      ++g.lowres_copies;
      return true;
    }

    // ------------------------------------------------------------ Port post effects
    //
    // FXAA (ao2_antialiasing = 2) and screen-space ambient occlusion
    // (ao2_ambient_occlusion), done on the host render targets at two
    // resolves of the game's frame:
    // - FXAA in place of the game's edge AA pass (TCEdgeAAEffect, which
    //   stays on with FXAA, post_effects.cpp): the game resolves its tone
    //   mapped scene (an 8_8_8_8 surface the size of the screen) for that
    //   pass, the pass's draw (pixel shader kGameEdgeAAShader) redraws the
    //   render target from the copy, then the HUD is drawn over it. At that
    //   draw the render target still holds the scene: FXAA goes over it there
    //   and the draw is skipped. So only the scene is anti-aliased, never the
    //   HUD nor a screen without the pass (loading screens, menus).
    // - Ambient occlusion at the scene depth resolve (the screen-sized depth
    //   the game resolves after the opaque pass and its lights, before the
    //   translucency): the occlusion from that depth multiplies the color
    //   render target bound with it (the HDR scene). The depth is reversed
    //   (GEQUAL, near = 1): view z = near / depth; the field of view is the
    //   scene view's (interp_camera.cpp). A depth of 0 is the sky.
    const char kPostShader[] = R"(
Texture2D<float4> t0 : register(t0);
Texture2D<float> t1 : register(t1);
SamplerState lin : register(s0);
cbuffer c : register(b0) {
  float2 rcp_size;  // 1 / the host texture size of t0
  float2 tan_half;  // AO: the view's tangent of half its field of view, x and y
  float4 rect;      // the pass's host rectangle: x0, y0, width, height
  float near_z; float radius; float intensity; float debug;
};
float4 vs(uint id : SV_VertexID) : SV_Position {
  float2 uv = float2((id << 1) & 2, id & 2);
  return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float LumaAt(float2 uv) { return Luma(t0.SampleLevel(lin, uv, 0).rgb); }

// FXAA (after Timothy Lottes' FXAA 3.11 quality): find the edge through the
// pixel, walk along it to both ends and blend across it by where the pixel is
// on the edge, plus a sub-pixel blend for lone bright or dark pixels.
float4 fxaa(float4 pos : SV_Position) : SV_Target {
  float2 lo = (rect.xy + 0.5) * rcp_size, hi = (rect.xy + rect.zw - 0.5) * rcp_size;
  float2 uv = pos.xy * rcp_size;
  // The initial neighbourhood is texel-aligned. Keep filtering only for
  // the fractional edge search and final blend.
  int2 p = int2(pos.xy);
  int2 a = max(p - 1, int2(rect.xy)), b = min(p + 1, int2(rect.xy + rect.zw) - 1);
  float4 m = t0.Load(int3(p, 0));
  float lm = Luma(m.rgb);
  float ln = Luma(t0.Load(int3(p.x, a.y, 0)).rgb), ls = Luma(t0.Load(int3(p.x, b.y, 0)).rgb);
  float lw = Luma(t0.Load(int3(a.x, p.y, 0)).rgb), le = Luma(t0.Load(int3(b.x, p.y, 0)).rgb);
  float mx = max(lm, max(max(ln, ls), max(lw, le))), mn = min(lm, min(min(ln, ls), min(lw, le)));
  float range = mx - mn;
  if (range < max(0.0312, mx * 0.125)) return m;
  if (debug > 0.0) return float4(1.0, 0.0, 0.0, m.a);
  float lnw = Luma(t0.Load(int3(a, 0)).rgb), lse = Luma(t0.Load(int3(b, 0)).rgb);
  float lne = Luma(t0.Load(int3(b.x, a.y, 0)).rgb);
  float lsw = Luma(t0.Load(int3(a.x, b.y, 0)).rgb);
  float sub = saturate(abs(((ln + ls + lw + le) * 2.0 + lnw + lne + lsw + lse) / 12.0 - lm) / range);
  sub = smoothstep(0.0, 1.0, sub);
  sub = sub * sub * 0.75;
  float edge_h = abs(lnw - 2.0 * lw + lsw) + 2.0 * abs(ln - 2.0 * lm + ls) + abs(lne - 2.0 * le + lse);
  float edge_v = abs(lnw - 2.0 * ln + lne) + 2.0 * abs(lw - 2.0 * lm + le) + abs(lsw - 2.0 * ls + lse);
  bool horz = edge_h >= edge_v;
  float l1 = horz ? ln : lw, l2 = horz ? ls : le;
  float g1 = abs(l1 - lm), g2 = abs(l2 - lm);
  bool first = g1 >= g2;
  float grad = 0.25 * max(g1, g2);
  float step_len = horz ? rcp_size.y : rcp_size.x;
  float avg = 0.5 * ((first ? l1 : l2) + lm);
  if (first) step_len = -step_len;
  float2 cur = uv;
  if (horz) cur.y += step_len * 0.5; else cur.x += step_len * 0.5;
  float2 off = horz ? float2(rcp_size.x, 0) : float2(0, rcp_size.y);
  float2 uv1 = cur - off, uv2 = cur + off;
  float e1 = LumaAt(clamp(uv1, lo, hi)) - avg, e2 = LumaAt(clamp(uv2, lo, hi)) - avg;
  bool done1 = abs(e1) >= grad, done2 = abs(e2) >= grad;
  static const float kSteps[11] = {1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0};
  [unroll] for (int i = 0; i < 11; ++i) {
    [branch] if (done1 && done2) break;
    if (!done1) { uv1 -= off * kSteps[i]; e1 = LumaAt(clamp(uv1, lo, hi)) - avg; done1 = abs(e1) >= grad; }
    if (!done2) { uv2 += off * kSteps[i]; e2 = LumaAt(clamp(uv2, lo, hi)) - avg; done2 = abs(e2) >= grad; }
  }
  float d1 = horz ? uv.x - uv1.x : uv.y - uv1.y, d2 = horz ? uv2.x - uv.x : uv2.y - uv.y;
  bool nearer1 = d1 < d2;
  float offset = -min(d1, d2) / (d1 + d2) + 0.5;
  bool right_side = ((nearer1 ? e1 : e2) < 0.0) != (lm < avg);
  offset = max(right_side ? offset : 0.0, sub);
  float2 f = uv;
  if (horz) f.y += offset * step_len; else f.x += offset * step_len;
  return float4(t0.SampleLevel(lin, clamp(f, lo, hi), 0).rgb, m.a);
}

// Ambient occlusion: 12 samples in a disc of `radius` world units around the
// pixel, each occluding by how much the direction to it rises above the
// surface (cosine to the normal from the depth), fading out with distance.
// The disc is rotated by a 4x4 pattern, which the apply pass averages away.
float ViewZ(float d) { return near_z / max(d, 1e-7); }
float3 ViewPos(float2 px, float d) {
  float2 ndc = (px - rect.xy) / rect.zw * 2.0 - 1.0;
  float z = ViewZ(d);
  return float3(ndc.x * tan_half.x * z, -ndc.y * tan_half.y * z, z);
}
float DepthAt(int2 p) { return t1.Load(int3(clamp(p, int2(rect.xy), int2(rect.xy + rect.zw) - 1), 0)); }
float ao(float4 pos : SV_Position) : SV_Target {
  int2 c = int2(pos.xy);
  float d = DepthAt(c);
  if (d <= 1e-7) return 1.0;
  float3 p = ViewPos(pos.xy, d);
  float3 pr = ViewPos(pos.xy + float2(1, 0), DepthAt(c + int2(1, 0)));
  float3 pl = ViewPos(pos.xy - float2(1, 0), DepthAt(c - int2(1, 0)));
  float3 pd = ViewPos(pos.xy + float2(0, 1), DepthAt(c + int2(0, 1)));
  float3 pu = ViewPos(pos.xy - float2(0, 1), DepthAt(c - int2(0, 1)));
  float3 dx = abs(pr.z - p.z) < abs(p.z - pl.z) ? pr - p : p - pl;
  float3 dy = abs(pd.z - p.z) < abs(p.z - pu.z) ? pd - p : p - pu;
  float3 n = normalize(cross(dx, dy));
  if (dot(n, p) > 0.0) n = -n;
  float px_per_unit = rect.w * 0.5 / tan_half.y / p.z;
  float r_px = min(radius * px_per_unit, rect.w * 0.12);
  if (r_px < 2.0) return 1.0;
  static const float kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  float noise = (kBayer[(c.y & 3) * 4 + (c.x & 3)] + 0.5) / 16.0;
  float occ = 0.0;
  const int kSamples = 12;
  [unroll] for (int i = 0; i < kSamples; ++i) {
    float a = (float(i) + noise) * 2.3999632;
    float r = r_px * (float(i) + noise + 0.5) / float(kSamples);
    float2 sp = pos.xy + float2(cos(a), sin(a)) * max(r, 1.0);
    int2 si = int2(sp);
    float3 s = ViewPos(float2(si) + 0.5, DepthAt(si));
    float3 v = s - p;
    float vv = dot(v, v);
    float falloff = saturate(1.0 - vv / (radius * radius));
    occ += max(0.0, dot(v, n) * rsqrt(max(vv, 1e-4)) - 0.15) * falloff;
  }
  float result = saturate(1.0 - occ * (2.0 / float(kSamples)));
  return lerp(result, 1.0, saturate((p.z - 4000.0) / 2000.0));
}

// The occlusion averaged over 4x4 pixels of about the same depth (the rotation
// pattern's period), raised to the strength's power; multiplies the scene (debug: is it).
float4 ao_apply(float4 pos : SV_Position) : SV_Target {
  int2 c = int2(pos.xy);
  float z0 = ViewZ(DepthAt(c));
  float sum = 0.0, wsum = 0.0;
  [unroll] for (int y = -2; y < 2; ++y) {
    [unroll] for (int x = -2; x < 2; ++x) {
      int2 q = clamp(c + int2(x, y), int2(rect.xy), int2(rect.xy + rect.zw) - 1);
      float w = saturate(1.0 - abs(ViewZ(DepthAt(q)) - z0) / (0.05 * z0)) + 1e-3;
      sum += t0.Load(int3(q, 0)).r * w;
      wsum += w;
    }
  }
  float o = pow(saturate(sum / wsum), intensity);
  return float4(o, o, o, 1.0);
}

// Half resolution (ao2_ambient_occlusion_half): the occlusion of every other
// pixel each way, blurred there, then brought to the scene's pixels.
// Texel h of the half textures is the scene's pixel rect.xy + 2h. The same
// occlusion as ao() of that pixel, the 12 directions turned once by the
// pattern instead of 12 sincos.
int2 FullOf(int2 h) { return int2(rect.xy) + h * 2; }
int2 HalfSize() { return (int2(rect.zw) + 1) / 2; }
static const float2 kDisc[12] = {
  // cos, sin of i * 2.3999632 (the golden angle)
  float2(1.0, 0.0), float2(-0.737369, 0.67549), float2(0.0874257, -0.996171), float2(0.608439, 0.793601),
  float2(-0.984714, -0.174182), float2(0.843755, -0.536728), float2(-0.259604, 0.965715),
  float2(-0.460907, -0.887448), float2(0.939321, 0.343038), float2(-0.924345, 0.381557),
  float2(0.423846, -0.905734), float2(0.299284, 0.954164)};
// Carry view depth alongside AO so filtering does not resample the
// full-size depth texture for every tap. Beyond the AO fade, clamp to
// finite half precision (including the sky).
float2 ao_half(float4 pos : SV_Position) : SV_Target {
  int2 h = int2(pos.xy);
  int2 c = FullOf(h);
  float2 px = float2(c) + 0.5;
  float d = DepthAt(c);
  float z = min(ViewZ(d), 65504.0);
  if (z >= 6000.0) return float2(1.0, z);
  float3 p = ViewPos(px, d);
  float3 pr = ViewPos(px + float2(1, 0), DepthAt(c + int2(1, 0)));
  float3 pl = ViewPos(px - float2(1, 0), DepthAt(c - int2(1, 0)));
  float3 pd = ViewPos(px + float2(0, 1), DepthAt(c + int2(0, 1)));
  float3 pu = ViewPos(px - float2(0, 1), DepthAt(c - int2(0, 1)));
  float3 dx = abs(pr.z - p.z) < abs(p.z - pl.z) ? pr - p : p - pl;
  float3 dy = abs(pd.z - p.z) < abs(p.z - pu.z) ? pd - p : p - pu;
  float3 n = normalize(cross(dx, dy));
  if (dot(n, p) > 0.0) n = -n;
  float px_per_unit = rect.w * 0.5 / tan_half.y / p.z;
  float r_px = min(radius * px_per_unit, rect.w * 0.12);
  if (r_px < 2.0) return float2(1.0, z);
  static const float kBayer[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
  float noise = (kBayer[(h.y & 3) * 4 + (h.x & 3)] + 0.5) / 16.0;
  float2 turn;
  sincos(noise * 2.3999632, turn.y, turn.x);
  float occ = 0.0;
  const int kSamples = 12;
  [unroll] for (int i = 0; i < kSamples; ++i) {
    float2 dir = float2(kDisc[i].x * turn.x - kDisc[i].y * turn.y, kDisc[i].x * turn.y + kDisc[i].y * turn.x);
    float r = r_px * (float(i) + noise + 0.5) / float(kSamples);
    int2 si = int2(px + dir * max(r, 1.0));
    float3 s = ViewPos(float2(si) + 0.5, DepthAt(si));
    float3 v = s - p;
    float vv = dot(v, v);
    float falloff = saturate(1.0 - vv / (radius * radius));
    occ += max(0.0, dot(v, n) * rsqrt(max(vv, 1e-4)) - 0.15) * falloff;
  }
  float result = saturate(1.0 - occ * (2.0 / float(kSamples)));
  return float2(lerp(result, 1.0, saturate((p.z - 4000.0) / 2000.0)), z);
}

// Read the same 2x2 quad of AO and depth in two fetches. The backing
// texture may extend past the viewport (also for a split-screen view).
// The sampler clamps at zero, replicate the viewport's high edges here.
void AoQuad(int2 q, int2 last, out float4 ao, out float4 z) {
  float2 uv = float2(q + 1) * rcp_size;
  ao = t0.GatherRed(lin, uv).wzxy;
  z = t0.GatherGreen(lin, uv).wzxy;
  if (q.x >= last.x) { ao = ao.xxzz; z = z.xxzz; }
  if (q.y >= last.y) { ao = ao.xyxy; z = z.xyxy; }
}

// 4x4 half texels of about the same depth averaged (the pattern's period).
float2 ao_blur(float4 pos : SV_Position) : SV_Target {
  int2 h = int2(pos.xy), last = HalfSize() - 1;
  float z0 = t0.Load(int3(h, 0)).g;
  float sum = 0.0, wsum = 0.0;
  [unroll] for (int y = -2; y < 2; y += 2) {
    [unroll] for (int x = -2; x < 2; x += 2) {
      float4 ao, z;
      AoQuad(h + int2(x, y), last, ao, z);
      float4 w = saturate(1.0 - abs(z - z0) / (0.05 * z0)) + 1e-3;
      sum += dot(ao, w);
      wsum += dot(w, 1.0);
    }
  }
  return float2(sum / wsum, z0);
}

// The blurred half texels around the pixel, bilinear and of about its depth;
// raised to the strength's power, multiplies the scene (debug: is it).
float4 ao_upsample(float4 pos : SV_Position) : SV_Target {
  int2 c = int2(pos.xy), last = HalfSize() - 1;
  float z0 = min(ViewZ(DepthAt(c)), 65504.0);
  float2 u = float2(c - int2(rect.xy)) * 0.5;
  int2 h0 = int2(floor(u));
  float2 f = u - float2(h0);
  float4 ao, z;
  AoQuad(h0, last, ao, z);
  float4 bil = float2(1.0 - f.x, f.x).xyxy * float2(1.0 - f.y, f.y).xxyy;
  float4 w = bil * (saturate(1.0 - abs(z - z0) / (0.05 * z0)) + 1e-3);
  float o = saturate(dot(ao, w) / max(dot(w, 1.0), 1e-6));
  if (intensity > 1.5) o *= o;
  return float4(o, o, o, 1.0);
}
)";

    struct PostPasses
    {
      bool tried = false, ok = false;
      ComPtr<ID3D12RootSignature> root;
      std::vector<uint8_t> vs, fxaa_ps, ao_ps, apply_ps, ao_half_ps, blur_ps, upsample_ps;
      // By pass and render target format.
      std::unordered_map<uint32_t, ComPtr<ID3D12PipelineState>> pipelines;
      // Copy of the render target FXAA reads, the occlusion before its blur
      // (full or half size) and, at half size, after it.
      ComPtr<ID3D12Resource> copy, occlusion, blurred;
      D3D12_RESOURCE_STATES copy_state = D3D12_RESOURCE_STATE_COMMON, occlusion_state = D3D12_RESOURCE_STATE_COMMON,
                            blurred_state = D3D12_RESOURCE_STATE_COMMON;
      D3D12_RESOURCE_DESC copy_desc = {}, occlusion_desc = {}, blurred_desc = {};
      uint64_t frame = UINT64_MAX;
      uint32_t ao_done = 0;
      // The frame's last screen-sized 8_8_8_8 resolve: the scene the game's
      // edge AA pass reads.
      RenderTarget *scene = nullptr;
      D3D12_RECT scene_rect = {};
      uint64_t scene_frame = UINT64_MAX;
      uint64_t fxaa_serial = 0;
      uint32_t fxaa_address = 0;
      // Destroy first so an outstanding compiler finishes before its outputs.
      std::future<bool> preparation;
    } g_post;
    constexpr uint64_t kGameEdgeAAShader = 0x425A6125AC763A2Cull; // TCEdgeAAEffect's pixel shader

    bool CompilePostPasses()
    {
      const auto start = std::chrono::steady_clock::now();
      D3D12_DESCRIPTOR_RANGE range = {};
      range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      range.NumDescriptors = 2;
      D3D12_ROOT_PARAMETER p[2] = {};
      p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      p[0].DescriptorTable.NumDescriptorRanges = 1;
      p[0].DescriptorTable.pDescriptorRanges = &range;
      p[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      p[1].Constants.Num32BitValues = 12;
      p[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_STATIC_SAMPLER_DESC sampler = {};
      sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
      sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
      sampler.MaxLOD = D3D12_FLOAT32_MAX;
      sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_ROOT_SIGNATURE_DESC desc = {};
      desc.NumParameters = 2;
      desc.pParameters = p;
      desc.NumStaticSamplers = 1;
      desc.pStaticSamplers = &sampler;
      ComPtr<ID3DBlob> blob, error;
      if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) ||
          FAILED(g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g_post.root))))
      {
        NativeLog("post effects: root signature failed\n");
        return false;
      }
      g_post.vs = Compile(kPostShader, "vs", "vs_5_1");
      g_post.fxaa_ps = Compile(kPostShader, "fxaa", "ps_5_1");
      g_post.ao_ps = Compile(kPostShader, "ao", "ps_5_1");
      g_post.apply_ps = Compile(kPostShader, "ao_apply", "ps_5_1");
      g_post.ao_half_ps = Compile(kPostShader, "ao_half", "ps_5_1");
      g_post.blur_ps = Compile(kPostShader, "ao_blur", "ps_5_1");
      g_post.upsample_ps = Compile(kPostShader, "ao_upsample", "ps_5_1");
      const bool ok = !g_post.vs.empty() && !g_post.fxaa_ps.empty() && !g_post.ao_ps.empty() && !g_post.apply_ps.empty() &&
                  !g_post.ao_half_ps.empty() && !g_post.blur_ps.empty() && !g_post.upsample_ps.empty();
      NativeLog("post effects: compilation %s in %.1f ms\n", ok ? "ready" : "failed", Elapsed(start) / 1e6);
      return ok;
    }

    void StartPostPasses()
    {
      if (!g_post.tried)
      {
        g_post.tried = true;
        g_post.preparation = std::async(std::launch::async, CompilePostPasses);
      }
    }

    bool InitPostPasses()
    {
      // Only the command thread polls the future. The compiler owns root
      // and the bytecode until get() publishes them. Keep guest edge AA
      // while preparation is pending, including when enabled mid-session.
      const bool async = !g_trace && REXCVAR_GET(ao2_native_gpu_async_pipelines);
      if (!g_post.tried && !async)
      {
        g_post.tried = true;
        g_post.ok = CompilePostPasses();
      }
      StartPostPasses();
      if (g_post.preparation.valid())
      {
        if (async && g_post.preparation.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
          return false;
        g_post.ok = g_post.preparation.get();
      }
      return g_post.ok;
    }

    enum class PostPass : uint32_t
    {
      kFxaa,
      kOcclusion,
      kApply,      // multiplies the render target
      kApplyDebug, // replaces it
      kOcclusionHalf,
      kBlurHalf,
      kUpsample,      // multiplies the render target
      kUpsampleDebug, // replaces it
    };

    ID3D12PipelineState *GetPostPipeline(PostPass pass, DXGI_FORMAT format)
    {
      uint32_t key = (uint32_t(pass) << 8) | uint32_t(format);
      auto it = g_post.pipelines.find(key);
      if (it != g_post.pipelines.end())
      {
        return it->second.Get();
      }
      const std::vector<uint8_t> &ps = pass == PostPass::kFxaa                                       ? g_post.fxaa_ps
                                       : pass == PostPass::kOcclusion                                ? g_post.ao_ps
                                       : pass == PostPass::kOcclusionHalf                            ? g_post.ao_half_ps
                                       : pass == PostPass::kBlurHalf                                 ? g_post.blur_ps
                                       : pass == PostPass::kUpsample || pass == PostPass::kUpsampleDebug ? g_post.upsample_ps
                                                                                                     : g_post.apply_ps;
      bool multiplies = pass == PostPass::kApply || pass == PostPass::kUpsample;
      bool color_only = multiplies || pass == PostPass::kApplyDebug || pass == PostPass::kUpsampleDebug;
      D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
      d.pRootSignature = g_post.root.Get();
      d.VS = {g_post.vs.data(), g_post.vs.size()};
      d.PS = {ps.data(), ps.size()};
      auto &blend = d.BlendState.RenderTarget[0];
      blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      if (color_only)
      {
        blend.RenderTargetWriteMask =
            D3D12_COLOR_WRITE_ENABLE_RED | D3D12_COLOR_WRITE_ENABLE_GREEN | D3D12_COLOR_WRITE_ENABLE_BLUE;
      }
      if (multiplies)
      {
        blend.BlendEnable = TRUE;
        blend.SrcBlend = D3D12_BLEND_ZERO;
        blend.DestBlend = D3D12_BLEND_SRC_COLOR;
        blend.BlendOp = D3D12_BLEND_OP_ADD;
        blend.SrcBlendAlpha = D3D12_BLEND_ZERO;
        blend.DestBlendAlpha = D3D12_BLEND_ONE;
        blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
      }
      d.SampleMask = UINT_MAX;
      d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      d.RasterizerState.DepthClipEnable = TRUE;
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      d.NumRenderTargets = 1;
      d.RTVFormats[0] = format;
      d.SampleDesc.Count = 1;
      ComPtr<ID3D12PipelineState> pso;
      const auto internal_start = std::chrono::steady_clock::now();
      if (FAILED(g.device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))))
      {
        NativeLog("post effects: pipeline %u failed (format %u)\n", uint32_t(pass), unsigned(format));
      }
      g.frame_internal_pso_ns += Elapsed(internal_start);
      g_post.pipelines.emplace(key, pso);
      return pso.Get();
    }

    // A texture of `format` at least `width` x `height`, kept in `res`.
    bool EnsurePostTexture(ComPtr<ID3D12Resource> &res, D3D12_RESOURCE_DESC &have, D3D12_RESOURCE_STATES &state,
                           DXGI_FORMAT format, uint64_t width, uint32_t height, bool render_target)
    {
      if (res && have.Format == format && have.Width >= width && have.Height >= height)
      {
        return true;
      }
      if (res)
      {
        DeferRelease(std::move(res));
      }
      D3D12_RESOURCE_DESC td = {};
      td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      td.Width = width;
      td.Height = height;
      td.DepthOrArraySize = 1;
      td.MipLevels = 1;
      td.SampleDesc.Count = 1;
      td.Format = format;
      td.Flags = render_target ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;
      D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
      state = D3D12_RESOURCE_STATE_COMMON;
      ++g.resources_created;
      if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, state, nullptr,
                                                   IID_PPV_ARGS(&res))))
      {
        NativeLog("post effects: texture creation failed (%llux%u fmt %u)\n", (unsigned long long)width, height,
                  unsigned(format));
        res.Reset();
        return false;
      }
      have = td;
      return true;
    }

    // Two shader views from this frame's part of the view heap (t0, t1); a
    // null resource gives a view that reads 0.
    bool PostViews(ID3D12Resource *r0, DXGI_FORMAT f0, ID3D12Resource *r1, DXGI_FORMAT f1,
                   D3D12_GPU_DESCRIPTOR_HANDLE &table, bool swap_rb = false)
    {
      Frame &f = CurrentFrame();
      if (f.views_used + 2 > kViewsPerFrame)
      {
        return false;
      }
      uint32_t slot = g.frame_index * kViewsPerFrame + f.views_used;
      f.views_used += 2;
      D3D12_CPU_DESCRIPTOR_HANDLE cpu = g.view_heap->GetCPUDescriptorHandleForHeapStart();
      cpu.ptr += uint64_t(slot) * g.view_size;
      table = g.view_heap->GetGPUDescriptorHandleForHeapStart();
      table.ptr += uint64_t(slot) * g.view_size;
      ID3D12Resource *res[2] = {r0, r1};
      DXGI_FORMAT fmt[2] = {f0, f1};
      for (int i = 0; i < 2; ++i)
      {
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = fmt[i];
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MipLevels = 1;
        sd.Shader4ComponentMapping = i == 0 && swap_rb ? D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(2, 1, 0, 3)
                                                       : D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        g.device->CreateShaderResourceView(res[i], &sd, cpu);
        cpu.ptr += g.view_size;
      }
      return true;
    }

    void DrawPost(PostPass pass, ID3D12PipelineState *pso, D3D12_CPU_DESCRIPTOR_HANDLE rtv, uint64_t target_w,
                  uint32_t target_h, const D3D12_RECT &host_rect, D3D12_GPU_DESCRIPTOR_HANDLE table,
                  const float (&constants)[12])
    {
      auto *list = g.list.Get();
      g.bound.valid = false;
      list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
      D3D12_VIEWPORT vp = {0.0f, 0.0f, float(target_w), float(target_h), 0.0f, 1.0f};
      list->RSSetViewports(1, &vp);
      list->RSSetScissorRects(1, &host_rect);
      list->SetGraphicsRootSignature(g_post.root.Get());
      list->SetPipelineState(pso);
      list->SetGraphicsRootDescriptorTable(0, table);
      list->SetGraphicsRoot32BitConstants(1, 12, constants, 0);
      list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      GpuMark(pass == PostPass::kFxaa ? kGpuFxaa : kGpuAo);
      Crumb("post effect", uint32_t(pass), uint64_t(pso), uint64_t(host_rect.right), uint64_t(host_rect.bottom));
      list->DrawInstanced(3, 1, 0, 0);
    }

    // Whether a resolved rectangle is a whole view of the scene: at least
    // about half the screen each way (a split-screen half too), from a
    // surface as wide as the screen (not the half-size ones of the particles,
    // nor the shadow maps).
    bool SceneSized(const D3D12_RECT &rect, uint32_t pitch)
    {
      uint32_t sw = ao2::aspect::GuestWidth(), sh = ao2::aspect::GuestHeight();
      return pitch >= sw && uint32_t(rect.right - rect.left) * 20 >= sw * 9 &&
             uint32_t(rect.bottom - rect.top) * 20 >= sh * 9;
    }

    // A render target extends to the end of EDRAM, often well past the
    // viewport. Replace its backing store only if the pass writes every
    // live tile. A mirror is live too: another surface may reclaim it later.
    bool CanReplaceScene(const RenderTarget &rt, const D3D12_RECT &rect)
    {
      if (rect.left || rect.top || rect.right != LONG(rt.width) || rect.bottom <= 0 ||
          rect.bottom % 16 || rt.width % 80 || rt.edram_pitch != rt.width ||
          rt.is_64bpp || rt.samples != 1 || rt.depth)
        return false;
      const uint32_t count = (rt.width / 80) * (uint32_t(rect.bottom) / 16);
      if (rt.edram_base + count > std::size(g.edram_owner))
        return false;
      for (uint32_t i = 0; i < std::size(g.edram_owner); ++i)
      {
        const bool inside = i >= rt.edram_base && i < rt.edram_base + count;
        if ((g.edram_owner[i] == &rt) != inside || g.edram_mirror[i][0] == &rt ||
            g.edram_mirror[i][1] == &rt)
          return false;
      }
      return true;
    }

    // RTVs are CPU descriptors consumed at command recording time. The
    // shader-visible SRV already recorded for the old resource stays valid.
    void RotateScene(RenderTarget &rt)
    {
      std::swap(rt.resource, g_post.copy);
      std::swap(rt.state, g_post.copy_state);
      D3D12_RENDER_TARGET_VIEW_DESC view = {};
      view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      view.Format = rt.format;
      g.device->CreateRenderTargetView(rt.resource.Get(), &view, rt.view);
      view.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
      g.device->CreateRenderTargetView(rt.resource.Get(), &view, rt.view_srgb);
    }

    bool PostFxaa(RenderTarget &rt, const D3D12_RECT &rect, bool reference = false)
    {
      if (rt.samples != 1 || rt.format != DXGI_FORMAT_R8G8B8A8_UNORM)
      {
        return false;
      }
      D3D12_RECT host_rect = ScaleRect(rect, rt.scale4);
      D3D12_RESOURCE_DESC rd = rt.resource->GetDesc();
      // The game's edge pass normally follows a lossless scene resolve.
      // Reuse it until the next draw or resolve. Reacquire by serial because
      // guest memory invalidation may have retired the destination meanwhile.
      HostTexture *input = nullptr;
      if (g_post.fxaa_serial && REXCVAR_GET(ao2_native_gpu_fxaa_reuse))
      {
        auto it = g.resolved.find(g_post.fxaa_address);
        if (it != g.resolved.end() && it->second && it->second->serial == g_post.fxaa_serial)
          input = it->second.get();
      }
      if (!RectFits(rt.resource.Get(), host_rect, "fxaa") ||
          (!input && !EnsurePostTexture(g_post.copy, g_post.copy_desc, g_post.copy_state, rd.Format, rd.Width, rd.Height, true)))
      {
        return false;
      }
      ID3D12PipelineState *pso = GetPostPipeline(PostPass::kFxaa, rt.format);
      D3D12_GPU_DESCRIPTOR_HANDLE table;
      const bool rotate = !reference && !input && REXCVAR_GET(ao2_native_gpu_fxaa_rotate) &&
                          g_post.copy_desc.Width == rd.Width && g_post.copy_desc.Height == rd.Height &&
                          CanReplaceScene(rt, rect);
      auto *source = input ? input->resource.Get() : (rotate ? rt.resource.Get() : g_post.copy.Get());
      Trace("    FXAA source: %s\n", input ? "scene resolve" : (rotate ? "rotated scene" : "private copy"));
      if (!pso || !PostViews(source, rt.format, nullptr, DXGI_FORMAT_R32_FLOAT, table, input && input->red_blue_swapped))
      {
        return false;
      }
      if (rotate)
        RotateScene(rt);
      else if (!input)
      {
        Transition(rt.resource.Get(), rt.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(source, g_post.copy_state, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION s = {rt.resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION t = {source, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_BOX box = {UINT(host_rect.left), UINT(host_rect.top), 0, UINT(host_rect.right), UINT(host_rect.bottom), 1};
        g.list->CopyTextureRegion(&t, UINT(host_rect.left), UINT(host_rect.top), 0, &s, &box);
      }
      const auto desc = source->GetDesc();
      Transition(source, input ? input->state : g_post.copy_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(rt.resource.Get(), rt.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      float c[12] = {1.0f / float(desc.Width),
                     1.0f / float(desc.Height),
                     0.0f,
                     0.0f,
                     float(host_rect.left),
                     float(host_rect.top),
                     float(host_rect.right - host_rect.left),
                     float(host_rect.bottom - host_rect.top),
                     0.0f,
                     0.0f,
                     0.0f,
                     REXCVAR_GET(ao2_fxaa_debug) ? 1.0f : 0.0f};
      ForgetUniform(rt, 0, rect);
      DrawPost(PostPass::kFxaa, pso, rt.view, rd.Width, rd.Height, host_rect, table, c);
      // A full capture can compare both paths on the exact same input.
      // The old backing still contains the original unfiltered scene.
      if (rotate && g_trace && !g_trace_text_only)
      {
        CaptureTexture(rt.resource.Get(), rt.state, rt.format, "fxaa_rotated");
        RotateScene(rt);
        if (PostFxaa(rt, rect, true))
          CaptureTexture(rt.resource.Get(), rt.state, rt.format, "fxaa_reference");
        else
          RotateScene(rt);
      }
      return true;
    }

    // The constants of the occlusion passes (see kPostShader).
    void OcclusionConstants(const D3D12_RECT &rect, const D3D12_RECT &host_rect, int32_t level, bool debug,
                            float (&c)[12])
    {
      // The view's horizontal field of view, the vertical one by the rectangle's aspect.
      double fov = std::clamp(double(ao2::camera::SceneFov()), 20.0, 150.0);
      float tan_x = float(std::tan(fov * 3.14159265358979323846 / 360.0));
      float tan_y = tan_x * float(rect.bottom - rect.top) / float(rect.right - rect.left);
      static const float kIntensity[3] = {0.0f, 1.0f, 2.0f}; // exponents
      const float v[12] = {0.0f,
                           0.0f,
                           tan_x,
                           tan_y,
                           float(host_rect.left),
                           float(host_rect.top),
                           float(host_rect.right - host_rect.left),
                           float(host_rect.bottom - host_rect.top),
                           float(REXCVAR_GET(ao2_ambient_occlusion_near)),
                           float(REXCVAR_GET(ao2_ambient_occlusion_radius)),
                           kIntensity[std::clamp(level, 0, 2)],
                           debug ? 1.0f : 0.0f};
      std::memcpy(c, v, sizeof(v));
    }

    D3D12_CPU_DESCRIPTOR_HANDLE TransientRtv(ID3D12Resource *res, DXGI_FORMAT format)
    {
      D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.transient_rtv_heap->GetCPUDescriptorHandleForHeapStart();
      rtv.ptr += uint64_t(g.transient_rtvs_used++ % kTransientRtvCount) * g.rtv_size;
      D3D12_RENDER_TARGET_VIEW_DESC rvd = {};
      rvd.Format = format;
      rvd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      g.device->CreateRenderTargetView(res, &rvd, rtv);
      return rtv;
    }

    // ao2_ambient_occlusion_half: the occlusion of every other pixel each way
    // (a quarter of the pixels), blurred at that size, then brought up to the
    // scene's pixels by depth as it multiplies the scene. Three passes; at
    // 2560x1600 about a third of the full size passes' GPU time.
    bool PostOcclusionHalf(RenderTarget &depth, RenderTarget &color, const D3D12_RECT &rect,
                           const D3D12_RECT &host_rect, int32_t level, bool debug)
    {
      D3D12_RESOURCE_DESC cd = color.resource->GetDesc();
      uint64_t half_w = (cd.Width + 1) / 2;
      uint32_t half_h = (cd.Height + 1) / 2;
      if (!EnsurePostTexture(g_post.occlusion, g_post.occlusion_desc, g_post.occlusion_state, DXGI_FORMAT_R16G16_FLOAT,
                             half_w, half_h, true) ||
          !EnsurePostTexture(g_post.blurred, g_post.blurred_desc, g_post.blurred_state, DXGI_FORMAT_R16G16_FLOAT, half_w,
                             half_h, true))
      {
        return false;
      }
      ID3D12PipelineState *ao_pso = GetPostPipeline(PostPass::kOcclusionHalf, DXGI_FORMAT_R16G16_FLOAT);
      ID3D12PipelineState *blur_pso = GetPostPipeline(PostPass::kBlurHalf, DXGI_FORMAT_R16G16_FLOAT);
      ID3D12PipelineState *up_pso = GetPostPipeline(debug ? PostPass::kUpsampleDebug : PostPass::kUpsample, color.format);
      D3D12_GPU_DESCRIPTOR_HANDLE ao_table, blur_table, up_table;
      DXGI_FORMAT depth_srv = DepthSrvFormat(depth.format);
      if (!ao_pso || !blur_pso || !up_pso ||
          !PostViews(nullptr, DXGI_FORMAT_R16G16_FLOAT, depth.resource.Get(), depth_srv, ao_table) ||
          !PostViews(g_post.occlusion.Get(), DXGI_FORMAT_R16G16_FLOAT, depth.resource.Get(), depth_srv, blur_table) ||
          !PostViews(g_post.blurred.Get(), DXGI_FORMAT_R16G16_FLOAT, depth.resource.Get(), depth_srv, up_table))
      {
        return false;
      }
      float c[12];
      OcclusionConstants(rect, host_rect, level, debug, c);
      c[0] = 1.0f / float(half_w);
      c[1] = 1.0f / float(half_h);
      LONG hw = (host_rect.right - host_rect.left + 1) / 2, hh = (host_rect.bottom - host_rect.top + 1) / 2;
      const D3D12_RECT half_rect = {0, 0, hw, hh};
      Transition(depth.resource.Get(), depth.state,
                 D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_DEPTH_READ);
      Transition(g_post.occlusion.Get(), g_post.occlusion_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      DrawPost(PostPass::kOcclusionHalf, ao_pso, TransientRtv(g_post.occlusion.Get(), DXGI_FORMAT_R16G16_FLOAT),
               g_post.occlusion_desc.Width, g_post.occlusion_desc.Height, half_rect, ao_table, c);
      Transition(g_post.occlusion.Get(), g_post.occlusion_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(g_post.blurred.Get(), g_post.blurred_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      DrawPost(PostPass::kBlurHalf, blur_pso, TransientRtv(g_post.blurred.Get(), DXGI_FORMAT_R16G16_FLOAT),
               g_post.blurred_desc.Width, g_post.blurred_desc.Height, half_rect, blur_table, c);
      Transition(g_post.blurred.Get(), g_post.blurred_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(color.resource.Get(), color.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      DrawPost(PostPass::kUpsample, up_pso, color.view, cd.Width, cd.Height, host_rect, up_table, c);
      return true;
    }

    bool PostOcclusion(RenderTarget &depth, RenderTarget &color, const D3D12_RECT &rect, int32_t level)
    {
      if (depth.samples != 1 || color.samples != 1 || depth.scale4 != color.scale4 ||
          color.format != DXGI_FORMAT_R16G16B16A16_FLOAT)
      {
        return false;
      }
      D3D12_RECT host_rect = ScaleRect(rect, depth.scale4);
      D3D12_RESOURCE_DESC cd = color.resource->GetDesc();
      if (!RectFits(depth.resource.Get(), host_rect, "occlusion depth") ||
          !RectFits(color.resource.Get(), host_rect, "occlusion color"))
      {
        return false;
      }
      bool debug = REXCVAR_GET(ao2_ambient_occlusion_debug);
      if (REXCVAR_GET(ao2_ambient_occlusion_half))
      {
        return PostOcclusionHalf(depth, color, rect, host_rect, level, debug);
      }
      if (!EnsurePostTexture(g_post.occlusion, g_post.occlusion_desc, g_post.occlusion_state, DXGI_FORMAT_R8_UNORM,
                             cd.Width, cd.Height, true))
      {
        return false;
      }
      ID3D12PipelineState *ao_pso = GetPostPipeline(PostPass::kOcclusion, DXGI_FORMAT_R8_UNORM);
      ID3D12PipelineState *apply_pso = GetPostPipeline(debug ? PostPass::kApplyDebug : PostPass::kApply, color.format);
      D3D12_GPU_DESCRIPTOR_HANDLE ao_table, apply_table;
      DXGI_FORMAT depth_srv = DepthSrvFormat(depth.format);
      if (!ao_pso || !apply_pso ||
          !PostViews(nullptr, DXGI_FORMAT_R8_UNORM, depth.resource.Get(), depth_srv, ao_table) ||
          !PostViews(g_post.occlusion.Get(), DXGI_FORMAT_R8_UNORM, depth.resource.Get(), depth_srv, apply_table))
      {
        return false;
      }
      // The view's horizontal field of view, the vertical one by the rectangle's aspect.
      double fov = std::clamp(double(ao2::camera::SceneFov()), 20.0, 150.0);
      float tan_x = float(std::tan(fov * 3.14159265358979323846 / 360.0));
      float tan_y = tan_x * float(rect.bottom - rect.top) / float(rect.right - rect.left);
      static const float kIntensity[3] = {0.0f, 1.0f, 2.0f}; // exponents
      float c[12] = {0.0f,
                     0.0f,
                     tan_x,
                     tan_y,
                     float(host_rect.left),
                     float(host_rect.top),
                     float(host_rect.right - host_rect.left),
                     float(host_rect.bottom - host_rect.top),
                     float(REXCVAR_GET(ao2_ambient_occlusion_near)),
                     float(REXCVAR_GET(ao2_ambient_occlusion_radius)),
                     kIntensity[std::clamp(level, 0, 2)],
                     debug ? 1.0f : 0.0f};
      Transition(depth.resource.Get(), depth.state,
                 D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_DEPTH_READ);
      Transition(g_post.occlusion.Get(), g_post.occlusion_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      D3D12_CPU_DESCRIPTOR_HANDLE rtv = g.transient_rtv_heap->GetCPUDescriptorHandleForHeapStart();
      rtv.ptr += uint64_t(g.transient_rtvs_used++ % kTransientRtvCount) * g.rtv_size;
      D3D12_RENDER_TARGET_VIEW_DESC rvd = {};
      rvd.Format = DXGI_FORMAT_R8_UNORM;
      rvd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      g.device->CreateRenderTargetView(g_post.occlusion.Get(), &rvd, rtv);
      DrawPost(PostPass::kOcclusion, ao_pso, rtv, g_post.occlusion_desc.Width, g_post.occlusion_desc.Height, host_rect,
               ao_table, c);
      Transition(g_post.occlusion.Get(), g_post.occlusion_state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(color.resource.Get(), color.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      DrawPost(PostPass::kApply, apply_pso, color.view, cd.Width, cd.Height, host_rect, apply_table, c);
      return true;
    }

    // At a resolve, before its copy (see the top of this section).
    void PostEffectsAtResolve(const RegisterFile &r, RenderTarget &src, bool is_depth, const D3D12_RECT &rect)
    {
      int32_t aa = REXCVAR_GET(ao2_antialiasing), occlusion = REXCVAR_GET(ao2_ambient_occlusion);
      if (aa != 2 && occlusion <= 0)
      {
        return;
      }
      auto surface = r.Get<reg::RB_SURFACE_INFO>();
      if (!SceneSized(rect, surface.surface_pitch) || !InitPostPasses())
      {
        return;
      }
      if (g_post.frame != g.frame_number)
      {
        g_post.frame = g.frame_number;
        g_post.ao_done = 0;
      }
      if (!is_depth)
      {
        if (src.format == DXGI_FORMAT_R8G8B8A8_UNORM)
        {
          g_post.scene = &src;
          g_post.scene_rect = rect;
          g_post.scene_frame = g.frame_number;
        }
        return;
      }
      if (occlusion <= 0 || g_post.ao_done >= 2)
      {
        return;
      }
      auto color_info = r.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[0]);
      RenderTarget *color = GetRenderTarget(color_info.color_base, uint32_t(color_info.color_format), false,
                                            surface.surface_pitch, surface.msaa_samples);
      if (!color || color == &src || color->format != DXGI_FORMAT_R16G16B16A16_FLOAT)
      {
        return;
      }
      ClaimEdram(*color, rect);
      if (PostOcclusion(src, *color, rect, occlusion))
      {
        ++g_post.ao_done;
      }
    }

    // At a draw: whether it is the game's edge AA pass over this frame's
    // scene and FXAA went over the scene instead (the draw is then skipped).
    bool FxaaInsteadOfDraw(uint64_t ps_hash)
    {
      if (ps_hash != kGameEdgeAAShader || REXCVAR_GET(ao2_antialiasing) != 2 || !g_post.scene ||
          g_post.scene_frame != g.frame_number || !InitPostPasses())
      {
        return false;
      }
      RenderTarget *scene = g_post.scene;
      g_post.scene = nullptr; // once
      BeginFrameIfNeeded();
      return PostFxaa(*scene, g_post.scene_rect);
    }
  } // namespace

  // ------------------------------------------------------------ Draw

  ShaderPrewarmCounts RendererStartShaderPrewarm(ShaderCache &shaders, const std::filesystem::path &catalog,
                                                  bool multiplayer, bool includeVersus)
  {
    g.prewarm_start = std::chrono::steady_clock::now();
    g.defer_catalog = ao2::mp::TransitionVisible();
    // Both guest images inherit the same working directory. DXBC can
    // be shared by content, but learned pipeline lists are mode-specific.
    g.storage_path = multiplayer ? "shader_cache/pipelines_mp.bin" : "shader_cache/pipelines.bin";
    NativeLog("pipeline files: learned %s catalog %s\n", g.storage_path, catalog.filename().string().c_str());
    LoadStorage(shaders, g.storage_path, true);
    if (!catalog.empty())
    {
      LoadStorage(shaders, catalog, false);
    }
    const auto primary = uint32_t(g.prewarm_compiled.size());
    uint32_t versus = multiplayer ? primary : 0;
    if (!multiplayer && includeVersus)
    {
      // Share compiled objects without marking MP records as saved by the campaign.
      std::unordered_set<uint64_t> mpShaders, mpPipelines;
      LoadStorage(shaders, "shader_cache/pipelines_mp.bin", false, &mpShaders, &mpPipelines);
      LoadStorage(shaders, catalog.parent_path() / "shader_prewarm_mp.bin", false, &mpShaders, &mpPipelines);
      versus = uint32_t(mpShaders.size());
      NativeLog("startup Versus: %u shaders, %zu additional pipelines\n", versus, mpPipelines.size());
    }
    // Resolve only after all files are loaded. Never trust pointer
    // fields from disk, including those from truncated learned caches.
    g.waiting_pipelines.reserve(g.prewarm_pipelines.size());
    for (uint32_t i = 0; i < g.prewarm_pipelines.size(); ++i)
    {
      auto &sp = g.prewarm_pipelines[i];
      auto vs = g.prewarm_compiled.find(StoredShaderId(uint8_t(xenos::ShaderType::kVertex), sp.vs_hash,
                                                      sp.vs_modification));
      auto ps = g.prewarm_compiled.find(StoredShaderId(uint8_t(xenos::ShaderType::kPixel), sp.ps_hash,
                                                      sp.ps_modification));
      if (vs == g.prewarm_compiled.end() || (sp.ps_hash && ps == g.prewarm_compiled.end()))
        continue;
      sp.key.vs = vs->second;
      sp.key.ps = sp.ps_hash ? ps->second : nullptr;
      g.waiting_pipelines.push_back(i);
    }
    g.storage_loaded = true;
    NativeLog("pipeline storage: %zu shaders, %zu pipelines to prepare\n", g.prewarm_compiled.size(),
              g.prewarm_pipelines.size());
    return {uint32_t(g.prewarm_compiled.size()), multiplayer ? 0u : primary, versus};
  }

  // During startup the command thread has not started yet. Drain the same
  // completion queue as RendererDraw, without advancing the frame counter.
  uint32_t RendererPendingPipelines(bool advance)
  {
    if (advance && (!g.waiting_pipelines.empty() || !g.pso_queued.empty()))
    {
      if (!Ready())
        return 0;
      PrewarmStep(nullptr);
    }
    return uint32_t(g.waiting_pipelines.size() + g.pso_queued.size());
  }

  // Once all shaders are ready, the PSO queue can only shrink. Helpers
  // exit on an empty queue and are joined before the command thread starts.
  void RendererDrainStartupPipelines(std::vector<std::jthread> &workers)
  {
    const auto target = std::min<size_t>(std::thread::hardware_concurrency(), g.pso_queued.size());
    for (size_t i = BackgroundPsoThreads(); i < target; ++i)
      workers.emplace_back(PsoThreadMain, true);
    NativeLog("startup PSO workers: %zu temporary, %u permanent\n", workers.size(), BackgroundPsoThreads());
  }

  static FILE *PendingDrawLog()
  {
    static FILE *log = ao2::OpenLogFile("native_pending.csv");
    return log;
  }

  // Capture first use even with a fully compiled catalog. Pending draws alone
  // omit all the shaders already ready when the scene starts.
  static void LogShaderUse(const CompiledShader *shader, uint64_t hash, unsigned stage)
  {
    if (!shader || std::exchange(shader->use_logged, true))
      return;
    static FILE *file = ao2::OpenLogFile(ao2::mp::IsVersus() ? "shader_use_mp.csv" : "shader_use.csv");
    if (file)
    {
      std::fprintf(file, "%llu,%u,%016llX,%llX\n", (unsigned long long)g.frame_number, stage,
                   (unsigned long long)hash, (unsigned long long)shader->modification);
      std::fflush(file);
    }
  }

  // A later submission of the same variants is not a replay of a lost
  // draw. Key by compiler entries (including modifications) and EDRAM mode.
  static void TrackPendingDraw(const CompiledShader *vs, const CompiledShader *ps, bool depth,
                               uint64_t vs_hash, uint64_t ps_hash, const char *reason)
  {
    FILE *log = PendingDrawLog();
    if (!log)
      return;
    // Pixel variants may pair with multiple vertex variants. Keep the
    // pair together without reading analysis data owned by a compiler.
    static std::unordered_map<const CompiledShader *,
                              std::unordered_map<const CompiledShader *, uint64_t>> pending[2];
    auto &by_vs = pending[depth];
    uint64_t first = g.frame_number;
    if (reason)
    {
      if (!by_vs[vs].emplace(ps, first).second)
        return;
    }
    else
    {
      auto entry = by_vs.find(vs);
      if (entry == by_vs.end())
        return;
      auto match = entry->second.find(ps);
      if (match == entry->second.end())
        return;
      first = match->second;
      entry->second.erase(match);
      if (entry->second.empty())
        by_vs.erase(entry);
      reason = "submitted";
    }
    static bool header = false;
    if (!std::exchange(header, true))
      std::fputs("frame,first_blocked,event,mode,vs,ps,vs_mod,ps_mod\n", log);
    std::fprintf(log, "%llu,%llu,%s,%s,%016llX,%016llX,%llX,%llX\n",
                 (unsigned long long)g.frame_number, (unsigned long long)first, reason,
                 depth ? "depth" : "color_depth", (unsigned long long)vs_hash, (unsigned long long)ps_hash,
                 (unsigned long long)vs->modification, ps ? (unsigned long long)ps->modification : 0ull);
  }

  void RendererDraw(Pm4Consumer &pm4, const DrawPacket &d, ShaderCache &shaders)
  {
    CommandTimer command_timer{g.frame_draw_ticks};
    if (!Ready())
    {
      return;
    }
    if (g.occlusion_active)
    {
      ++g.occlusion.draws; // a draw that returns before being counted makes the query unknown
    }
    const RegisterFile &r = pm4.regs();
    auto edram_mode = r.Get<reg::RB_MODECONTROL>().edram_mode;
    if (edram_mode != xenos::EdramMode::kColorDepth && edram_mode != xenos::EdramMode::kDepthOnly)
    {
      return;
    }
    auto surface = r.Get<reg::RB_SURFACE_INFO>();
    if (!surface.surface_pitch || !d.index_count)
    {
      return;
    }
    const auto &vs_code = pm4.vertex_shader();
    if (!vs_code.dword_count)
    {
      return;
    }
    PrewarmStep(&shaders);
    auto program_cntl = r.Get<reg::SQ_PROGRAM_CNTL>();
    auto context_misc = r.Get<reg::SQ_CONTEXT_MISC>();
    PhaseTimer timer;

    // List and strip draws go straight to the host (indices fetched in the
    // vertex shader); fans, quads and restarting strips get a host index list.
    static thread_local std::vector<uint32_t> indices;
    indices.clear();
    bool rect = false;
    uint32_t draw_count = 0;
    bool index_fetch = false;
    D3D12_PRIMITIVE_TOPOLOGY topology = DirectTopology(d, r, rect);
    if (topology != D3D_PRIMITIVE_TOPOLOGY_UNDEFINED)
    {
      draw_count = d.index_count;
      if (d.indexed)
      {
        uint32_t available = d.index_words * (d.index_format == xenos::IndexFormat::kInt32 ? 1u : 2u);
        if (available)
        {
          draw_count = std::min(draw_count, available);
        }
        index_fetch = true;
      }
    }
    else
    {
      topology = BuildIndices(d, indices, rect);
      draw_count = uint32_t(indices.size());
    }
    if (topology == D3D_PRIMITIVE_TOPOLOGY_UNDEFINED || !draw_count)
    {
      TraceSkippedDraw("topology", d, pm4);
      ++g.draws_skipped;
      return;
    }

    uint64_t shader_start = __rdtsc();
    HlslModification vm;
    vm.register_count = program_cntl.vs_num_reg + 1;
    const CompiledShader *vs =
        shaders.Get(xenos::ShaderType::kVertex, vs_code.dwords, vs_code.dword_count, vs_code.hash, vm.value);
    const CompiledShader *ps = nullptr;
    const auto &ps_code = pm4.pixel_shader();
    if (edram_mode == xenos::EdramMode::kColorDepth && ps_code.dword_count)
    {
      HlslModification pm;
      pm.register_count = program_cntl.ps_num_reg + 1;
      pm.param_gen_register = program_cntl.param_gen ? (context_misc.param_gen_pos & 31) : 31;
      auto colorcontrol = r.Get<reg::RB_COLORCONTROL>();
      pm.alpha_test = colorcontrol.alpha_test_enable && colorcontrol.alpha_func != xenos::CompareFunction::kAlways;
      ps = shaders.Get(xenos::ShaderType::kPixel, ps_code.dwords, ps_code.dword_count, ps_code.hash, pm.value);
    }
    if (g.track_pending)
    {
      LogShaderUse(vs, vs_code.hash, 0);
      LogShaderUse(ps, ps_code.hash, 1);
    }
    // Traces need complete passes. In async mode retry on the next guest
    // draw, without touching bindings or bytecode still owned by workers.
    const bool ready = !vs || shaders.PrepareDraw(*vs, ps, !g_trace && REXCVAR_GET(ao2_native_gpu_async_pipelines));
    {
      uint64_t shader_ns = TscElapsedNs(shader_start);
      g.frame_shader_ns += shader_ns;
      if (shader_ns > 200000)
      {
        ++g.frame_shader_slow;
      }
    }
    auto track = [&](const char *reason) {
      if (g.track_pending && vs)
        TrackPendingDraw(vs, ps, edram_mode == xenos::EdramMode::kDepthOnly, vs_code.hash,
                         ps ? ps_code.hash : 0, reason);
    };
    if (!ready)
    {
      ++g.draws_pending;
      track("shader");
      return;
    }
    if (!vs || !vs->ok() || (ps && !ps->ok()) ||
        SkipDrawForDebug(vs->shader->ucode_data_hash(), ps ? ps->shader->ucode_data_hash() : 0) ||
        FxaaInsteadOfDraw(ps ? ps->shader->ucode_data_hash() : 0))
    {
      TraceSkippedDraw("shader", d, pm4);
      ++g.draws_skipped;
      return;
    }

    BeginFrameIfNeeded();
    timer.Mark(0);

    // Render targets.
    PipelineKey key;
    key.vs = vs;
    key.ps = ps;
    key.samples = uint8_t(1u << uint32_t(surface.msaa_samples));
    D3D12_CPU_DESCRIPTOR_HANDLE rtvs[4] = {};
    RenderTarget *color_rts[4] = {};
    uint32_t rtv_count = 0;
    uint32_t rt_width = surface.surface_pitch, rt_height = 2048;
    // The draw's render targets are of one surface: one resolution scale.
    uint32_t scale4 = SurfaceScale4(surface.surface_pitch, key.samples);
    auto color_mask = r.v[XE_GPU_REG_RB_COLOR_MASK];
    if (ps && edram_mode == xenos::EdramMode::kColorDepth)
    {
      uint32_t written = ps->shader->writes_color_targets();
      for (uint32_t i = 0; i < 4; ++i)
      {
        uint32_t mask = (color_mask >> (i * 4)) & 0xF;
        if (!(written & (1u << i)) || !mask)
        {
          continue;
        }
        auto ci = r.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[i]);
        RenderTarget *rt = GetRenderTarget(ci.color_base, uint32_t(ci.color_format), false,
                                           surface.surface_pitch, surface.msaa_samples);
        if (!rt)
        {
          continue;
        }
        Transition(rt->resource.Get(), rt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        bool gamma = ci.color_format == xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA;
        rtvs[i] = gamma ? rt->view_srgb : rt->view;
        color_rts[i] = rt;
        rtv_count = i + 1;
        key.rt_formats[i] = uint8_t(gamma ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : rt->format);
        key.write_mask[i] = uint8_t(mask);
        uint32_t blend = r.v[reg::RB_BLENDCONTROL::rt_register_indices[i]];
        reg::RB_BLENDCONTROL b;
        b.value = blend;
        bool opaque = b.color_srcblend == xenos::BlendFactor::kOne &&
                      b.color_destblend == xenos::BlendFactor::kZero &&
                      b.color_comb_fcn == xenos::BlendOp::kAdd &&
                      b.alpha_srcblend == xenos::BlendFactor::kOne &&
                      b.alpha_destblend == xenos::BlendFactor::kZero &&
                      b.alpha_comb_fcn == xenos::BlendOp::kAdd;
        key.blend[i] = opaque ? 0 : (blend ? blend : 0x80000000u);
        rt_height = std::min(rt_height, rt->height);
      }
      // Fill gaps in the RTV array with unused null descriptors is not allowed;
      // use the first bound one's format for holes with zero write mask.
      for (uint32_t i = 0; i < rtv_count; ++i)
      {
        if (!rtvs[i].ptr)
        {
          rtvs[i] = rtvs[rtv_count - 1];
          key.rt_formats[i] = key.rt_formats[rtv_count - 1];
          key.write_mask[i] = 0;
        }
      }
    }
    auto depth_control = r.Get<reg::RB_DEPTHCONTROL>();
    RenderTarget *ds = nullptr;
    float depth_offset = 0.0f; // guest polygon offset (constant part, absolute depth)
    if (depth_control.z_enable || depth_control.stencil_enable)
    {
      auto di = r.Get<reg::RB_DEPTH_INFO>();
      ds = GetRenderTarget(di.depth_base, uint32_t(di.depth_format), true, surface.surface_pitch,
                           surface.msaa_samples);
      if (ds)
      {
        Transition(ds->resource.Get(), ds->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        key.ds_format = uint8_t(ds->format);
        key.depth_control = depth_control.value;
        auto sref = r.Get<reg::RB_STENCILREFMASK>();
        key.stencil_masks = sref.stencilmask | (sref.stencilwritemask << 8);
        rt_height = std::min(rt_height, ds->height);
        if (depth_control.z_enable)
        {
          PolygonOffset(r, TopologyType(topology) == D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE && !rect, scale4,
                        depth_offset, key.depth_bias_slope);
        }
      }
    }
    if (!rtv_count && !ds)
    {
      // The luminance histogram uses pixel shader kills to count samples
      // with all color, depth and stencil writes disabled.
      if (!g.occlusion_active || !ps || color_mask || depth_control.z_enable || depth_control.stencil_enable)
      {
        TraceSkippedDraw("no target", d, pm4);
        ++g.draws_skipped;
        return;
      }
    }

    timer.Mark(1);
    auto mode = r.Get<reg::PA_SU_SC_MODE_CNTL>();
    key.raster = (mode.value & 0x7) | (r.Get<reg::PA_CL_CLIP_CNTL>().clip_disable ? 0x80000000u : 0);
    key.topology = uint8_t(TopologyType(topology));
    key.rect_gs = rect;
    ID3D12PipelineState *pso = GetPipeline(key, vs, ps);
    if (!pso)
    {
      TraceSkippedDraw("pipeline", d, pm4);
      if (g.pso_queued.contains(key))
      {
        ++g.draws_pending;
        track("pipeline");
      }
      else
        ++g.draws_skipped;
      return;
    }

    timer.Mark(2);
    // Scaleform text runs. c8 is the label origin in clip space, c0.a the highlight.
    if (ao2::mp::IsVersus() && vs->shader->ucode_data_hash() == 0x7A6181495DF9A85Cull && ps &&
        ps->shader->ucode_data_hash() == 0x25091952FFCED3DAull)
    {
      auto f = r.Get<xenos::xe_gpu_texture_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0);
      if (f.size_2d.width == 1023 && f.size_2d.height == 511)
      {
        unsigned v = (r.v[XE_GPU_REG_SQ_VS_CONST] & 511) + 8;
        unsigned p = r.v[XE_GPU_REG_SQ_PS_CONST] & 511;
        if (v < 512)
          mp_ui::Label(std::bit_cast<float>(r.v[0x4000 + v * 4]), std::bit_cast<float>(r.v[0x4001 + v * 4]),
                       std::bit_cast<float>(r.v[0x4003 + p * 4]), draw_count);
      }
    }
    TraceDraw(r, d, vs, ps);
    UploadVertexRanges(vs, r, index_fetch ? (d.index_base & 0x1FFFFFFF) : 0,
                       index_fetch ? draw_count * (d.index_format == xenos::IndexFormat::kInt32 ? 4u : 2u) : 0);
    timer.Mark(3);

    // Everything that may submit the command list mid-frame (texture uploads,
    // sampler heap reset) happens before this draw's state is recorded.
    uint32_t tex_info[16][4] = {};
    float tex_size[16][4] = {};
    uint32_t tex_info_used = 0;
    TextureTable ps_textures, vs_textures;
    bool lowres = rtv_count && SmallTarget(surface.surface_pitch, key.samples);
    PrepareTextures(ps, r, ps_textures, tex_info, tex_size, tex_info_used, lowres);
    PrepareTextures(vs, r, vs_textures, tex_info, tex_size, tex_info_used, lowres);
    timer.Mark(4);
    ReserveSamplerTables(2);
    D3D12_GPU_DESCRIPTOR_HANDLE ps_samplers = BindSamplers(ps, r);
    D3D12_GPU_DESCRIPTOR_HANDLE vs_samplers = BindSamplers(vs, r);
    timer.Mark(5);
    D3D12_GPU_DESCRIPTOR_HANDLE ps_table = WriteTextureTable(ps_textures, 0);
    D3D12_GPU_DESCRIPTOR_HANDLE vs_table = WriteTextureTable(vs_textures, 1);
    // Split-screen: a replaced button picture is drawn once per player's part
    // of the screen, ours for the keyboard player, the guest's for the other.
    D3D12_GPU_DESCRIPTOR_HANDLE ps_guest_table = {};
    float split_keys[4], split_pad[4];
    bool split_draw = ps_textures.dual && ao2::prompts::SplitRegions(split_keys, split_pad);
    if (split_draw)
    {
      TextureTable guest = ps_textures;
      for (uint32_t dual = guest.dual; dual; dual &= dual - 1)
      {
        uint32_t i = uint32_t(std::countr_zero(dual));
        guest.resources[i] = guest.guest_resources[i];
        guest.views[i] = guest.guest_views[i];
      }
      ps_guest_table = WriteTextureTable(guest, 0);
    }
    timer.Mark(6);

    const bool tiled_scene = key.samples == 2 && ds && color_rts[0] && ds->height > rt_height &&
                             depth_control.z_enable && !rect && ao2::mp::IsVersus();
    Viewport vp = ComputeViewport(r, rt_width, rt_height, ps && ps->shader->writes_depth(),
                                  tiled_scene ? ds->height : rt_height);
    const auto original_viewport = vp.viewport;
    // The depth-of-field quad can be authored against either the local view
    // or the 1280x720 scene buffer. Both forms use the same local viewport
    // and UVs. Only expand axes whose positions are relative to the buffer.
    constexpr uint64_t kDofCompositeVs = 0x57FEAC21170137E1ull;
    constexpr uint64_t kDofCompositePs = 0x299705FF31C07111ull;
    if (ps && vs->shader->ucode_data_hash() == kDofCompositeVs &&
        ps->shader->ucode_data_hash() == kDofCompositePs && rt_width >= 1280 && rt_height >= 720 &&
        vp.viewport.TopLeftX == 0.0f && vp.viewport.TopLeftY == 0.0f)
    {
      const auto width = ao2::aspect::GuestWidth(), height = ao2::aspect::GuestHeight();
      if ((width < 1280 || height < 720) && d.indexed && d.index_count == 6 &&
          vp.viewport.Width == float(width) &&
          vp.viewport.Height == float(height) && vp.scissor.left == 0 && vp.scissor.top == 0 &&
          vp.scissor.right == LONG(width) && vp.scissor.bottom == LONG(height))
      {
        const auto &bindings = vs->shader->vertex_bindings();
        if (bindings.size() == 1 && r.v[XE_GPU_REG_VGT_INDX_OFFSET] == 0)
        {
          const auto fetch = r.Get<xenos::xe_gpu_vertex_fetch_t>(
              XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0 + bindings[0].fetch_constant * 2);
          constexpr uint32_t kVertexSize = 32, kVertexCount = 4;
          const uint32_t address = (fetch.address << 2) & 0x1FFFFFFF;
          if (fetch.type == xenos::FetchConstantType::kVertex && fetch.size * 4 == kVertexSize * kVertexCount &&
              IsGuestPhysicalReadable(address, kVertexSize * kVertexCount))
          {
            std::array<float, kVertexCount> x, y;
            const uint8_t *vertices = Mem()->TranslatePhysical(address);
            for (uint32_t i = 0; i < kVertexCount; ++i)
            {
              uint32_t raw[2];
              std::memcpy(raw, vertices + i * kVertexSize, sizeof(raw));
              x[i] = std::bit_cast<float>(SwapEndian(raw[0], fetch.endian));
              y[i] = std::bit_cast<float>(SwapEndian(raw[1], fetch.endian));
            }
            const auto buffer_relative = [](const auto &positions, uint32_t local, float buffer)
            {
              const auto [low, high] = std::minmax_element(positions.begin(), positions.end());
              return local < buffer && std::abs((*high - *low) * buffer * 0.5f - local) < 0.5f;
            };
            if (buffer_relative(x, width, 1280.0f))
            {
              vp.ndc_offset[0] *= float(width) / 1280.0f;
              vp.viewport.Width = 1280.0f;
            }
            if (buffer_relative(y, height, 720.0f))
            {
              vp.ndc_offset[1] *= float(height) / 720.0f;
              vp.viewport.Height = 720.0f;
            }
          }
        }
      }
    }

    if (ps && ps->shader->ucode_data_hash() == kDofCompositePs && ao2::camera::ScopeTraceActive())
    {
      static uint64_t next_scope_report = 0;
      if (g.frame_number >= next_scope_report)
      {
        NativeLog("scope DoF frame %llu vs=%016llX guest=%ux%u rt=%ux%u viewport=%g,%g %gx%g -> %gx%g scissor=%ld,%ld,%ld,%ld\n",
                  (unsigned long long)g.frame_number, (unsigned long long)vs->shader->ucode_data_hash(),
                  ao2::aspect::GuestWidth(), ao2::aspect::GuestHeight(), rt_width, rt_height,
                  original_viewport.TopLeftX, original_viewport.TopLeftY, original_viewport.Width,
                  original_viewport.Height, vp.viewport.Width, vp.viewport.Height, vp.scissor.left,
                  vp.scissor.top, vp.scissor.right, vp.scissor.bottom);
        next_scope_report = g.frame_number + 30;
      }
    }
    Trace("    viewport %.0f,%.0f %.0fx%.0f z %g..%g (guest z scale %g offset %g%s) scissor %d,%d-%d,%d\n",
          vp.viewport.TopLeftX, vp.viewport.TopLeftY, vp.viewport.Width, vp.viewport.Height, vp.viewport.MinDepth,
          vp.viewport.MaxDepth, r.F(XE_GPU_REG_PA_CL_VPORT_ZSCALE), r.F(XE_GPU_REG_PA_CL_VPORT_ZOFFSET),
          ps && ps->shader->writes_depth() ? ", ps writes depth" : "", int(vp.scissor.left), int(vp.scissor.top),
          int(vp.scissor.right), int(vp.scissor.bottom));
    // Bring in what other surfaces left in this draw's EDRAM area, then make
    // sure the targets are bound in the right states again.
    g_video_draw.target = nullptr;
    D3D12_RECT covered = vp.scissor;
    bool exact_rect = RectListExtent(r, vs, d, vp, covered);
    if (exact_rect)
    {
      Trace("    rect list covers %d,%d-%d,%d\n", int(covered.left), int(covered.top), int(covered.right),
            int(covered.bottom));
    }
    // A clear-like rectangle (D3D's fast clears) overwrites everything it
    // covers: what other surfaces left in that EDRAM need not be brought in.
    bool may_discard =
        exact_rect && !(ps && (ps->shader->kills_pixels() || r.Get<reg::RB_COLORCONTROL>().alpha_test_enable));
    if (ps && ps->shader->ucode_data_hash() == kSceneToneMapShader &&
        vs->shader->ucode_data_hash() == 0xB6161BC9D3939FBAull && !ps->shader->kills_pixels() &&
        key.samples == 1 && rtv_count == 1 && REXCVAR_GET(ao2_native_gpu_tonemap_overwrite) &&
        ToneMapCoversScissor(r, d, vp))
    {
      may_discard = true;
      Trace("    tone map covers scissor\n");
    }
    // D3D's clear draws: values from the vertices (position z, color at dword 3).
    ClearDrawValues clear_values;
    if (exact_rect)
    {
      GetClearDrawValues(r, vs, ps, d, vp, clear_values);
    }
    const bool clear_quad = may_discard && clear_values.vertices_ok && d.index_count == 3 && !g.occlusion_active &&
                            !mode.cull_front && !mode.cull_back && !r.Get<reg::PA_CL_CLIP_CNTL>().ucp_ena;
    if (clear_quad && !ds && rtv_count == 1 && key.blend[0] == 0 && key.write_mask[0] == 15 &&
        clear_values.color_ok && clear_values.color[0] == 0 && clear_values.color[1] == 0 &&
        clear_values.color[2] == 0 && clear_values.color[3] == 0 && REXCVAR_GET(ao2_native_gpu_direct_clears) &&
        ClearAlias(*color_rts[0], covered, 0, 0))
    {
      g_post.fxaa_serial = 0;
      ++g.draws;
      MaybeSubmitEarly();
      return;
    }
    static std::vector<uint32_t> covered_tiles;
    for (uint32_t i = 0; i < 4; ++i)
    {
      if (RenderTarget *rt = color_rts[i])
      {
        bool overwrite = may_discard && ((color_mask >> (i * 4)) & 0xF) == 0xF && key.blend[i] == 0;
        ClaimEdram(*rt, covered, overwrite ? 1u : 0u);
        auto ci = r.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[i]);
        ForgetUniform(*rt, 0, covered);
        if (overwrite && clear_values.color_ok && !ci.color_exp_bias && UniformColorFormat(rt->edram_format) &&
            ci.color_format != xenos::ColorRenderTargetFormat::k_8_8_8_8_GAMMA)
        {
          TilesInside(*rt, covered, covered_tiles);
          SetUniform(*rt, 0, covered_tiles, PackColorRaw(clear_values.color, rt->edram_format));
        }
      }
    }
    if (ds)
    {
      auto sref = r.Get<reg::RB_STENCILREFMASK>();
      auto replaces = [](xenos::CompareFunction func, xenos::StencilOp zpass) {
        return func == xenos::CompareFunction::kAlways && zpass == xenos::StencilOp::kReplace;
      };
      bool depth_overwrite = may_discard && depth_control.z_enable && depth_control.z_write_enable &&
                             depth_control.zfunc == xenos::CompareFunction::kAlways;
      bool stencil_overwrite = may_discard && depth_control.stencil_enable && sref.stencilwritemask == 0xFF &&
                               replaces(depth_control.stencilfunc, depth_control.stencilzpass) &&
                               (!depth_control.backface_enable ||
                                replaces(depth_control.stencilfunc_bf, depth_control.stencilzpass_bf));
      if (depth_control.stencil_enable)
      {
        ds->stencil_used = true;
      }
      if (clear_quad && stencil_overwrite && !ps && !rtv_count &&
          ((!depth_control.z_enable && REXCVAR_GET(ao2_native_gpu_stencil_in_place) &&
            ClearSceneStencil(*ds, covered, uint8_t(sref.stencilref))) ||
           (depth_overwrite && clear_values.depth_ok && depth_offset == 0.0f && REXCVAR_GET(ao2_native_gpu_direct_clears) &&
            ClearAlias(*ds, covered, EncodeDepth24(clear_values.Depth(vp), ds->edram_format), uint8_t(sref.stencilref)))))
      {
        g_post.fxaa_serial = 0;
        ++g.draws;
        MaybeSubmitEarly();
        return;
      }
      ClaimEdram(*ds, covered, (depth_overwrite ? 1u : 0u) | (stencil_overwrite ? 2u : 0u));
      // Partially covered tiles hold mixed values: only whole ones become uniform.
      if (depth_control.z_enable && depth_control.z_write_enable)
      {
        ForgetUniform(*ds, 0, covered);
        if (depth_overwrite && clear_values.depth_ok)
        {
          const uint32_t depth24 = EncodeDepth24(clear_values.Depth(vp), ds->edram_format);
          if (!ps && depth_offset == 0.0f)
          {
            ds->exact_depth_clear = covered;
            ds->exact_depth24 = depth24;
          }
          TilesInside(*ds, covered, covered_tiles);
          SetUniform(*ds, 0, covered_tiles, depth24 << 8);
        }
      }
      if (depth_control.stencil_enable && sref.stencilwritemask)
      {
        ForgetUniform(*ds, 1, covered);
        if (stencil_overwrite && clear_values.vertices_ok)
        {
          TilesInside(*ds, covered, covered_tiles);
          SetUniform(*ds, 1, covered_tiles, sref.stencilref);
        }
      }
      if (g.occlusion_active && REXCVAR_GET(ao2_native_gpu_occlusion_depth_snap))
      {
        SnapDepthForOcclusion(*ds);
      }
      Transition(ds->resource.Get(), ds->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    }
    if (g_trace && color_rts[0] && CaptureDrawRequested(g.draws, vs->shader->ucode_data_hash()))
    {
      char name[64];
      std::snprintf(name, sizeof(name), "%03llu_before%llu_rt%u_fmt%u", (unsigned long long)g.capture_index++,
                    (unsigned long long)g.draws, color_rts[0]->edram_base, color_rts[0]->edram_format);
      CaptureTexture(color_rts[0]->resource.Get(), color_rts[0]->state, color_rts[0]->format, name);
    }
    for (RenderTarget *rt : color_rts)
    {
      if (rt)
      {
        Transition(rt->resource.Get(), rt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      }
    }
    timer.Mark(7);
    XeSystemConstants sys;
    FillSystemConstants(r, vp, tex_info, tex_size, index_fetch ? &d : nullptr, scale4, sys);
    if (depth_offset != 0.0f)
    {
      // Host NDC z [0, 1] spans the viewport's depth range: offset / range in
      // NDC (times w, like ndc_offset) is `depth_offset` in the depth buffer.
      float range = vp.viewport.MaxDepth - vp.viewport.MinDepth;
      if (range > 0.0f)
      {
        sys.ndc_offset[2] += depth_offset / range;
      }
    }
    D3D12_GPU_VIRTUAL_ADDRESS vs_constants = UploadFloatConstants(r, false);
    D3D12_GPU_VIRTUAL_ADDRESS ps_constants = ps ? UploadFloatConstants(r, true, ps->shader->ucode_data_hash())
                                               : vs_constants;
    D3D12_GPU_VIRTUAL_ADDRESS sys_constants = Upload(&sys, sizeof(sys));
    D3D12_GPU_VIRTUAL_ADDRESS ib = indices.empty() ? 0 : Upload(indices.data(), indices.size() * 4, 4);
    if (!vs_constants || !ps_constants || !sys_constants || (!indices.empty() && !ib))
    {
      TraceSkippedDraw("upload", d, pm4);
      ++g.draws_skipped;
      return;
    }
    timer.Mark(8);

    const bool video_hit = ps && ps->shader->ucode_data_hash() == 0x7F5DA80D5F1E4194ull &&
                     vs->shader->ucode_data_hash() == 0xD395CD5B21DBF8F9ull &&
                     rtv_count == 1 && color_rts[0] && key.rt_formats[0] == DXGI_FORMAT_R8G8B8A8_UNORM &&
                     key.blend[0] == 0 && key.write_mask[0] == 15 && !ds && !split_draw && !g.occlusion_active &&
                     sys.color_exp_bias[0] == 1.0f && REXCVAR_GET(ao2_native_gpu_video_reuse) &&
                     RestoreVideo(r, d, vp, ps_textures, *color_rts[0]);
    auto *list = g.list.Get();
    auto &b = g.bound;
    bool fresh = !b.valid;
    if (fresh)
    {
      list->SetGraphicsRootSignature(g.root_signature.Get());
      list->SetGraphicsRootShaderResourceView(kRootSharedMemory, g.shared_memory->GetGPUVirtualAddress());
      b.valid = true;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = ds ? ds->view : D3D12_CPU_DESCRIPTOR_HANDLE{};
    if (fresh || b.rtv_count != rtv_count || b.dsv.ptr != dsv.ptr ||
        std::memcmp(b.rtvs, rtvs, rtv_count * sizeof(rtvs[0])))
    {
      list->OMSetRenderTargets(rtv_count, rtv_count ? rtvs : nullptr, FALSE, ds ? &ds->view : nullptr);
      b.rtv_count = rtv_count;
      std::memcpy(b.rtvs, rtvs, sizeof(rtvs));
      b.dsv = dsv;
    }
    D3D12_VIEWPORT host_viewport = vp.viewport;
    float host_scale = float(scale4) * 0.25f;
    host_viewport.TopLeftX *= host_scale;
    host_viewport.TopLeftY *= host_scale;
    host_viewport.Width *= host_scale;
    host_viewport.Height *= host_scale;
    D3D12_RECT host_scissor = ScaleRect(vp.scissor, scale4);
    if (fresh || std::memcmp(&b.viewport, &host_viewport, sizeof(b.viewport)))
    {
      list->RSSetViewports(1, &host_viewport);
      b.viewport = host_viewport;
    }
    if (fresh || std::memcmp(&b.scissor, &host_scissor, sizeof(b.scissor)))
    {
      list->RSSetScissorRects(1, &host_scissor);
      b.scissor = host_scissor;
    }
    float blend_factor[4] = {r.F(XE_GPU_REG_RB_BLEND_RED), r.F(XE_GPU_REG_RB_BLEND_GREEN),
                             r.F(XE_GPU_REG_RB_BLEND_BLUE), r.F(XE_GPU_REG_RB_BLEND_ALPHA)};
    if (fresh || std::memcmp(b.blend, blend_factor, sizeof(blend_factor)))
    {
      list->OMSetBlendFactor(blend_factor);
      std::memcpy(b.blend, blend_factor, sizeof(blend_factor));
    }
    uint32_t stencil_ref = r.Get<reg::RB_STENCILREFMASK>().stencilref;
    if (fresh || b.stencil_ref != stencil_ref)
    {
      list->OMSetStencilRef(stencil_ref);
      b.stencil_ref = stencil_ref;
    }
    if (fresh || b.pso != pso)
    {
      list->SetPipelineState(pso);
      b.pso = pso;
    }
    const D3D12_GPU_VIRTUAL_ADDRESS cbvs[3] = {vs_constants, ps_constants, sys_constants};
    const UINT cbv_params[3] = {kRootVSConstants, kRootPSConstants, kRootSystemConstants};
    for (uint32_t i = 0; i < 3; ++i)
    {
      if (fresh || b.cbv[i] != cbvs[i])
      {
        list->SetGraphicsRootConstantBufferView(cbv_params[i], cbvs[i]);
        b.cbv[i] = cbvs[i];
      }
    }
    const D3D12_GPU_DESCRIPTOR_HANDLE tables[4] = {ps_table, vs_table, ps_samplers, vs_samplers};
    const UINT table_params[4] = {kRootPSTextures, kRootVSTextures, kRootPSSamplers, kRootVSSamplers};
    for (uint32_t i = 0; i < 4; ++i)
    {
      if (fresh || b.tables[i].ptr != tables[i].ptr)
      {
        list->SetGraphicsRootDescriptorTable(table_params[i], tables[i]);
        b.tables[i] = tables[i];
      }
    }
    if (fresh || b.topology != topology)
    {
      list->IASetPrimitiveTopology(topology);
      b.topology = topology;
    }
    GpuMark(kGpuDraw);
    Crumb("draw", uint64_t(pso), draw_count, rtv_count, ds ? uint64_t(ds->resource.Get()) : 0);
    uint32_t stamp_begin = g_trace ? GpuStamp(kGpuDraw) : UINT32_MAX;
    // Only the draw itself is counted, not the EDRAM transfers recorded for it.
    uint32_t occlusion_index =
        g.occlusion_active ? BeginOcclusionSegment(ds ? ds->resource.Get() : nullptr) : UINT32_MAX;
    if (occlusion_index != UINT32_MAX)
    {
      constexpr uint64_t kVisibilityBoxVertexShader = 0x4C399BB420A0E4DBull;
      g.occlusion.box_visibility &= ds && depth_control.z_enable && !depth_control.z_write_enable && !color_mask &&
                                   !ps && vs->shader->ucode_data_hash() == kVisibilityBoxVertexShader;
    }
    if (!indices.empty())
    {
      D3D12_INDEX_BUFFER_VIEW ibv = {ib, UINT(indices.size() * 4), DXGI_FORMAT_R32_UINT};
      list->IASetIndexBuffer(&ibv);
    }
    auto issue = [&] {
      track(nullptr);
      if (indices.empty())
      {
        list->DrawInstanced(draw_count, 1, 0, 0);
      }
      else
      {
        list->DrawIndexedInstanced(UINT(indices.size()), 1, 0, 0, 0);
      }
    };
    // Compare the composite before subsequent translucency changes the
    // scene. Use a private copy for blending and leave the stencil intact.
    const bool compare_particles = g_trace && !g_trace_text_only && ps && !ps->particle_reference.empty() &&
        REXCVAR_GET(ao2_native_gpu_compare_particles) &&
        !split_draw && !g.occlusion_active && rtv_count == 1 && color_rts[0] && key.samples == 1 &&
        !depth_control.z_write_enable;
    if (compare_particles)
    {
      auto &target = *color_rts[0];
      D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
      BuildPipelineDesc(key, vs, ps, desc);
      desc.DepthStencilState.StencilWriteMask = 0;
      ComPtr<ID3DBlob> code, errors;
      const auto &hlsl = ps->particle_reference;
      HRESULT hr = ShaderCompiler()(hlsl.data(), hlsl.size(), nullptr, nullptr, nullptr, "main", "ps_5_1",
                                    D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &errors);
      if (SUCCEEDED(hr))
      {
        desc.PS = {code->GetBufferPointer(), code->GetBufferSize()};
        ComPtr<ID3D12PipelineState> reference;
        ComPtr<ID3D12Resource> scratch;
        auto td = target.resource->GetDesc();
        D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT};
        auto state = D3D12_RESOURCE_STATE_COPY_DEST;
        if (SUCCEEDED(g.device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&reference))) &&
            SUCCEEDED(g.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &td, state, nullptr,
                                                        IID_PPV_ARGS(&scratch))))
        {
          Transition(target.resource.Get(), target.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
          list->CopyResource(scratch.Get(), target.resource.Get());
          Transition(target.resource.Get(), target.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          Transition(scratch.Get(), state, D3D12_RESOURCE_STATE_RENDER_TARGET);
          auto handle = g.transient_rtv_heap->GetCPUDescriptorHandleForHeapStart();
          handle.ptr += uint64_t(g.transient_rtvs_used++ % kTransientRtvCount) * g.rtv_size;
          D3D12_RENDER_TARGET_VIEW_DESC view = {};
          view.Format = target.format;
          view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
          g.device->CreateRenderTargetView(scratch.Get(), &view, handle);
          list->OMSetRenderTargets(1, &handle, FALSE, ds ? &ds->view : nullptr);
          list->SetPipelineState(reference.Get());
          issue();
          list->SetPipelineState(pso);
          list->OMSetRenderTargets(1, rtvs, FALSE, ds ? &ds->view : nullptr);
          CaptureTexture(scratch.Get(), state, target.format, "particles_reference_" + std::to_string(g.draws));
          CurrentFrame().capture_pipelines.push_back(std::move(reference));
          DeferRelease(std::move(scratch));
        }
      }
    }
    if (video_hit)
    {
      // The half-pixel origin can leave the first host row/column untouched.
      // Rasterize the first guest row and column with the original shader.
      const LONG edge = ScaleEdge(1, scale4);
      D3D12_RECT top = {0, 0, host_scissor.right, edge}, left = {0, edge, edge, host_scissor.bottom};
      list->RSSetScissorRects(1, &top);
      issue();
      list->RSSetScissorRects(1, &left);
      issue();
      list->RSSetScissorRects(1, &host_scissor);
      // When inspecting this draw, make an independent reference using
      // the same three plane uploads. Comparing different frames of a
      // playing movie would not test conversion reuse.
      if (g_trace && !g_trace_text_only && CaptureDrawRequested(g.draws, vs->shader->ucode_data_hash()))
      {
        auto &target = *color_rts[0];
        CaptureTexture(target.resource.Get(), target.state, target.format,
                       "video_cached_" + std::to_string(g.draws));
        Transition(target.resource.Get(), target.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        issue();
      }
    }
    else if (!split_draw)
    {
      issue();
      if (compare_particles)
      {
        auto &target = *color_rts[0];
        CaptureTexture(target.resource.Get(), target.state, target.format, "particles_fast_" + std::to_string(g.draws));
        Transition(target.resource.Get(), target.state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      }
    }
    else
    {
      // The players' parts of the guest back buffer, in host pixels: the
      // draw once clipped to each, with that player's pictures.
      float gw = float(ao2::aspect::GuestWidth()), gh = float(ao2::aspect::GuestHeight());
      for (int pass = 0; pass < 2; ++pass)
      {
        const float *f = pass == 0 ? split_keys : split_pad;
        D3D12_RECT part = {LONG(std::lround(f[0] * gw)), LONG(std::lround(f[1] * gh)), LONG(std::lround(f[2] * gw)),
                           LONG(std::lround(f[3] * gh))};
        part = ScaleRect(part, scale4);
        D3D12_RECT clip = {std::max(part.left, host_scissor.left), std::max(part.top, host_scissor.top),
                           std::min(part.right, host_scissor.right), std::min(part.bottom, host_scissor.bottom)};
        if (clip.left >= clip.right || clip.top >= clip.bottom)
        {
          continue;
        }
        list->RSSetScissorRects(1, &clip);
        list->SetGraphicsRootDescriptorTable(kRootPSTextures, pass == 0 ? ps_table : ps_guest_table);
        issue();
      }
      list->RSSetScissorRects(1, &host_scissor);
      list->SetGraphicsRootDescriptorTable(kRootPSTextures, ps_table);
      b.scissor = host_scissor;
      b.tables[0] = ps_table;
    }
    if (occlusion_index != UINT32_MAX)
    {
      list->EndQuery(g.occlusion_heap.Get(), D3D12_QUERY_TYPE_OCCLUSION, occlusion_index);
      if (g.occlusion.count == 1 && REXCVAR_GET(ao2_native_gpu_occlusion_depth_snap))
      {
        NoteOcclusionGeometry(r, vs, d);
        auto box = std::make_shared<BoxCapture>();
        // One copy of each buffer per frame (all the frame's boxes read them).
        static uint64_t cache_frame = UINT64_MAX;
        static std::unordered_map<uint64_t, std::shared_ptr<const std::vector<uint8_t>>> cache;
        if (cache_frame != g.frame_number)
        {
          cache_frame = g.frame_number;
          cache.clear();
        }
        for (const auto &binding : vs->shader->vertex_bindings())
        {
          xenos::xe_gpu_vertex_fetch_t fetch;
          std::memcpy(&fetch, &r.v[0x4800 + binding.fetch_constant * 2], sizeof(fetch));
          BoxCapture::Buffer buffer;
          buffer.fetch_constant = binding.fetch_constant;
          buffer.address = (fetch.address << 2) & 0x1FFFFFFF;
          buffer.size = std::min<uint32_t>(fetch.size << 2, 64 << 10);
          buffer.stride = binding.stride_words * 4;
          buffer.endian = uint32_t(fetch.endian);
          if (buffer.size && buffer.address + uint64_t(buffer.size) <= kPhysicalSize &&
              IsGuestPhysicalReadable(buffer.address, buffer.size))
          {
            auto &bytes = cache[(uint64_t(buffer.address) << 32) | buffer.size];
            if (!bytes)
            {
              const uint8_t *p = Mem()->TranslatePhysical(buffer.address);
              bytes = std::make_shared<const std::vector<uint8_t>>(p, p + buffer.size);
            }
            buffer.bytes = bytes;
          }
          box->buffers.push_back(std::move(buffer));
        }
        box->first_vertex = d.indexed ? 0 : r.v[XE_GPU_REG_VGT_INDX_OFFSET];
        box->count = d.index_count;
        box->prim = uint32_t(d.prim_type);
        box->vs_hash = vs->shader->ucode_data_hash();
        box->vs = vs;
        ReadConstants(r, vs, false, box->vs_consts);
        box->key = key;
        box->viewport = host_viewport;
        box->scissor = host_scissor;
        std::memcpy(box->ndc_scale, vp.ndc_scale, sizeof(box->ndc_scale));
        std::memcpy(box->ndc_offset, vp.ndc_offset, sizeof(box->ndc_offset));
        box->scale4 = scale4;
        box->clip_cntl = r.v[XE_GPU_REG_PA_CL_CLIP_CNTL];
        box->mode_cntl = r.v[XE_GPU_REG_PA_SU_SC_MODE_CNTL];
        box->vte_cntl = r.v[XE_GPU_REG_PA_CL_VTE_CNTL];
        box->depth_info = r.v[XE_GPU_REG_RB_DEPTH_INFO];
        g.occlusion.box = std::move(box);
      }
    }
    if (stamp_begin != UINT32_MAX)
    {
      uint32_t stamp_end = GpuStamp(kGpuDraw);
      if (stamp_end != UINT32_MAX)
      {
        g.draw_timings_slot = g.frame_index;
        g.draw_timings.push_back({g.draws, vs->shader->ucode_data_hash(), ps ? ps->shader->ucode_data_hash() : 0,
                                  stamp_begin, stamp_end,
                                  uint32_t(vp.viewport.Width) * uint32_t(vp.viewport.Height)});
      }
    }
    timer.Mark(9);
    if (g_trace && REXCVAR_GET(ao2_native_gpu_capture_draws) && g.draws % 100 == 0 && color_rts[0])
    {
      char name[64];
      std::snprintf(name, sizeof(name), "%03llu_draw%llu_rt%u_fmt%u", (unsigned long long)g.capture_index++,
                    (unsigned long long)g.draws, color_rts[0]->edram_base, color_rts[0]->edram_format);
      CaptureTexture(color_rts[0]->resource.Get(), color_rts[0]->state, color_rts[0]->format, name);
    }
    if (g_trace && color_rts[0])
    {
      ProbePixel(*color_rts[0], g.draws, vs->shader->ucode_data_hash(), ps ? ps->shader->ucode_data_hash() : 0);
    }
    if (g_trace && CaptureDrawRequested(g.draws, vs->shader->ucode_data_hash()))
    {
      // Targets after this draw (--ao2_native_gpu_capture_after_draws).
      char name[64];
      if (color_rts[0])
      {
        std::snprintf(name, sizeof(name), "%03llu_after%llu_rt%u_fmt%u", (unsigned long long)g.capture_index++,
                      (unsigned long long)g.draws, color_rts[0]->edram_base, color_rts[0]->edram_format);
        CaptureTexture(color_rts[0]->resource.Get(), color_rts[0]->state, color_rts[0]->format, name);
      }
      if (ds && ds->format == DXGI_FORMAT_D32_FLOAT_S8X24_UINT)
      {
        std::snprintf(name, sizeof(name), "%03llu_after%llu_depth%u", (unsigned long long)g.capture_index++,
                      (unsigned long long)g.draws, ds->edram_base);
        CaptureTexture(ds->resource.Get(), ds->state, DXGI_FORMAT_R32_FLOAT, name, 0);
        std::snprintf(name, sizeof(name), "%03llu_after%llu_stencil%u", (unsigned long long)g.capture_index++,
                      (unsigned long long)g.draws, ds->edram_base);
        CaptureTexture(ds->resource.Get(), ds->state, DXGI_FORMAT_R8_UINT, name, 1);
      }
    }
    g_post.fxaa_serial = 0;
    ++g.draws;
    MaybeSubmitEarly();
  }

  // ------------------------------------------------------------ Resolve

  void RendererResolve(Pm4Consumer &pm4, const DrawPacket &)
  {
    auto *video_target = std::exchange(g_video_draw.target, nullptr);
    g_post.fxaa_serial = 0;
    CommandTimer command_timer{g.frame_resolve_ticks};
    if (!Ready())
    {
      return;
    }
    const RegisterFile &r = pm4.regs();
    auto copy = r.Get<reg::RB_COPY_CONTROL>();
    auto surface = r.Get<reg::RB_SURFACE_INFO>();
    if (!surface.surface_pitch)
    {
      return;
    }
    BeginFrameIfNeeded();

    // Rectangle from the three vertices D3D puts in vertex fetch constant 0
    // (port of the SDK's draw_util::GetResolveInfo): the same coordinates
    // address the EDRAM surface and the destination texture.
    auto fetch = r.Get<xenos::xe_gpu_vertex_fetch_t>(XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0);
    if (fetch.type != xenos::FetchConstantType::kVertex || fetch.size != 6 ||
        !IsGuestPhysicalReadable(fetch.address << 2, 24))
    {
      return;
    }
    int32_t v[6];
    {
      const uint8_t *p = Mem()->TranslatePhysical(fetch.address << 2);
      float half_pixel = r.Get<reg::PA_SU_VTX_CNTL>().pix_center == xenos::PixelCenter::kD3DZero ? 0.5f : 0.0f;
      for (uint32_t i = 0; i < 6; ++i)
      {
        uint32_t raw;
        std::memcpy(&raw, p + i * 4, 4);
        raw = SwapEndian(raw, fetch.endian);
        float f;
        std::memcpy(&f, &raw, 4);
        // To 16.8 fixed point like the rasterizer.
        v[i] = int32_t(std::clamp((f + half_pixel) * 256.0f, -8388608.0f, 8388607.0f));
      }
    }
    int32_t x0 = (std::min({v[0], v[2], v[4]}) + 127) >> 8;
    int32_t y0 = (std::min({v[1], v[3], v[5]}) + 127) >> 8;
    int32_t x1 = (std::max({v[0], v[2], v[4]}) + 127) >> 8;
    int32_t y1 = (std::max({v[1], v[3], v[5]}) + 127) >> 8;
    auto window_offset = r.Get<reg::PA_SC_WINDOW_OFFSET>();
    if (r.Get<reg::PA_SU_SC_MODE_CNTL>().vtx_window_offset_enable)
    {
      x0 += window_offset.window_x_offset;
      x1 += window_offset.window_x_offset;
      y0 += window_offset.window_y_offset;
      y1 += window_offset.window_y_offset;
    }
    {
      auto tl = r.Get<reg::PA_SC_WINDOW_SCISSOR_TL>();
      auto br = r.Get<reg::PA_SC_WINDOW_SCISSOR_BR>();
      int32_t sx0 = int32_t(tl.tl_x), sy0 = int32_t(tl.tl_y), sx1 = int32_t(br.br_x), sy1 = int32_t(br.br_y);
      if (!tl.window_offset_disable)
      {
        sx0 += window_offset.window_x_offset;
        sx1 += window_offset.window_x_offset;
        sy0 += window_offset.window_y_offset;
        sy1 += window_offset.window_y_offset;
      }
      sx0 = std::max(sx0, 0);
      sy0 = std::max(sy0, 0);
      x0 = std::clamp(x0, sx0, std::max(sx0, sx1));
      x1 = std::clamp(x1, sx0, std::max(sx0, sx1));
      y0 = std::clamp(y0, sy0, std::max(sy0, sy1));
      y1 = std::clamp(y1, sy0, std::max(sy0, sy1));
    }
    x0 &= ~7;
    y0 &= ~7;
    x1 = (x1 + 7) & ~7;
    y1 = (y1 + 7) & ~7;
    int32_t pitch_aligned = int32_t(surface.surface_pitch & ~7u);
    x0 = std::min(x0, pitch_aligned);
    x1 = std::min(x1, pitch_aligned);
    y1 = std::min(y1, y0 + 8192);

    bool is_depth = copy.copy_src_select >= 4;
    auto color_info = r.Get<reg::RB_COLOR_INFO>(reg::RB_COLOR_INFO::rt_register_indices[copy.copy_src_select & 3]);
    auto depth_info = r.Get<reg::RB_DEPTH_INFO>();
    RenderTarget *src = is_depth ? GetRenderTarget(depth_info.depth_base, uint32_t(depth_info.depth_format), true,
                                                   surface.surface_pitch, surface.msaa_samples)
                                 : GetRenderTarget(color_info.color_base, uint32_t(color_info.color_format), false,
                                                   surface.surface_pitch, surface.msaa_samples);
    if (!src)
    {
      return;
    }
    x1 = std::min(x1, int32_t(src->width));
    y1 = std::min(y1, int32_t(src->height));
    auto dest_info = r.Get<reg::RB_COPY_DEST_INFO>();
    auto dest_pitch = r.Get<reg::RB_COPY_DEST_PITCH>();
    uint32_t dest_base = r.v[XE_GPU_REG_RB_COPY_DEST_BASE] & 0x1FFFFFFF;
    RingResolve(is_depth, is_depth ? depth_info.depth_base : color_info.color_base,
                is_depth ? uint32_t(depth_info.depth_format) : uint32_t(color_info.color_format), x0, y0, x1, y1,
                dest_base, unsigned(copy.copy_command));
    if (g_trace)
    {
      Trace("resolve: %s src base %u fmt %u %ux%u x%u rect %d,%d-%d,%d (window offset %d,%d) -> %08X pitch %u "
            "height %u fmt %u num %u exp_bias %d swap %u sample %u cmd %u clear c%u d%u color %08X/%08X depth %08X\n",
            is_depth ? "depth" : "color", is_depth ? depth_info.depth_base : color_info.color_base,
            is_depth ? unsigned(depth_info.depth_format) : unsigned(color_info.color_format), src->width, src->height,
            src->samples, x0, y0, x1, y1, int(window_offset.window_x_offset), int(window_offset.window_y_offset),
            dest_base, dest_pitch.copy_dest_pitch, dest_pitch.copy_dest_height, unsigned(dest_info.copy_dest_format),
            unsigned(dest_info.copy_dest_number), int(dest_info.copy_dest_exp_bias), unsigned(dest_info.copy_dest_swap), unsigned(copy.copy_sample_select), unsigned(copy.copy_command),
            copy.color_clear_enable, copy.depth_clear_enable, r.v[XE_GPU_REG_RB_COLOR_CLEAR],
            r.v[XE_GPU_REG_RB_COLOR_CLEAR_LO], r.v[XE_GPU_REG_RB_DEPTH_CLEAR]);
    }
    if (x1 <= x0 || y1 <= y0)
    {
      return;
    }
    ClaimEdram(*src, D3D12_RECT{x0, y0, x1, y1});

    if (copy.copy_command == xenos::CopyCommand::kRaw || copy.copy_command == xenos::CopyCommand::kConvert)
    {
      PostEffectsAtResolve(r, *src, is_depth, D3D12_RECT{x0, y0, x1, y1});
      ResolveFormat rf = GetResolveFormat(uint32_t(dest_info.copy_dest_format), is_depth);
      uint32_t w = std::max<uint32_t>(dest_pitch.copy_dest_pitch, uint32_t(x1));
      uint32_t h = std::max<uint32_t>(dest_pitch.copy_dest_height, uint32_t(y1));
      w = std::min(w, 8192u);
      h = std::min(h, 8192u);
      // A depth resolve into the middle of a texture an earlier resolve made (the
      // shadow cascades: four 800x800 viewports resolved one after another
      // into one 3200x800 texture, each at the guest address of its 800
      // texel column - a multiple of a 32x32 tile - and sampled together as
      // that texture) goes into that texture at its column instead of a
      // texture of its own that only the first 800 columns of hold anything.
      std::unique_ptr<HostTexture> *merged = nullptr;
      uint32_t dest_x_offset = 0, dest_y_offset = 0, merged_base = dest_base;
      // Tiled MSAA reuses the same EDRAM for successive horizontal strips.
      // Versus resolves rows 512..719 from local rows 0..207 with window Y
      // -512 and a destination advanced by 512 rows (8 B/px HDR, 4 B/px Z).
      // Match the exact earlier resolve, not another texture in the same range.
      const int32_t row = -int32_t(window_offset.window_y_offset);
      if (src->samples > 1 && row > 0 && row % 32 == 0 && window_offset.window_x_offset == 0 &&
          x0 == 0 && y0 == 0 && uint32_t(y1 + row) <= h)
      {
        const uint32_t stride = ((w + 31) & ~31u) * BytesPerTexel(rf.unorm);
        const uint32_t delta = uint32_t(row) * stride;
        if (delta <= dest_base)
        {
          auto it = g.resolved.find(dest_base - delta);
          if (it != g.resolved.end() && it->second)
          {
            auto &top = *it->second;
            if (top.resource && top.last_frame == g.frame_number && top.from_depth == is_depth &&
                top.format == rf.unorm && top.width == w && top.height >= h && top.scale4 == src->scale4)
            {
              merged = &it->second;
              merged_base = it->first;
              dest_y_offset = uint32_t(row);
              if (g_trace)
                Trace("    MSAA strip %08X -> %08X rows %d..%d\n", dest_base, merged_base, row, row + y1);
            }
          }
        }
      }
      if (is_depth && !merged)
      {
        const uint32_t tile_bytes = 32 * 32 * BytesPerPixel(rf.unorm);
        const uint32_t band_bytes = ((w + 31) & ~31u) * 32 * BytesPerPixel(rf.unorm);
        for (auto &[base, candidate] : g.resolved)
        {
          if (!candidate || !candidate->resource || base >= dest_base || !candidate->from_depth ||
              candidate->format != rf.unorm || candidate->width != w || candidate->height < h ||
              candidate->scale4 != src->scale4)
          {
            continue;
          }
          uint32_t delta = dest_base - base;
          if (delta >= band_bytes || delta % tile_bytes != 0)
          {
            continue;
          }
          uint32_t x_offset = delta / tile_bytes * 32;
          if (x_offset + uint32_t(x1) > w)
          {
            continue;
          }
          merged = &candidate;
          merged_base = base;
          dest_x_offset = x_offset;
          break;
        }
      }
      auto &tex = merged ? *merged : g.resolved[dest_base];
      auto fits = [&](const std::unique_ptr<HostTexture> &t) {
        return t && t->resource && t->format == rf.unorm && t->width >= w && t->height >= h &&
               t->scale4 == src->scale4;
      };
      if (!fits(tex))
      {
        std::unique_ptr<HostTexture> found;
        auto range = g.resolved_spare.equal_range(dest_base);
        size_t spares = 0;
        for (auto it = range.first; it != range.second; ++it, ++spares)
        {
          if (!found && fits(it->second))
          {
            found = std::move(it->second);
          }
        }
        std::erase_if(g.resolved_spare, [&](const auto &e) { return e.first == dest_base && !e.second; });
        if (tex && tex->resource)
        {
          if (spares >= 4)
          {
            DeferRelease(std::move(tex->resource));
            DeferRelease(std::move(tex->lowres));
          }
          else
          {
            g.resolved_spare.emplace(dest_base, std::move(tex));
          }
        }
        tex = std::move(found);
      }
      if (!tex)
      {
        tex = std::make_unique<HostTexture>();
        D3D12_RESOURCE_DESC td = {};
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        td.Width = ScaleSize(w, src->scale4);
        td.Height = ScaleSize(h, src->scale4);
        td.DepthOrArraySize = 1;
        td.MipLevels = 1;
        td.SampleDesc.Count = 1;
        td.Format = rf.resource;
        td.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
        tex->state = D3D12_RESOURCE_STATE_COPY_DEST;
        ++g.resources_created;
        tex->resource = TakeLoadingResource(td);
        if (!tex->resource && FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td, tex->state, nullptr,
                                                     IID_PPV_ARGS(&tex->resource))))
        {
          NativeLog("resolve destination creation failed (%ux%u fmt %u)\n", w, h, unsigned(rf.resource));
          g.resolved.erase(dest_base);
          return;
        }
        tex->format = rf.unorm;
        tex->snorm = rf.snorm;
        tex->swizzle = rf.swizzle;
        tex->width = w;
        tex->height = h;
        tex->scale4 = src->scale4;
      }
      tex->last_frame = g.frame_number;
      const uint64_t previous_serial = tex->serial;
      ++tex->generation;
      tex->from_depth = is_depth;
      tex->serial = ++g_resolve_serial;
      tex->small_source = SmallTarget(src->edram_pitch, src->samples);
      tex->epoch = g.write_epoch.load(std::memory_order_relaxed);
      tex->checked_epoch = 0;
      tex->guest_size = std::min(w * h * BytesPerPixel(rf.unorm), 64u << 20);
      MarkResolvePages(merged_base, tex->guest_size);
      WatchGuestRange(merged_base, tex->guest_size);

      float scale = 1.0f;
      bool src_fixed16 = !is_depth && src->fixed16;
      if (!is_depth)
      {
        scale = std::ldexp(1.0f, int(dest_info.copy_dest_exp_bias));
        // 16-bit fixed EDRAM values are stored /32 on the host (see FillSystemConstants).
        scale *= src_fixed16 ? 32.0f : 1.0f;
        if (rf.fixed16)
        {
          // 16-bit normalized destinations get the value converted to the
          // destination number format, not the -32...32 EDRAM bits: the game
          // writes HDR/8 into k_16_16_16_16 targets and its bright pass
          // multiplies the unsigned texture by 8 (and the luminance it reads
          // back drives the exposure).
          rf.rtv = dest_info.copy_dest_number == xenos::SurfaceNumberFormat::kSignedRepeatingFraction ? rf.snorm
                                                                                                       : rf.unorm;
        }
      }
      D3D12_RECT rect = {x0, y0, std::min(x1, int32_t(w)), std::min(y1, int32_t(h))};
      bool same_family = !is_depth && TypelessFormat(src->format) == TypelessFormat(rf.rtv);
      bool quantize_7e3 = !is_depth &&
                          xenos::GetStorageColorFormat(xenos::ColorRenderTargetFormat(src->edram_format)) ==
                              xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT;
      // Red and blue swapped on the way (e.g. ABGR render target -> ARGB texture).
      bool swap_red_blue = !is_depth && dest_info.copy_dest_swap;
      const bool video = video_target == src && g_video_draw.frame == g.frame_number &&
                         rect.left == 0 && rect.top == 0 && rect.right == 1280 && rect.bottom == 720 &&
                         !dest_x_offset && !dest_y_offset && scale == 1.0f && !quantize_7e3 &&
                         rf.rtv == DXGI_FORMAT_R8G8B8A8_UNORM && swap_red_blue;
      const bool video_border = video && g_video_draw.restored && g_video_draw.restored == previous_serial;
      tex->red_blue_swapped = swap_red_blue;
      // UE3 snapshots opaque HDR, then replaces it after translucency.
      // Keep the first draw in order, even across intervening writes to
      // EDRAM. Suppress its pixels only after a successful whole replacement.
      const bool full_hdr = quantize_7e3 && !dest_x_offset && !dest_y_offset &&
                            !rect.left && !rect.top && rect.right == LONG(tex->width) &&
                            rect.bottom == LONG(tex->height) && src->samples == 1 &&
                            rf.rtv == DXGI_FORMAT_R16G16B16A16_FLOAT;
      const bool speculative = full_hdr && g.resolve_draw && (!g_trace || g_trace_text_only) &&
          color_info.color_format == xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT &&
          uint32_t(rect.right * rect.bottom) > uint32_t(REXCVAR_GET(ao2_native_gpu_writeback_texels)) &&
          REXCVAR_GET(ao2_native_gpu_hdr_elision);
      // Traced frame: the resolve's GPU time goes to gpu_draws.txt like a draw's.
      uint32_t stamp_begin = g_trace ? GpuStamp(kGpuResolve) : UINT32_MAX;
      if (same_family && src->samples == 1 && scale == 1.0f && !swap_red_blue && !quantize_7e3)
      {
        // Plain copy of the bits.
        Transition(src->resource.Get(), src->state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Transition(tex->resource.Get(), tex->state, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION s = {src->resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION t = {tex->resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_RECT hrect = ScaleRect(rect, src->scale4);
        D3D12_BOX box = {UINT(hrect.left), UINT(hrect.top), 0, UINT(hrect.right), UINT(hrect.bottom), 1};
        GpuMark(kGpuResolve);
        Crumb("resolve copy", uint64_t(src->resource.Get()), uint64_t(tex->resource.Get()),
              (uint64_t(rect.right) << 32) | uint64_t(rect.left), (uint64_t(rect.bottom) << 32) | uint64_t(rect.top));
        if (RectFits(src->resource.Get(), hrect, "resolve copy source") &&
            RectFits(tex->resource.Get(), hrect, "resolve copy destination"))
        {
          g.list->CopyTextureRegion(&t, UINT(hrect.left), UINT(hrect.top), 0, &s, &box);
        }
        ++g.resolves_copied;
      }
      else if (ResolveWithShader(*src, *tex, rf.rtv,
                                 D3D12_RECT{rect.left + LONG(dest_x_offset), rect.top + LONG(dest_y_offset),
                                            rect.right + LONG(dest_x_offset), rect.bottom + LONG(dest_y_offset)},
                                 scale, copy.copy_sample_select, swap_red_blue, dest_x_offset, dest_y_offset,
                                 quantize_7e3, video_border, speculative ? tex->serial : 0))
      {
        ++g.resolves_drawn;
        if (full_hdr && g.pending_hdr.args && g.pending_hdr.serial == previous_serial)
        {
          std::memset(g.pending_hdr.args, 0, sizeof(D3D12_DRAW_ARGUMENTS));
          g.pending_hdr = {};
          ++g.hdr_cancelled;
          --g.resolves_drawn;
          Trace("    cancelled unread HDR resolve %08X\n", merged_base);
        }
        if (video)
        {
          g_video = {g_video_draw.inputs, tex->serial, merged_base};
          Trace("    video resolve %s\n", video_border ? "border" : "full");
        }
        if (g_post.scene == src && g_post.scene_frame == g.frame_number && !is_depth &&
            !copy.color_clear_enable && !copy.depth_clear_enable && !dest_x_offset && !dest_y_offset &&
            !quantize_7e3 && scale == 1.0f && src->samples == 1 && rf.rtv == DXGI_FORMAT_R8G8B8A8_UNORM &&
            src->format == rf.rtv && tex->scale4 == src->scale4 && rect.left == g_post.scene_rect.left &&
            rect.top == g_post.scene_rect.top && rect.right == g_post.scene_rect.right &&
            rect.bottom == g_post.scene_rect.bottom)
        {
          g_post.fxaa_address = merged_base;
          g_post.fxaa_serial = tex->serial;
        }
      }
      if (stamp_begin != UINT32_MAX)
      {
        uint32_t stamp_end = GpuStamp(kGpuResolve);
        if (stamp_end != UINT32_MAX)
        {
          // Listed with the draw it follows: "vs" 0xC (color) / 0xD (depth), "ps" the destination.
          g.draw_timings_slot = g.frame_index;
          g.draw_timings.push_back({g.draws, is_depth ? 0xDull : 0xCull, dest_base, stamp_begin, stamp_end,
                                    uint32_t(rect.right - rect.left) * uint32_t(rect.bottom - rect.top)});
        }
      }
      if (!is_depth && w >= 640 && h >= 360)
      {
        g.present_address = merged_base;
      }
      // Small results (luminance reductions...) may be read by the CPU.
      uint32_t guest_bpp = FormatInfo::Get(uint32_t(dest_info.copy_dest_format))->bits_per_pixel / 8;
      uint32_t area = uint32_t(rect.right - rect.left) * uint32_t(rect.bottom - rect.top);
      if (!is_depth && area <= uint32_t(REXCVAR_GET(ao2_native_gpu_writeback_texels)) &&
          guest_bpp == BytesPerTexel(rf.unorm))
      {
        // Of a scaled destination the guest gets the guest-sized copy: each
        // texel the average of its host texels, what the draws of small
        // render targets sample too. One host texel of each is the picture
        // sampled off the texel centres - the 1x1 average luminance weighed
        // towards a corner of the screen (at 2x the top left texel left out
        // the right and the bottom quarter of the screen and took the left
        // and the top one twice: the exposure followed the sky).
        bool reduced = tex->scale4 != 4 && rf.rtv == rf.unorm && tex->width * tex->height <= kWritebackReducedTexels &&
                       EnsureLowres(*tex);
        QueueWriteback(reduced ? tex->lowres.Get() : tex->resource.Get(), reduced ? tex->lowres_state : tex->state,
                       rf.unorm, reduced ? 4u : tex->scale4, uint32_t(rect.left), uint32_t(rect.top),
                       uint32_t(rect.right), uint32_t(rect.bottom), dest_base, dest_pitch.copy_dest_pitch, guest_bpp,
                       dest_info.copy_dest_endian);
      }
      if (g_trace)
      {
        char name[64];
        std::snprintf(name, sizeof(name), "%03llu_%08X_%s", (unsigned long long)g.capture_index++, dest_base,
                      is_depth ? "depth" : "color");
        CaptureTexture(tex->resource.Get(), tex->state, rf.unorm, name);
        if (!g.captures.empty())
        {
          g.captures.back().red_blue_swapped = tex->red_blue_swapped;
        }
      }
    }

    // Clears performed together with the resolve.
    D3D12_RECT rect = {x0, y0, x1, y1};
    if (copy.color_clear_enable && !is_depth)
    {
      uint32_t cv = r.v[XE_GPU_REG_RB_COLOR_CLEAR];
      float c[4] = {};
      for (uint32_t j = 0; j < 4; ++j)
      {
        c[j] = float((cv >> (j * 8)) & 0xFF) / 255.0f;
      }
      switch (color_info.color_format)
      {
      case xenos::ColorRenderTargetFormat::k_2_10_10_10:
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10:
        for (uint32_t j = 0; j < 3; ++j)
        {
          c[j] = float((cv >> (j * 10)) & 0x3FF) / 1023.0f;
        }
        c[3] = float(cv >> 30) / 3.0f;
        break;
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT:
      case xenos::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16:
        for (uint32_t j = 0; j < 3; ++j)
        {
          c[j] = xenos::Float7e3To32((cv >> (j * 10)) & 0x3FF);
        }
        c[3] = float(cv >> 30) / 3.0f;
        break;
      case xenos::ColorRenderTargetFormat::k_16_16:
      case xenos::ColorRenderTargetFormat::k_16_16_16_16:
      case xenos::ColorRenderTargetFormat::k_16_16_FLOAT:
      case xenos::ColorRenderTargetFormat::k_16_16_16_16_FLOAT:
      case xenos::ColorRenderTargetFormat::k_32_FLOAT:
      case xenos::ColorRenderTargetFormat::k_32_32_FLOAT:
        // Wide clear values span RB_COLOR_CLEAR_LO; zero is by far the most common.
        c[0] = c[1] = c[2] = c[3] = 0.0f;
        break;
      default:
        break;
      }
      Transition(src->resource.Get(), src->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      GpuMark(kGpuClear);
      Crumb("resolve color clear", uint64_t(src->resource.Get()), (uint64_t(rect.right) << 32) | uint64_t(rect.left),
            (uint64_t(rect.bottom) << 32) | uint64_t(rect.top), src->width | (uint64_t(src->height) << 32));
      D3D12_RECT host_rect = ScaleRect(rect, src->scale4);
      if (RectFits(src->resource.Get(), host_rect, "resolve color clear"))
      {
        g.list->ClearRenderTargetView(src->view, c, 1, &host_rect);
      }
      ForgetUniform(*src, 0, rect);
      uint32_t clear_format = uint32_t(KeyColorFormat(color_info.color_format));
      if (clear_format == 0 || clear_format == 2 || clear_format == 3)
      {
        static std::vector<uint32_t> inside;
        TilesInside(*src, rect, inside);
        SetUniform(*src, 0, inside, cv);
      }
    }
    if (copy.depth_clear_enable)
    {
      RenderTarget *depth = GetRenderTarget(depth_info.depth_base, uint32_t(depth_info.depth_format), true,
                                            surface.surface_pitch, surface.msaa_samples);
      if (depth)
      {
        uint32_t dv = r.v[XE_GPU_REG_RB_DEPTH_CLEAR];
        uint32_t d24 = (dv >> 8) & 0xFFFFFF;
        float z = depth_info.depth_format == xenos::DepthRenderTargetFormat::kD24FS8 ? xenos::Float20e4To32(d24)
                                                                                      : xenos::UNorm24To32(d24);
        D3D12_RECT drect = {x0, y0, std::min(x1, int32_t(depth->width)), std::min(y1, int32_t(depth->height))};
        ClaimEdram(*depth, drect);
        Transition(depth->resource.Get(), depth->state, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        GpuMark(kGpuClear);
        Crumb("resolve depth clear", uint64_t(depth->resource.Get()),
              (uint64_t(drect.right) << 32) | uint64_t(drect.left), (uint64_t(drect.bottom) << 32) | uint64_t(drect.top),
              depth->width | (uint64_t(depth->height) << 32));
        // The depth surface may be smaller than the color one (its EDRAM base
        // is further), leaving nothing - or an inverted rectangle - to clear.
        D3D12_RECT host_drect = ScaleRect(drect, depth->scale4);
        if (RectFits(depth->resource.Get(), host_drect, "resolve depth clear"))
        {
          g.list->ClearDepthStencilView(depth->view, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL,
                                        std::min(z, 1.0f), uint8_t(dv & 0xFF), 1, &host_drect);
          ForgetUniform(*depth, 0, drect);
          ForgetUniform(*depth, 1, drect);
          static std::vector<uint32_t> inside;
          TilesInside(*depth, drect, inside);
          SetUniform(*depth, 0, inside, dv & ~0xFFu);
          SetUniform(*depth, 1, inside, dv & 0xFFu);
        }
      }
    }
  }

  // ------------------------------------------------------------ Present

  void RendererSetGammaRamp(const uint32_t table[256], const uint32_t pwl[128][3], uint32_t luta_control)
  {
    if (!std::memcmp(g.gamma_ramp, table, sizeof(g.gamma_ramp)))
    {
      return;
    }
    std::memcpy(g.gamma_ramp, table, sizeof(g.gamma_ramp));
    // Log a summary: the ramp the game chose (brightness setting / display gamma).
    char line[512];
    int n = std::snprintf(line, sizeof(line), "gamma ramp (DC_LUTA_CONTROL %08X) r/g/b at", luta_control);
    for (uint32_t i : {0u, 16u, 32u, 64u, 96u, 128u, 160u, 192u, 224u, 255u})
    {
      n += std::snprintf(line + n, sizeof(line) - n, " %u:%u/%u/%u", i, (table[i] >> 20) & 0x3FF,
                         (table[i] >> 10) & 0x3FF, table[i] & 0x3FF);
    }
    NativeLog("%s | pwl[0] %08X pwl[64] %08X pwl[127] %08X\n", line, pwl[0][0], pwl[64][0], pwl[127][0]);
  }

  bool RendererOcclusionEvent(uint32_t address, bool end, uint32_t fallback_samples)
  {
    if (!g.initialized || g.failed || !g.occlusion_heap)
    {
      return false;
    }
    if (!end)
    {
      g.occlusion = {};
      g.occlusion_active = true;
      Trace("occlusion query begin\n");
      return true;
    }
    if (!g.occlusion_active)
    {
      // Begun before the renderer was ready: its draws were not counted.
      g.occlusion = {};
      g.occlusion.unknown = true;
    }
    g.occlusion_active = false;
    OcclusionQuery q = g.occlusion;
    q.address = address;
    q.fallback = fallback_samples;
    q.end_frame = g.frame_number;
    q.flushes_end = g_flush_serial.load(std::memory_order_relaxed);
    std::memcpy(q.expect, Mem()->TranslatePhysical(address), sizeof(q.expect));
    q.unknown |= q.draws != q.recorded;
    RingOcclusion(q.unknown ? "occlusion end unknown" : "occlusion end", address, q.draws, q.recorded);
    Trace("occlusion query end %08X: %u draws, %u counted%s\n", address, q.draws, q.recorded,
          q.unknown ? " (unknown)" : "");
    if (!q.count)
    {
      // Nothing for the GPU to count.
      if (q.unknown)
      {
        ++g.occlusion_unknown;
      }
      WriteOcclusionResult(address, q.unknown ? fallback_samples : 0, q.expect);
      NotifyOcclusionResults();
      return true;
    }
    // Conservative boxes always pass the visibility test. Only decide at
    // the end event: a query can cover more than one draw. Keep the real
    // counts for mixed queries, exposure, tracing and depth diagnostics.
    if (q.box_visibility && !q.unknown && !g_trace && !ao2::mp::IsVersus() &&
        REXCVAR_GET(ao2_native_gpu_immediate_boxes) && REXCVAR_GET(ao2_native_gpu_conservative_box_visibility) &&
        !REXCVAR_GET(ao2_native_gpu_occlusion_depth_snap))
    {
      WriteOcclusionResult(address, 1, q.expect);
      NotifyOcclusionResults();
      return true;
    }
    g.occlusion_ended.push_back(q);
    return true;
  }

  void RendererInvalidateOcclusionResult(uint32_t address)
  {
    const auto reused = [address](const OcclusionQuery &q) { return q.address == address; };
    std::erase_if(g.occlusion_ended, reused);
    // Wait for any in-progress write before the command processor sets the
    // markers, then remove the old result even if the new markers match its
    // saved bytes exactly.
    std::lock_guard lock(g.occlusion_mutex);
    std::erase_if(g.occlusion_pending, reused);
  }

  volatile uint32_t &OcclusionResultGeneration()
  {
    return g_occlusion_generation;
  }

  void RendererNotifyOcclusion()
  {
    NotifyOcclusionResults();
  }

  bool RendererSetResolutionScale(double scale)
  {
    if (!g_running.load(std::memory_order_relaxed))
    {
      return false;
    }
    g_requested_scale4.store(uint32_t(std::lround(std::clamp(scale, 1.0, 4.0) * 4.0)), std::memory_order_release);
    return true;
  }

  double RendererResolutionScale()
  {
    uint32_t want = g_requested_scale4.load(std::memory_order_acquire);
    return double(want ? want : g.scale4) * 0.25;
  }

  bool RendererIdle()
  {
    if (!g.initialized || g.failed)
    {
      return false;
    }
    if (!g.occlusion_ended.empty())
    {
      SubmitOpenList();
    }
    PublishOcclusion();
    std::lock_guard lock(g.occlusion_mutex);
    return !g.occlusion_pending.empty();
  }

  namespace
  {
    bool CreateOverlayPipeline()
    {
      D3D12_DESCRIPTOR_RANGE range = {};
      range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
      range.NumDescriptors = 1;
      D3D12_ROOT_PARAMETER rp[2] = {};
      // Position scale and offset to clip space.
      rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
      rp[0].Constants.Num32BitValues = 4;
      rp[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
      rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      rp[1].DescriptorTable.NumDescriptorRanges = 1;
      rp[1].DescriptorTable.pDescriptorRanges = &range;
      rp[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      D3D12_STATIC_SAMPLER_DESC ss = {};
      ss.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
      ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
      ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
      ss.MaxLOD = D3D12_FLOAT32_MAX;
      D3D12_ROOT_SIGNATURE_DESC rd = {};
      rd.NumParameters = 2;
      rd.pParameters = rp;
      rd.NumStaticSamplers = 1;
      rd.pStaticSamplers = &ss;
      rd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
      ComPtr<ID3DBlob> blob, error;
      if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error)) ||
          FAILED(g.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&g.overlay_root))))
      {
        NativeLog("overlay root signature failed\n");
        return false;
      }
      auto vs = Compile(kOverlayShader, "vs", "vs_5_1");
      auto ps = Compile(kOverlayShader, "ps", "ps_5_1");
      if (vs.empty() || ps.empty())
      {
        return false;
      }
      const D3D12_INPUT_ELEMENT_DESC layout[] = {
          {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
          {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
          {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
      };
      D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
      pd.pRootSignature = g.overlay_root.Get();
      pd.VS = {vs.data(), vs.size()};
      pd.PS = {ps.data(), ps.size()};
      auto &blend = pd.BlendState.RenderTarget[0];
      blend.BlendEnable = TRUE;
      blend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
      blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
      blend.BlendOp = D3D12_BLEND_OP_ADD;
      blend.SrcBlendAlpha = D3D12_BLEND_ONE;
      blend.DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
      blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
      blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      pd.SampleMask = UINT_MAX;
      pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      pd.RasterizerState.DepthClipEnable = TRUE;
      pd.InputLayout = {layout, UINT(std::size(layout))};
      pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      pd.NumRenderTargets = 1;
      pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
      pd.SampleDesc.Count = 1;
      if (FAILED(g.device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&g.overlay_pso))))
      {
        NativeLog("overlay pipeline failed\n");
        return false;
      }
      return true;
    }

    // The GPU copy of overlay texture `id`, uploaded in the open command list
    // on first use.
    ID3D12Resource *OverlayTexture(uint64_t id, const overlay::Texture &texture)
    {
      auto it = g.overlay_textures.find(id);
      if (it != g.overlay_textures.end())
      {
        return it->second.Get();
      }
      D3D12_HEAP_PROPERTIES hp = {};
      hp.Type = D3D12_HEAP_TYPE_DEFAULT;
      D3D12_RESOURCE_DESC rd = {};
      rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      rd.Width = texture.width;
      rd.Height = texture.height;
      rd.DepthOrArraySize = 1;
      rd.MipLevels = 1;
      rd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      rd.SampleDesc.Count = 1;
      ComPtr<ID3D12Resource> resource;
      uint32_t pitch = (texture.width * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                       ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
      void *mapped = nullptr;
      D3D12_GPU_VIRTUAL_ADDRESS source = 0;
      if (FAILED(g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                   nullptr, IID_PPV_ARGS(&resource))) ||
          !(source = Upload(nullptr, uint64_t(pitch) * texture.height, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT,
                            &mapped)))
      {
        return nullptr;
      }
      for (uint32_t y = 0; y < texture.height; ++y)
      {
        std::memcpy(static_cast<uint8_t *>(mapped) + size_t(y) * pitch,
                    texture.rgba.data() + size_t(y) * texture.width * 4, size_t(texture.width) * 4);
      }
      Frame &f = CurrentFrame();
      D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
      dst.pResource = resource.Get();
      dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      src.pResource = f.upload.Get();
      src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      src.PlacedFootprint.Offset = source - f.upload->GetGPUVirtualAddress();
      src.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, texture.width, texture.height, 1, pitch};
      g.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
      D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COPY_DEST;
      Transition(resource.Get(), state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      return g.overlay_textures.emplace(id, std::move(resource)).first->second.Get();
    }

    // Draws the latest ImGui frame (overlay.h) over back buffer `bb_index`
    // (in the render target state).
    void DrawOverlay(uint32_t bb_index)
    {
      overlay::RequestFrame();
      overlay::Visit([bb_index](const overlay::Frame &frame, const overlay::TextureMap &textures) {
        // Textures the UI destroyed.
        for (auto it = g.overlay_textures.begin(); it != g.overlay_textures.end();)
        {
          if (!textures.count(it->first))
          {
            DeferRelease(std::move(it->second));
            it = g.overlay_textures.erase(it);
          }
          else
          {
            ++it;
          }
        }
        if (frame.draws.empty() || frame.vertices.empty() || frame.indices.empty() || !(frame.width > 0.0f) ||
            !(frame.height > 0.0f) || g.overlay_failed)
        {
          return;
        }
        if (!g.overlay_pso && !CreateOverlayPipeline())
        {
          g.overlay_failed = true;
          return;
        }
        uint64_t vertex_bytes = frame.vertices.size() * sizeof(frame.vertices[0]);
        uint64_t index_bytes = frame.indices.size() * sizeof(frame.indices[0]);
        D3D12_GPU_VIRTUAL_ADDRESS vertices = Upload(frame.vertices.data(), vertex_bytes, 16);
        D3D12_GPU_VIRTUAL_ADDRESS indices = Upload(frame.indices.data(), index_bytes, 16);
        if (!vertices || !indices)
        {
          return;
        }
        float sw = float(g.swapchain_width), sh = float(g.swapchain_height);
        D3D12_VIEWPORT vp = {0.0f, 0.0f, sw, sh, 0.0f, 1.0f};
        D3D12_VERTEX_BUFFER_VIEW vbv = {vertices, UINT(vertex_bytes), UINT(sizeof(frame.vertices[0]))};
        D3D12_INDEX_BUFFER_VIEW ibv = {indices, UINT(index_bytes), DXGI_FORMAT_R16_UINT};
        float constants[4] = {2.0f / frame.width, -2.0f / frame.height, -1.0f, 1.0f};
        g.bound.valid = false;
        g.list->OMSetRenderTargets(1, &g.backbuffer_rtv[bb_index], FALSE, nullptr);
        g.list->RSSetViewports(1, &vp);
        g.list->SetGraphicsRootSignature(g.overlay_root.Get());
        g.list->SetPipelineState(g.overlay_pso.Get());
        g.list->SetGraphicsRoot32BitConstants(0, 4, constants, 0);
        g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g.list->IASetVertexBuffers(0, 1, &vbv);
        g.list->IASetIndexBuffer(&ibv);
        float sx = sw / frame.width, sy = sh / frame.height;
        std::unordered_map<uint64_t, D3D12_GPU_DESCRIPTOR_HANDLE> views;
        for (const overlay::Draw &d : frame.draws)
        {
          if (uint64_t(d.index_offset) + d.index_count > frame.indices.size())
          {
            continue;
          }
          auto view = views.find(d.texture);
          if (view == views.end())
          {
            auto texture = textures.find(d.texture);
            ID3D12Resource *resource =
                texture != textures.end() ? OverlayTexture(d.texture, *texture->second) : nullptr;
            Frame &f = CurrentFrame();
            if (!resource || f.views_used >= kViewsPerFrame)
            {
              continue;
            }
            uint32_t slot = g.frame_index * kViewsPerFrame + f.views_used++;
            D3D12_CPU_DESCRIPTOR_HANDLE cpu = g.view_heap->GetCPUDescriptorHandleForHeapStart();
            cpu.ptr += uint64_t(slot) * g.view_size;
            D3D12_GPU_DESCRIPTOR_HANDLE gpu = g.view_heap->GetGPUDescriptorHandleForHeapStart();
            gpu.ptr += uint64_t(slot) * g.view_size;
            D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
            sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Texture2D.MipLevels = 1;
            g.device->CreateShaderResourceView(resource, &sd, cpu);
            view = views.emplace(d.texture, gpu).first;
          }
          LONG left = LONG(std::clamp(std::floor(d.clip[0] * sx), 0.0f, sw));
          LONG top = LONG(std::clamp(std::floor(d.clip[1] * sy), 0.0f, sh));
          LONG right = LONG(std::clamp(std::ceil(d.clip[2] * sx), 0.0f, sw));
          LONG bottom = LONG(std::clamp(std::ceil(d.clip[3] * sy), 0.0f, sh));
          if (right <= left || bottom <= top)
          {
            continue;
          }
          D3D12_RECT sc = {left, top, right, bottom};
          g.list->RSSetScissorRects(1, &sc);
          g.list->SetGraphicsRootDescriptorTable(1, view->second);
          g.list->DrawIndexedInstanced(d.index_count, 1, d.index_offset, d.base_vertex, 0);
        }
        g.bound.valid = false;
      });
    }
  } // namespace

  enum class CampaignLoad { None, Standard, LargeShadows };
  static std::atomic<CampaignLoad> campaign_travel{CampaignLoad::None};

  void RendererPrepareCampaignTargets(bool largeShadowMaps)
  {
    campaign_travel.store(largeShadowMaps ? CampaignLoad::LargeShadows : CampaignLoad::Standard,
                          std::memory_order_relaxed);
  }

  // Common resolve and EDRAM transfer variants observed on campaign
  // loads. These use the renderer's own shaders, outside pipeline storage.
  // Preparing a PSO here never binds a target or writes guest memory.
  static bool PrepareCampaignCopies()
  {
    struct CopyPass { unsigned variant; DXGI_FORMAT format; unsigned samples; };
    // Zero samples selects the single-sample resolve destination.
    static constexpr CopyPass passes[] = {
        {0, DXGI_FORMAT_R16G16B16A16_FLOAT, 0}, {2, DXGI_FORMAT_R32_FLOAT, 0},
        {6, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 4}, {6, DXGI_FORMAT_D24_UNORM_S8_UINT, 4},
        {7, DXGI_FORMAT_D24_UNORM_S8_UINT, 1}, {0, DXGI_FORMAT_R16G16B16A16_FLOAT, 1},
        {6, DXGI_FORMAT_D32_FLOAT_S8X24_UINT, 1}, {3, DXGI_FORMAT_R16G16_SNORM, 1},
        {0, DXGI_FORMAT_R16_UNORM, 0}, {4, DXGI_FORMAT_R16G16B16A16_FLOAT, 0},
        {1, DXGI_FORMAT_R16G16B16A16_SNORM, 1}, {0, DXGI_FORMAT_R16G16B16A16_UNORM, 0},
        {4, DXGI_FORMAT_R16G16B16A16_UNORM, 0}, {0, DXGI_FORMAT_R16G16B16A16_SNORM, 1},
        {0, DXGI_FORMAT_R8G8B8A8_UNORM, 1}, {6, DXGI_FORMAT_D24_UNORM_S8_UINT, 1}};
    static size_t next = 0;
    if (next == std::size(passes))
      return false;
    const auto &pass = passes[next++];
    if (pass.samples)
      GetTransferPipeline(pass.variant, pass.format, pass.samples, 0);
    else
      GetResolvePipeline(pass.variant, pass.format);
    return true;
  }

  // Create at most one post-processing pipeline per loading frame. Only
  // consume the compiler future when ready, even in synchronous draw mode.
  static void PrepareCampaignPostPass()
  {
    static unsigned step = 0;
    if (step >= 4 || !g_post.tried ||
        (g_post.preparation.valid() &&
         g_post.preparation.wait_for(std::chrono::seconds(0)) != std::future_status::ready))
      return;
    if (!InitPostPasses())
    {
      step = 4;
      return;
    }
    const auto pass = step++;
    if (pass == 0)
    {
      if (REXCVAR_GET(ao2_antialiasing) == 2)
        GetPostPipeline(PostPass::kFxaa, DXGI_FORMAT_R8G8B8A8_UNORM);
      return;
    }
    if (REXCVAR_GET(ao2_ambient_occlusion) <= 0)
      return;
    const bool half = REXCVAR_GET(ao2_ambient_occlusion_half);
    const bool debug = REXCVAR_GET(ao2_ambient_occlusion_debug);
    if (pass == 1)
      GetPostPipeline(half ? PostPass::kOcclusionHalf : PostPass::kOcclusion,
                      half ? DXGI_FORMAT_R16G16_FLOAT : DXGI_FORMAT_R8_UNORM);
    else if (pass == 2 && half)
      GetPostPipeline(PostPass::kBlurHalf, DXGI_FORMAT_R16G16_FLOAT);
    else if (pass == 3)
      GetPostPipeline(half ? (debug ? PostPass::kUpsampleDebug : PostPass::kUpsample)
                           : (debug ? PostPass::kApplyDebug : PostPass::kApply), DXGI_FORMAT_R16G16B16A16_FLOAT);
  }

  // Allocate at most one resource per movie frame. Resolve destinations
  // are reused across maps. Streaming BC1 textures are mostly map-specific.
  static void PrepareLoadingResource(bool reset, bool large_shadows)
  {
    struct Layout { uint32_t width, height; DXGI_FORMAT format; uint32_t count; };
    static constexpr Layout layouts[] = {
        {1280, 720, DXGI_FORMAT_R16G16B16A16_FLOAT, 1},
        {1280, 720, DXGI_FORMAT_R32_FLOAT, 1},
        {1280, 720, DXGI_FORMAT_R8G8B8A8_TYPELESS, 1},
        {864, 864, DXGI_FORMAT_R32_FLOAT, 1},
        {640, 360, DXGI_FORMAT_R8G8B8A8_TYPELESS, 2},
        {640, 360, DXGI_FORMAT_R16G16B16A16_FLOAT, 1},
        {640, 360, DXGI_FORMAT_R16_TYPELESS, 1},
        {3200, 800, DXGI_FORMAT_R32_FLOAT, 1},
        {512, 512, DXGI_FORMAT_BC1_UNORM, 32},
        {256, 256, DXGI_FORMAT_BC1_UNORM, 24},
        {128, 128, DXGI_FORMAT_BC1_UNORM, 24},
        {64, 64, DXGI_FORMAT_BC1_UNORM, 24},
        {256, 512, DXGI_FORMAT_BC1_UNORM, 16},
        {1024, 1024, DXGI_FORMAT_BC1_UNORM, 12}};
    static size_t index = std::size(layouts);
    static uint32_t copies = 0;
    static bool first = true, shadows = false, started = false;
    if (reset || g.draws > 250)
    {
      for (auto &entry : loading_resources)
        DeferRelease(std::move(entry.resource));
      loading_resources.clear();
      if (reset)
      {
        index = first ? 0 : 8;
        first = false;
        started = false;
        copies = 0;
        shadows = large_shadows;
      }
      else if (started)
        index = std::size(layouts);
      return;
    }
    if (g.target_prewarm_limit4 < 9 || g.scale4 > g.target_prewarm_limit4)
      return;
    if (index == 8 && !shadows)
      ++index;
    if (index >= std::size(layouts))
      return;
    started = true;
    const auto &layout = layouts[index];
    if (++copies == layout.count)
    {
      ++index;
      copies = 0;
    }
    bool placed = layout.format == DXGI_FORMAT_BC1_UNORM;
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = placed ? layout.width : ScaleSize(layout.width, g.scale4);
    d.Height = placed ? layout.height : ScaleSize(layout.height, g.scale4);
    d.DepthOrArraySize = 1;
    d.MipLevels = placed ? uint16_t(std::bit_width(std::max(layout.width, layout.height))) : 1;
    d.SampleDesc.Count = 1;
    d.Format = layout.format;
    ComPtr<ID3D12Resource> resource;
    if (placed)
    {
      if (REXCVAR_GET(ao2_native_gpu_placed_textures))
        resource = CreatePlacedTexture(d, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    else
    {
      d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
      D3D12_HEAP_PROPERTIES hp = {D3D12_HEAP_TYPE_DEFAULT};
      g.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST,
                                        nullptr, IID_PPV_ARGS(&resource));
    }
    if (resource)
      loading_resources.push_back({d, std::move(resource)});
  }

  static void PrepareCampaignTarget()
  {
    static uint64_t previous_load = 0;
    static int shadow_targets = 0;
    if (campaign_travel.load(std::memory_order_relaxed) != CampaignLoad::None)
    {
      auto load = campaign_travel.exchange(CampaignLoad::None, std::memory_order_relaxed);
      shadow_targets = load == CampaignLoad::LargeShadows ? 2 : 0;
      PrepareLoadingResource(true, shadow_targets != 0);
      // The texture key includes the guest address. Streaming a new map
      // rarely replaces the previous entry even if its memory was reused.
      // Keep everything used since the previous travel (including shared
      // assets). Only retire older entries at a swap, after the last draw.
      if (previous_load)
      {
        g.fetch_cache.clear();
        const auto count = std::erase_if(g.textures, [](const auto &entry) {
          auto &texture = *entry.second;
          if (!texture.failed && texture.validated_frame >= previous_load)
            return false;
          if (texture.guest)
            DeferRelease(std::move(texture.guest->resource));
          DeferRelease(std::move(texture.resource));
          return true;
        });
        NativeLog("campaign travel: retired %zu textures, retained %zu\n", count, g.textures.size());
      }
      previous_load = g.frame_number;
      if (g.measure_commands)
        NativeLog("campaign load begins at frame %llu\n", (unsigned long long)previous_load);
    }
    // Guest EDRAM layouts shared by the first gameplay frames of 01_03
    // and 02_051. Use the normal cache, format mapping and resolution scale.
    // Do not bind, clear, or take ownership of any tiles here.
    struct Layout { uint32_t base, format, pitch; bool depth, msaa4; };
    static constexpr Layout layouts[] = {
        {720, 3, 1280, false, false}, {1440, 0, 880, true, false}, {1440, 0, 440, true, true},
        {1624, 0, 640, false, false}, {1624, 0, 320, true, true}, {1624, 3, 640, false, false},
        {1440, 1, 640, true, false}, {1808, 4, 640, false, false}, {1808, 0, 320, true, true},
        {1624, 5, 400, false, false}, {1624, 5, 200, false, true}, {1624, 5, 240, false, false},
        {1624, 5, 120, false, true}, {1624, 5, 80, false, false}, {1624, 5, 40, false, true}};
    static size_t next = 0;
    if (!previous_load || !REXCVAR_GET(ao2_native_gpu_prewarm_targets))
      return;
    PrepareLoadingResource(false, false);
    // Travel can be announced while the previous scene is still drawing.
    if (g.draws > 250)
      return;
    if (shadow_targets && g.scale4 <= g.target_prewarm_limit4)
    {
      bool msaa = --shadow_targets == 0;
      GetRenderTarget(0, 0, true, msaa ? 560 : 1120,
                      msaa ? xenos::MsaaSamples::k4X : xenos::MsaaSamples::k1X);
      return;
    }
    if (next == std::size(layouts))
    {
      if (g.draws <= 250 && !PrepareCampaignCopies())
        PrepareCampaignPostPass();
      return;
    }
    // Limit speculative memory use on high resolution settings and stop
    // when the game has already started drawing the level.
    if (g.scale4 > g.target_prewarm_limit4 || g.draws > 250)
    {
      next = std::size(layouts);
      return;
    }
    const auto &layout = layouts[next++];
    GetRenderTarget(layout.base, layout.format, layout.depth, layout.pitch,
                    layout.msaa4 ? xenos::MsaaSamples::k4X : xenos::MsaaSamples::k1X);
  }

  void RendererSwap(uint32_t frontbuffer, uint32_t width, uint32_t height, uint64_t idle_ns)
  {
    if (!Ready())
    {
      return;
    }
    BeginFrameIfNeeded();

    PrepareCampaignTarget();
    static int scope_samples = 0;
    if (ao2::camera::ScopeTraceActive() && scope_samples < REXCVAR_GET(ao2_scope_trace_frames))
    {
      static FILE *trace = ao2::OpenLogFile("scope_present.log");
      if (trace)
      {
        LARGE_INTEGER ticks, frequency;
        QueryPerformanceCounter(&ticks);
        QueryPerformanceFrequency(&frequency);
        std::fprintf(trace, "%.3f submit=%llu front=%08X view=%ux%u draws=%llu skipped=%llu pending=%llu\n",
                     1000.0 * double(ticks.QuadPart) / double(frequency.QuadPart),
                     static_cast<unsigned long long>(g.frame_number), frontbuffer, ao2::aspect::GuestWidth(),
                     ao2::aspect::GuestHeight(), static_cast<unsigned long long>(g.draws),
                     static_cast<unsigned long long>(g.draws_skipped), static_cast<unsigned long long>(g.draws_pending));
        if (++scope_samples % 30 == 0)
        {
          std::fflush(trace);
        }
      }
    }

    // The frontbuffer is the destination of the frame's last resolve.
    HostTexture *source = nullptr;
    auto it = g.resolved.find(frontbuffer & 0x1FFFFFFF);
    if (it == g.resolved.end() || !it->second)
    {
      it = g.resolved.find(g.present_address);
      if (!g.frontbuffer_miss_logged)
      {
        g.frontbuffer_miss_logged = true;
        NativeLog("frontbuffer %08X (%ux%u) not resolved, presenting %08X\n", frontbuffer, width, height,
                  g.present_address);
      }
    }
    if (it != g.resolved.end() && it->second)
    {
      source = it->second.get();
    }

    // The live aspect ratio (aspect_ratio.cpp): the game draws the top left
    // GuestWidth x GuestHeight of a 1280x720 back buffer.
    width = std::min(width, ao2::aspect::GuestWidth());
    height = std::min(height, ao2::aspect::GuestHeight());

    // The previous frame's present (present thread) must be issued before the
    // back buffer index is read or the swap chain resized.
    const auto wait_start = std::chrono::steady_clock::now();
    HRESULT present_hr = g_presenter.Wait();
    const double present_wait_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wait_start).count();
    if (FAILED(present_hr) && present_hr != DXGI_ERROR_WAS_STILL_DRAWING)
    {
      NativeLog("Present failed (0x%08X)\n", unsigned(present_hr));
    }
    bool present = EnsureSwapChain();
    if (present)
    {
      uint32_t bb_index = g.swapchain->GetCurrentBackBufferIndex();
      ID3D12Resource *bb = g.backbuffers[bb_index].Get();
      D3D12_RESOURCE_STATES bb_state = D3D12_RESOURCE_STATE_PRESENT;
      Transition(bb, bb_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      float black[4] = {0.0f, 0.0f, 0.0f, 1.0f};
      GpuMark(kGpuPresent);
      // Letterbox the guest frame into the window keeping its aspect ratio;
      // the bars are cleared (no clear when the frame covers the window).
      float sw = float(g.swapchain_width), sh = float(g.swapchain_height);
      float fit = width && height ? std::min(sw / float(width), sh / float(height)) : 0.0f;
      float vw = std::floor(float(width) * fit), vh = std::floor(float(height) * fit);
      if (!source || vw < sw || vh < sh)
      {
        g.list->ClearRenderTargetView(g.backbuffer_rtv[bb_index], black, 0, nullptr);
      }
      if (source && width && height)
      {
        Transition(source->resource.Get(), source->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        Frame &f = CurrentFrame();
        uint32_t slot = g.frame_index * kViewsPerFrame + std::min(f.views_used++, kViewsPerFrame - 1);
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = g.view_heap->GetCPUDescriptorHandleForHeapStart();
        cpu.ptr += uint64_t(slot) * g.view_size;
        D3D12_GPU_DESCRIPTOR_HANDLE gpu = g.view_heap->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr += uint64_t(slot) * g.view_size;
        D3D12_SHADER_RESOURCE_VIEW_DESC sd = {};
        sd.Format = source->format;
        sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sd.Texture2D.MipLevels = 1;
        g.device->CreateShaderResourceView(source->resource.Get(), &sd, cpu);

        D3D12_VIEWPORT vp = {std::floor((sw - vw) * 0.5f), std::floor((sh - vh) * 0.5f), vw, vh, 0, 1};
        D3D12_RECT sc = {0, 0, LONG(g.swapchain_width), LONG(g.swapchain_height)};
        // uv scale (the part of the host texture the frame takes), red/blue swap.
        float host_scale = float(source->scale4) * 0.25f;
        // Then the picture settings (ao2_brightness... ao2_sharpen) and the
        // size of a source pixel for the sharpening.
        float src_w = float(ScaleSize(source->width, source->scale4));
        float src_h = float(ScaleSize(source->height, source->scale4));
        float blit_constants[10] = {
            std::min(float(width) * host_scale / src_w, 1.0f),
            std::min(float(height) * host_scale / src_h, 1.0f),
            0.0f,
            float(1.0 / std::clamp(REXCVAR_GET(ao2_brightness), 0.5, 2.0)),
            float(std::clamp(REXCVAR_GET(ao2_contrast), 0.5, 1.5)),
            float(std::clamp(REXCVAR_GET(ao2_saturation), 0.0, 2.0)),
            float(std::clamp(REXCVAR_GET(ao2_sharpen), 0.0, 1.0)),
            0.0f,
            1.0f / src_w,
            1.0f / src_h};
        if (ao2::camera::ScopeTraceActive() && scope_samples % 30 == 1)
        {
          NativeLog("scope present frame %llu source=%gx%g uv=%g,%g window=%ux%u viewport=%g,%g %gx%g DoF=%d AA=%d\n",
                    (unsigned long long)g.frame_number, src_w, src_h, blit_constants[0], blit_constants[1],
                    g.swapchain_width, g.swapchain_height, vp.TopLeftX, vp.TopLeftY, vw, vh,
                    int(REXCVAR_GET(ao2_depth_of_field)), int(REXCVAR_GET(ao2_antialiasing)));
        }
        uint32_t swap_flag = source->red_blue_swapped ? 1u : 0u;
        std::memcpy(&blit_constants[2], &swap_flag, 4);
        g.bound.valid = false;
        g.list->OMSetRenderTargets(1, &g.backbuffer_rtv[bb_index], FALSE, nullptr);
        g.list->RSSetViewports(1, &vp);
        g.list->RSSetScissorRects(1, &sc);
        g.list->SetGraphicsRootSignature(g.blit_root.Get());
        g.list->SetPipelineState(g.blit_pso.Get());
        g.list->SetGraphicsRootDescriptorTable(0, gpu);
        g.list->SetGraphicsRoot32BitConstants(1, 10, blit_constants, 0);
        std::memcpy(f.upload_mapped, g.gamma_ramp, sizeof(g.gamma_ramp));
        g.list->SetGraphicsRootShaderResourceView(2, f.upload->GetGPUVirtualAddress());
        g.list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g.list->DrawInstanced(3, 1, 0, 0);
      }
      if (g_trace)
      {
        // What the window shows (letterboxed, display gamma ramp applied).
        char name[64];
        std::snprintf(name, sizeof(name), "%03llu_presented", (unsigned long long)g.capture_index++);
        CaptureTexture(bb, bb_state, DXGI_FORMAT_R8G8B8A8_UNORM, name);
      }
      // The ImGui overlay is not in the traced frame.
      Transition(bb, bb_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
      if (g_ring_frame)
      {
        StampFrameNumber(g.backbuffer_rtv[bb_index]);
      }
      DrawOverlay(bb_index);
      if (ao2::mp::IsVersus() && g_trace)
        CaptureTexture(bb, bb_state, DXGI_FORMAT_R8G8B8A8_UNORM, "mp_overlay");
      Transition(bb, bb_state, D3D12_RESOURCE_STATE_PRESENT);
    }
    if (CloseList())
    {
      ID3D12CommandList *lists[] = {g.list.Get()};
      g.queue->ExecuteCommandLists(1, lists);
    }
    g.list_open = false;
    g.draws_since_submit = 0;
    FlushDebugMessages();
    if (present)
    {
      auto present_start = std::chrono::steady_clock::now();
      g_presenter.Submit(g.swapchain.Get(), g.tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
      // Frames the GPU thread spent long on shaders, pipelines or uploads.
      uint64_t stall = g.frame_pso_ns + g.frame_shader_ns + g.frame_upload_ns;
      double interval = g.last_present.time_since_epoch().count()
                            ? std::chrono::duration<double, std::milli>(present_start - g.last_present).count()
                            : 0.0;
      // Separate file keeps the seven-column interval log compatible.
      // Draw/resolve times include nested uploads, waits and PSO work.
      if (g.measure_commands)
      {
        if (g.frame_draw_ticks * NsPerTsc() > 30000000)
        {
          char phases[384] = {};
          size_t n = 0;
          for (int i = 0; i < 10; ++i)
            n += std::snprintf(phases + n, sizeof(phases) - n, " %s %.2f", kPhaseNames[i],
                               g.frame_phase_tsc[i] * NsPerTsc() / 1e6);
          NativeLog("long draw frame %llu ms:%s\n", (unsigned long long)g.frame_number, phases);
        }
        std::fill_n(g.frame_phase_tsc, 10, 0);
        static FILE *commands = ao2::OpenLogFile("native_commands.csv");
        if (commands)
        {
          static bool header = false;
          if (!std::exchange(header, true))
            std::fputs("frame,draw_ms,resolve_ms,draws,pending,skipped,mid_frame_psos,rt_ms,internal_pso_ms\n", commands);
          std::fprintf(commands, "%llu,%.4f,%.4f,%llu,%llu,%llu,%u,%.4f,%.4f\n",
                       (unsigned long long)g.frame_number, g.frame_draw_ticks * NsPerTsc() / 1e6,
                       g.frame_resolve_ticks * NsPerTsc() / 1e6, (unsigned long long)g.draws,
                       (unsigned long long)g.draws_pending, (unsigned long long)g.draws_skipped,
                       g.frame_adopted, g.frame_rt_ns / 1e6, g.frame_internal_pso_ns / 1e6);
          if (g.frame_number % 120 == 0)
            std::fflush(commands);
        }
      }
      g.frame_draw_ticks = g.frame_resolve_ticks = g.frame_adopted = 0;
      if (g.track_pending && g.frame_number % 120 == 0)
      {
        if (FILE *log = PendingDrawLog())
          std::fflush(log);
      }
      g.track_pending = REXCVAR_GET(ao2_native_gpu_pending_log);
      g.measure_commands = REXCVAR_GET(ao2_native_gpu_frame_log);
      if (REXCVAR_GET(ao2_native_gpu_frame_log) && interval > 0.0)
      {
        static FILE *frames = ao2::OpenLogFile("native_frames.csv");
        if (frames)
        {
          std::fprintf(frames, "%llu,%.4f,%.4f,%.4f,%.4f,%.4f,%d\n",
                       (unsigned long long)g.frame_number, interval, idle_ns / 1e6, present_wait_ms,
                       g.frame_fence_ns / 1e6, stall / 1e6, int(g.prewarm_logged));
          if (g.frame_number % 120 == 0)
            std::fflush(frames);
        }
      }
      if (stall > 8000000 || interval > 50.0)
      {
        NativeLog("hitch: frame %llu interval %.1f ms | shaders %.1f ms (%u slow) pso %.1f ms (%u new, %u queued) uploads %.1f ms"
                  " (%u textures, %.1f MB: convert %.1f ms, ring full %u x %.1f ms) create %.1f ms"
                  " | gpu fence wait %.1f ms, gpu frame up to %.1f ms | command idle %.1f ms, present wait %.1f ms | sampler switches %u fallbacks %u | RT create %.1f ms internal PSO %.1f ms\n",
                  (unsigned long long)g.frame_number, interval, g.frame_shader_ns / 1e6, g.frame_shader_slow,
                  g.frame_pso_ns / 1e6, g.frame_pso_new, g.frame_pso_queued, g.frame_upload_ns / 1e6,
                  g.frame_uploads, g.frame_upload_bytes / 1048576.0, g.frame_convert_ns / 1e6, g.frame_ring_waits,
                  g.frame_ring_wait_ns / 1e6, g.frame_create_ns / 1e6, g.frame_fence_ns / 1e6, g.frame_gpu_max_ms, idle_ns / 1e6, present_wait_ms,
                  g.sampler_switches, g.sampler_fallbacks, g.frame_rt_ns / 1e6, g.frame_internal_pso_ns / 1e6);
      }
      g.frame_convert_ns = g.frame_ring_wait_ns = g.frame_create_ns = 0;
      g.frame_uploads = g.frame_ring_waits = 0;
      g.frame_upload_bytes = 0;
      g.last_present = present_start;
      g.frame_pso_ns = g.frame_shader_ns = g.frame_upload_ns = 0;
      g.frame_pso_new = g.frame_shader_slow = g.frame_pso_queued = 0;
      g.frame_fence_ns = g.frame_rt_ns = g.frame_internal_pso_ns = 0;
      g.frame_gpu_max_ms = 0;
    }
    HRESULT removed = g.device->GetDeviceRemovedReason();
    if (FAILED(removed))
    {
      NativeLog("DEVICE REMOVED (0x%08X) after native frame %llu\n", unsigned(removed),
                (unsigned long long)g.frame_number);
      g.failed = true;
      return;
    }
    CurrentFrame().fence_value = ++g.fence_value;
    g.queue->Signal(g.fence.Get(), g.fence_value);
    g.frame_index = (g.frame_index + 1) % kFrameCount;
    if (ao2::mp::IsVersus()) mp_ui::EndFrame();
    ++g.frame_number;
    g_running.store(true, std::memory_order_relaxed);
    ApplyRequestedScale();
    ao2::prompts::Tick();
    WriteCaptures();
    UpdateTraceFrame();
    auto now = std::chrono::steady_clock::now();
    if (now - g.last_stats >= std::chrono::seconds(2))
    {
      double seconds = std::chrono::duration<double>(now - g.last_stats).count();
      g.last_stats = now;
      NativeLog("  %.1f fps | ms/s: pso %.0f (%llu new) tex check %.0f tex upload %.0f | resources created %llu"
                " | texture heaps %llu MB, %zu placed, blocks reused %llu, given up %llu\n",
                double(g.frame_number - g.stats_frame) / seconds, g.time_pso_ns / 1e6 / seconds,
                (unsigned long long)g.pso_created, g.time_hash_ns / 1e6 / seconds,
                g.time_upload_ns / 1e6 / seconds, (unsigned long long)g.resources_created,
                (unsigned long long)(g_texture_heaps.heap_bytes >> 20), g_texture_heaps.placed.size(),
                (unsigned long long)g_texture_heaps.blocks_reused, (unsigned long long)g_texture_heaps.blocks_lost);
      g.resources_created = 0;
      char phases[256];
      int n = 0;
      for (uint32_t i = 0; i < 10; ++i)
      {
        n += std::snprintf(phases + n, sizeof(phases) - n, " %s %.0f", kPhaseNames[i],
                           double(g.phase_tsc[i] * kPhaseSampling) * NsPerTsc() / 1e6 / seconds);
        g.phase_tsc[i] = 0;
      }
      NativeLog("  draw phases ms/s:%s | gpu fence wait %.0f present %.0f\n", phases,
                g.time_fence_ns / 1e6 / seconds, g.time_present_ns / 1e6 / seconds);
      if (g.timestamp_frequency)
      {
        // GPU time per frame by category.
        double frames = std::max<double>(double(g.frame_number - g.stats_frame), 1.0);
        double total = 0.0;
        n = 0;
        for (uint32_t i = 0; i < kGpuCategoryCount; ++i)
        {
          double ms = double(g.gpu_ticks[i]) * 1000.0 / double(g.timestamp_frequency) / frames;
          total += ms;
          n += std::snprintf(phases + n, sizeof(phases) - n, " %s %.2f", kGpuCategoryNames[i], ms);
          g.gpu_ticks[i] = 0;
        }
        NativeLog("  gpu ms/frame:%s | total %.2f\n", phases, total);
      }
      g.time_fence_ns = g.time_present_ns = 0;
      g.stats_frame = g.frame_number;
      g.time_pso_ns = g.time_hash_ns = g.time_upload_ns = 0;
      g.pso_created = 0;
      NativeLog("  unread HDR resolves cancelled %llu/%llu\n",
                (unsigned long long)g.hdr_cancelled, (unsigned long long)g.hdr_candidates);
      g.hdr_candidates = g.hdr_cancelled = 0;
      NativeLog("native frame %llu: draws=%llu skipped=%llu pending=%llu pipelines=%zu rts=%zu resolved=%zu "
                "front=%08X present=%08X vertex_upload=%.1fMB textures=%zu binds tex/resolved/null="
                "%llu/%llu/%llu uploads=%llu (%.1fMB) flushes=%llu sampler switches=%u fallbacks=%u resolves copy/draw=%llu/%llu guest-res copies=%llu transfers=%llu (skipped %llu, cleared %llu, mirrored tile parts %llu) writebacks=%llu\n",
                (unsigned long long)g.frame_number, (unsigned long long)g.draws,
                (unsigned long long)g.draws_skipped, (unsigned long long)g.draws_pending, g.pipelines.size(), g.render_targets.size(),
                g.resolved.size(), frontbuffer, g.present_address, double(g.mirror_bytes) / 1048576.0,
                g.textures.size(), (unsigned long long)g.texture_binds, (unsigned long long)g.resolved_binds,
                (unsigned long long)g.null_binds, (unsigned long long)g.texture_uploads,
                double(g.texture_upload_bytes) / 1048576.0, (unsigned long long)g.flushes,
                g.sampler_switches, g.sampler_fallbacks,
                (unsigned long long)g.resolves_copied, (unsigned long long)g.resolves_drawn,
                (unsigned long long)g.lowres_copies,
                (unsigned long long)g.transfers, (unsigned long long)g.transfers_skipped,
                (unsigned long long)g.transfers_cleared, (unsigned long long)g.transfers_mirrored,
                (unsigned long long)g.writebacks);
      NativeLog("  occlusion queries: %llu (%llu visible, %llu unknown, %llu stale), mid-frame submits %llu (early %llu, %llu of them for an idle GPU) | "
                "stale write-back texels %llu | resolve pages "
                "spared from block invalidation %llu, resolved textures dropped %llu\n",
                (unsigned long long)g.occlusion_queries.load(), (unsigned long long)g.occlusion_visible.load(),
                (unsigned long long)g.occlusion_unknown.load(), (unsigned long long)g.occlusion_stale.exchange(0),
                (unsigned long long)g.occlusion_submits,
                (unsigned long long)g.early_submits, (unsigned long long)g.early_submits_idle,
                (unsigned long long)g.writeback_stale.exchange(0),
                (unsigned long long)g.resolve_pages_spared.exchange(0), (unsigned long long)g.resolved_dropped);
      g.occlusion_queries = g.occlusion_visible = g.occlusion_unknown = 0;
      g.occlusion_submits = g.early_submits = g.early_submits_idle = 0;
    }
    g.draws = g.draws_skipped = g.draws_pending = 0;
    g.mirror_bytes = 0;
    g.texture_binds = g.resolved_binds = g.null_binds = 0;
    g.texture_uploads = g.texture_upload_bytes = 0;
    g.resolves_copied = g.resolves_drawn = g.lowres_copies = 0;
    g.transfers = 0;
    g.transfers_skipped = 0;
    g.transfers_cleared = 0;
    g.transfers_mirrored = 0;
    g.writebacks = 0;
  }

  void FitWindowToMonitor(void *native_window_handle)
  {
    HWND hwnd = static_cast<HWND>(native_window_handle);
    if (!hwnd || IsZoomed(hwnd))
    {
      return;
    }
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi))
    {
      return;
    }
    RECT wr = {}, cr = {};
    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    if (EqualRect(&wr, &mi.rcMonitor))
    {
      return; // borderless fullscreen
    }
    const RECT &work = mi.rcWork;
    LONG border_w = (wr.right - wr.left) - (cr.right - cr.left);
    LONG border_h = (wr.bottom - wr.top) - (cr.bottom - cr.top);
    LONG work_w = work.right - work.left, work_h = work.bottom - work.top;
    if (wr.right - wr.left <= work_w && wr.bottom - wr.top <= work_h)
    {
      return;
    }
    // Largest client area of the same aspect (ao2_aspect_ratio "auto" follows it) within 90% of the work area.
    double cw = cr.right > 0 && cr.bottom > 0 ? double(cr.right) : 16.0;
    double ch = cr.right > 0 && cr.bottom > 0 ? double(cr.bottom) : 9.0;
    double unit = std::min(double(work_w - border_w) * 0.9 / cw, double(work_h - border_h) * 0.9 / ch);
    LONG w = LONG(unit * cw) + border_w, h = LONG(unit * ch) + border_h;
    SetWindowPos(hwnd, nullptr, work.left + (work_w - w) / 2, work.top + (work_h - h) / 2, w, h,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    NativeLog("window %ldx%ld does not fit the %ldx%ld work area: resized to %ldx%ld\n", wr.right - wr.left,
              wr.bottom - wr.top, work_w, work_h, w, h);
  }
} // namespace ao2::gpu
