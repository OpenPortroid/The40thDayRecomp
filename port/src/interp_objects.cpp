// interp_objects.cpp - Moving objects drawn between simulation steps (the
// first game's port's approach).
//
// With ao2_decouple (decouple.cpp) the world changes only on simulation
// steps and the camera is drawn between the last two of them
// (interp_camera.cpp). Objects are placed the same way, so that what moves
// with the camera (the player's character, the partner, vehicles) does not
// shake against it.
//
// The rendering thread gets an object's place only through the
// UpdateTransform render command (vtable 0x820CA870). Its Execute
// sub_8283DAE0 calls sub_82862128 (r3 = command +16: +0 FPrimitiveSceneInfo,
// +16 LocalToWorld, +148 bounds, +176 determinant), which calls the proxy's
// SetTransform sub_8281FBE8: the proxy ([info +8]) keeps LocalToWorld at +32
// and the determinant at +96, then its OnTransformChanged (vtable +72) runs.
//
// A skinned mesh's pose comes from FSkeletalMeshObjectGPUSkin's
// UpdateDynamicData_RenderThread sub_82ABC4C8 (vtable 0x8211C300 +48;
// r3 = mesh object, r4 = the step's new dynamic data, kept at mesh +60).
// The data holds the bone matrices (ReferenceToLocal: TArray of 4x4 at
// data +4, count +8). They reach the vertex factories later: the function
// only sets mesh +12, and the draw copies them (vtable +20, sub_82ABC0E0)
// when it finds that set. So a pose is placed between two steps' in the
// data, with mesh +12 set again, and the draw copies that.
//
// A frame's scene is drawn on the rendering thread by a command that
// BeginRenderingViewFamily sub_8285EA90 (game thread) enqueues, one per view
// family: Execute -> sub_8285E8D8 (r3 = FSceneRenderer) or sub_8285E878
// (r3 = the command; also called directly without a rendering thread).
// Render commands run in order, so a host queue next to them carries each
// draw's step and alpha (decouple Alpha) from the game thread to the
// rendering thread: before the scene is drawn, every object that moved on
// that step gets its matrix and pose placed between the two steps'
// (componentwise - one step is a small move), after it the step's own.
//
// An object's last place is checked before anything is written (the proxy
// may have been deleted since), jumps are not interpolated, and bounds are
// left alone (culling uses the step's place).
//
// A freed object still holds its last place until the memory is reused, so
// that check alone could let render-only frames write into freed blocks and
// break the allocator's free lists (it did in the first game). GMalloc's
// Free and Realloc are watched: an object whose proxy, scene info, mesh
// object, dynamic data or bone array is freed or moved is forgotten before
// anything is written again.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "decouple.h"
#include "log_files.h"

REXCVAR_DEFINE_BOOL(ao2_interp_objects, true, "Gameplay",
                    "With ao2_decouple: draw moving objects and character poses between simulation steps (with the "
                    "camera)");
REXCVAR_DEFINE_BOOL(ao2_interp_objects_debug, false, "Debug",
                    "Log object interpolation statistics once a second to interp_objects.log");

namespace
{
  constexpr uint32_t kProxyMatrix = 32; // LocalToWorld
  constexpr uint32_t kProxyDet = 96;
  constexpr uint32_t kProxyOnTransformChanged = 72; // vtable offset
  constexpr uint32_t kInfoProxy = 8;
  constexpr int kFloats = 16;
  constexpr uint32_t kMeshBonesDirty = 12; // the draw copies the bones when set
  constexpr uint32_t kMeshData = 60;
  constexpr uint32_t kDataBones = 4; // TArray<FMatrix>: data, count
  constexpr int32_t kMaxBones = 512;
  // Farther than this between two updates: a jump, not a move.
  constexpr float kMaxMove = 1500.0f; // world units
  // Updates further apart than this many steps are not one movement.
  constexpr uint32_t kMaxGap = 4;

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::bit_cast<float>(std::byteswap(v));
  }
  void StoreF32(uint8_t *base, uint32_t addr, float f)
  {
    uint32_t v = std::byteswap(std::bit_cast<uint32_t>(f));
    std::memcpy(base + addr, &v, 4);
  }
  uint32_t LoadU32(const uint8_t *base, uint32_t addr)
  {
    uint32_t v;
    std::memcpy(&v, base + addr, 4);
    return std::byteswap(v);
  }
  void StoreU32(uint8_t *base, uint32_t addr, uint32_t value)
  {
    uint32_t v = std::byteswap(value);
    std::memcpy(base + addr, &v, 4);
  }

  {
    for (size_t i = 0; i < count; i++)
    {
    }
  }
  {
    for (size_t i = 0; i < count; i++)
    {
    }
  }
  {
  }

  struct Place
  {
    float m[kFloats];
    float det;

    void Read(const uint8_t *base, uint32_t proxy)
    {
      det = LoadF32(base, proxy + kProxyDet);
    }
    void Write(uint8_t *base, uint32_t proxy) const
    {
      StoreF32(base, proxy + kProxyDet, det);
    }
    bool Is(const uint8_t *base, uint32_t proxy) const
    {
    }
    float Distance(const Place &o) const
    {
      float dx = m[12] - o.m[12], dy = m[13] - o.m[13], dz = m[14] - o.m[14];
      return std::sqrt(dx * dx + dy * dy + dz * dz);
    }
  };

  // Rendering-thread state.
  struct Track
  {
    uint32_t info = 0;
    uint32_t step = 0; // the step cur was set on
    uint32_t gap = 1;  // steps from prev to cur
    bool has_prev = false;
    Place prev, cur;
    Place drawn; // the in-between place written for the scene being drawn
  };
  std::unordered_map<uint32_t, Track> g_tracks; // by proxy
  uint32_t g_rt_step = 0;                       // step of the last scene drawn
  std::vector<uint32_t> g_written;              // proxies holding an in-between place now

  // A GPU-skinned mesh object's bone matrices (4x4, 16 floats each) in its
  // dynamic data, on the last two steps.
  struct Skin
  {
    uint32_t step = 0;
    uint32_t gap = 1;
    bool has_prev = false;
    uint32_t data = 0, bones = 0;
    int32_t count = 0;
    std::vector<float> prev, cur;
  };
  std::unordered_map<uint32_t, Skin> g_skins; // by mesh object
  std::vector<uint32_t> g_written_skins;

  // The tracks and skins above (rendering thread) and the guest allocations
  // they point at, against GMalloc's Free / Realloc on any thread.
  std::recursive_mutex g_mem;
  std::unordered_set<uint32_t> g_watched; // allocations the entries use
  std::unordered_set<uint32_t> g_freed;   // of those, freed or moved since

  // GMalloc's Free / Realloc run thousands of times a frame on every thread;
  // taking g_mem on each one would cost a lot of frame time. A bit per hash
  // of each watched address lets the frees of other blocks (nearly all)
  // return without the lock. Two filters: each new step's set is built into
  // the idle one and then published, so a still-watched address never reads
  // as clear.
  constexpr uint32_t kFilterBits = 18;
  constexpr uint32_t kFilterWords = (1u << kFilterBits) / 64;
  std::atomic<uint64_t> g_filter[2][kFilterWords];
  std::atomic<uint32_t> g_filter_active{0};

  uint32_t FilterBit(uint32_t address)
  {
    return (address * 0x9E3779B1u) >> (32 - kFilterBits);
  }
  void FilterSet(uint32_t filter, uint32_t address)
  {
    uint32_t bit = FilterBit(address);
    g_filter[filter][bit / 64].fetch_or(uint64_t(1) << (bit % 64), std::memory_order_seq_cst);
  }
  bool FilterHas(uint32_t address)
  {
    uint32_t bit = FilterBit(address);
    uint32_t filter = g_filter_active.load(std::memory_order_seq_cst);
    return (g_filter[filter][bit / 64].load(std::memory_order_seq_cst) >> (bit % 64)) & 1;
  }

  // Called with g_mem held.
  void Watch(uint32_t address)
  {
    g_watched.insert(address);
    FilterSet(g_filter_active.load(std::memory_order_relaxed), address);
  }

  // Called with g_mem held: drops the entries that use freed memory.
  void Forget()
  {
    if (g_freed.empty())
    {
      return;
    }
    auto freed = [](uint32_t a) { return g_freed.contains(a); };
    std::erase_if(g_tracks, [&](const auto &kv) { return freed(kv.first) || freed(kv.second.info); });
    std::erase_if(g_skins, [&](const auto &kv) {
      return freed(kv.first) || freed(kv.second.data) || freed(kv.second.bones);
    });
    std::erase_if(g_written, [&](uint32_t proxy) { return !g_tracks.contains(proxy); });
    std::erase_if(g_written_skins, [&](uint32_t mesh) { return !g_skins.contains(mesh); });
    for (uint32_t a : g_freed)
    {
      g_watched.erase(a);
    }
    g_freed.clear();
  }

  // GMalloc is about to free or move the block at address.
  void NoteFreed(uint32_t address)
  {
    if (!address || !FilterHas(address))
    {
      return;
    }
    std::lock_guard lock(g_mem);
    if (g_watched.contains(address))
    {
      g_freed.insert(address);
    }
  }

  // Game thread -> rendering thread, one per enqueued scene draw.
  struct Draw
  {
    uint32_t step;
    float alpha; // < 0: no interpolation
  };
  std::mutex g_queue_mutex;
  std::deque<Draw> g_queue;

  struct Stats
  {
    double window_start = 0;
    uint32_t draws = 0, empty_queue = 0, dropped = 0, updates = 0, same_step = 0, jumps = 0, placed = 0, stale = 0,
  } g_stats;

  void Log(const char *fmt, ...)
  {
    static FILE *f = ao2::OpenLogFile("interp_objects.log");
    if (!f)
    {
      return;
    }
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fflush(f);
  }

  double NowMs()
  {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000.0 / double(f.QuadPart);
  }

  void Report()
  {
    if (!REXCVAR_GET(ao2_interp_objects_debug))
    {
      return;
    }
    double now = NowMs();
    if (g_stats.window_start == 0)
    {
      g_stats.window_start = now;
    }
    if (now - g_stats.window_start < 1000.0)
    {
      return;
    }
    Log("draws %u (no entry %u, dropped %u) | updates %u (same step %u, jumps %u) | placed %u (%.1f/draw), stale %u | "
        g_stats.draws, g_stats.empty_queue, g_stats.dropped, g_stats.updates, g_stats.same_step, g_stats.jumps,
        g_stats.placed, g_stats.draws ? double(g_stats.placed) / g_stats.draws : 0.0, g_stats.stale,
        g_stats.max_tracks, g_stats.skin_updates, g_stats.skins_posed,
    g_stats = Stats{};
    g_stats.window_start = now;
  }

  void OnTransformChanged(PPCContext &ctx, uint8_t *base, uint32_t proxy)
  {
    uint32_t fn = LoadU32(base, LoadU32(base, proxy) + kProxyOnTransformChanged);
    PPCContext saved = ctx;
    ctx.r3.u64 = proxy;
    rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
    ctx = saved;
  }

  // A skin's bones are still the ones it recorded on its step.
  bool SkinCurrent(const uint8_t *base, uint32_t mesh, const Skin &s)
  {
    return LoadU32(base, mesh + kMeshData) == s.data && LoadU32(base, s.data + kDataBones) == s.bones &&
           int32_t(LoadU32(base, s.data + kDataBones + 4)) == s.count &&
  }

  // Puts back the step's own place of the objects drawn in between - only
  // where memory still holds what was written: anything else there now is
  // not ours to overwrite.
  void PutBack(PPCContext &ctx, uint8_t *base)
  {
    std::lock_guard lock(g_mem);
    Forget();
    for (uint32_t mesh : g_written_skins)
    {
      auto it = g_skins.find(mesh);
      if (it == g_skins.end())
      {
        continue;
      }
      const Skin &s = it->second;
      if (LoadU32(base, mesh + kMeshData) != s.data || LoadU32(base, s.data + kDataBones) != s.bones ||
      {
        continue;
      }
      StoreU32(base, mesh + kMeshBonesDirty, 1);
    }
    g_written_skins.clear();
    for (uint32_t proxy : g_written)
    {
      auto it = g_tracks.find(proxy);
      if (it == g_tracks.end() || LoadU32(base, it->second.info + kInfoProxy) != proxy ||
          !it->second.drawn.Is(base, proxy))
      {
        continue;
      }
      it->second.cur.Write(base, proxy);
      OnTransformChanged(ctx, base, proxy);
    }
    g_written.clear();
  }

  // Before a scene draw on the rendering thread.
  void BeforeScene(PPCContext &ctx, uint8_t *base)
  {
    Draw d{0, -1.0f};
    {
      std::lock_guard lock(g_queue_mutex);
      // More than a couple waiting: some enqueue did not happen; keep the latest.
      while (g_queue.size() > 2)
      {
        g_queue.pop_front();
        g_stats.dropped++;
      }
      if (!g_queue.empty())
      {
        d = g_queue.front();
        g_queue.pop_front();
      }
      else
      {
        g_stats.empty_queue++;
      }
    }
    std::lock_guard lock(g_mem);
    Forget();
    g_stats.draws++;
    g_stats.max_tracks = std::max<uint32_t>(g_stats.max_tracks, uint32_t(g_tracks.size()));
    g_stats.max_skins = std::max<uint32_t>(g_stats.max_skins, uint32_t(g_skins.size()));
    if (d.alpha < 0)
    {
      return;
    }
    if (d.step != g_rt_step)
    {
      g_rt_step = d.step;
      // Forget objects that have not moved for a while.
      if (g_tracks.size() > 4096)
      {
        std::erase_if(g_tracks, [](const auto &kv) { return kv.second.step + kMaxGap + 1 < g_rt_step; });
      }
      if (g_skins.size() > 512)
      {
        std::erase_if(g_skins, [](const auto &kv) { return kv.second.step + kMaxGap + 1 < g_rt_step; });
      }
      // Only what the entries left still use, into the idle filter, then
      // that filter goes live.
      uint32_t idle = g_filter_active.load(std::memory_order_relaxed) ^ 1;
      for (std::atomic<uint64_t> &w : g_filter[idle])
      {
        w.store(0, std::memory_order_relaxed);
      }
      g_watched.clear();
      auto watch = [&](uint32_t address) {
        g_watched.insert(address);
        FilterSet(idle, address);
      };
      for (const auto &[proxy, t] : g_tracks)
      {
        watch(proxy);
        watch(t.info);
      }
      for (const auto &[mesh, s] : g_skins)
      {
        watch(mesh);
        watch(s.data);
        watch(s.bones);
      }
      g_filter_active.store(idle, std::memory_order_seq_cst);
    }
    // How far between prev and cur an entry updated on `step`, `gap` steps
    // after the last, is drawn: one updated every step goes from prev to cur
    // during the step after its update (alpha); one updated every few steps
    // (cutscene animation does that) is drawn that many steps behind, from
    // prev to cur until its next update - or its pose jumped every few
    // steps while the camera moved smoothly.
    auto fraction = [&](uint32_t step, uint32_t gap) {
      return (float(d.step - step) + d.alpha) / float(gap);
    };
    for (auto &[proxy, t] : g_tracks)
    {
      float a = t.has_prev ? fraction(t.step, t.gap) : 1.0f;
      if (d.step < t.step || !(a < 1.0f))
      {
        continue;
      }
      if (LoadU32(base, t.info + kInfoProxy) != proxy || !t.cur.Is(base, proxy))
      {
        g_stats.stale++;
        t.has_prev = false;
        continue;
      }
      Place p;
      for (int i = 0; i < kFloats; i++)
      {
        p.m[i] = t.prev.m[i] + (t.cur.m[i] - t.prev.m[i]) * a;
      }
      p.det = t.prev.det + (t.cur.det - t.prev.det) * a;
      p.Write(base, proxy);
      t.drawn = p;
      OnTransformChanged(ctx, base, proxy);
      g_written.push_back(proxy);
      g_stats.placed++;
    }
    for (auto &[mesh, s] : g_skins)
    {
      float a = s.has_prev ? fraction(s.step, s.gap) : 1.0f;
      if (d.step < s.step || !(a < 1.0f))
      {
        continue;
      }
      if (!SkinCurrent(base, mesh, s))
      {
        g_stats.skin_stale++;
        s.has_prev = false;
        continue;
      }
      {
      }
      StoreU32(base, mesh + kMeshBonesDirty, 1);
      g_written_skins.push_back(mesh);
      g_stats.skins_posed++;
    }
  }
} // namespace

// BeginRenderingViewFamily (game thread): one scene draw is enqueued.
extern "C" REX_FUNC(__imp__sub_8285EA90);
extern "C" REX_FUNC(sub_8285EA90)
{
  Draw d{0, -1.0f};
  if (REXCVAR_GET(ao2_interp_objects) && ao2::decouple::Active())
  {
    d.step = ao2::decouple::WorldStep();
    d.alpha = float(ao2::decouple::Alpha());
  }
  {
    std::lock_guard lock(g_queue_mutex);
    g_queue.push_back(d);
  }
  __imp__sub_8285EA90(ctx, base);
}

// UpdateTransform (rendering thread, r3 = command +16, scene info at +0):
// remember the object's place on this step.
extern "C" REX_FUNC(__imp__sub_82862128);
extern "C" REX_FUNC(sub_82862128)
{
  uint32_t info = LoadU32(base, ctx.r3.u32);
  __imp__sub_82862128(ctx, base);
  uint32_t proxy = info ? LoadU32(base, info + kInfoProxy) : 0;
  if (!proxy || !REXCVAR_GET(ao2_interp_objects) || !ao2::decouple::Active())
  {
    return;
  }
  std::lock_guard lock(g_mem);
  Forget();
  g_stats.updates++;
  // Scenes of the step being simulated are drawn after this.
  uint32_t step = g_rt_step + 1;
  Place now;
  now.Read(base, proxy);
  Watch(proxy);
  Watch(info);
  auto [it, added] = g_tracks.try_emplace(proxy);
  Track &t = it->second;
  if (!added && t.info == info && t.step == step)
  {
    g_stats.same_step++;
    t.cur = now;
    return;
  }
  bool continues = !added && t.info == info && step - t.step <= kMaxGap;
  t.gap = continues ? step - t.step : 1;
  if (continues && !t.has_prev)
  {
    g_stats.jumps++;
  }
  t.prev = t.cur;
  t.cur = now;
  t.info = info;
  t.step = step;
}

// FSkeletalMeshObjectGPUSkin::UpdateDynamicData_RenderThread (r3 = mesh
// object, r4 = new dynamic data): remember the step's bone matrices.
extern "C" REX_FUNC(__imp__sub_82ABC4C8);
extern "C" REX_FUNC(sub_82ABC4C8)
{
  uint32_t mesh = ctx.r3.u32;
  __imp__sub_82ABC4C8(ctx, base);
  if (!REXCVAR_GET(ao2_interp_objects) || !ao2::decouple::Active())
  {
    return;
  }
  uint32_t data = LoadU32(base, mesh + kMeshData);
  uint32_t bones = data ? LoadU32(base, data + kDataBones) : 0;
  int32_t count = data ? int32_t(LoadU32(base, data + kDataBones + 4)) : 0;
  std::lock_guard lock(g_mem);
  // The function frees the last step's data (and its bones) itself: they
  // are replaced here, not lost.
  if (auto old = g_skins.find(mesh); old != g_skins.end())
  {
    for (uint32_t a : {old->second.data, old->second.bones})
    {
      g_freed.erase(a);
      g_watched.erase(a);
    }
  }
  Forget();
  g_stats.skin_updates++;
  if (!bones || count <= 0 || count > kMaxBones)
  {
    g_skins.erase(mesh);
    return;
  }
  uint32_t step = g_rt_step + 1;
  Watch(mesh);
  Watch(data);
  Watch(bones);
  auto [it, added] = g_skins.try_emplace(mesh);
  Skin &s = it->second;
  bool same_layout = !added && s.count == count;
  if (same_layout && s.step == step)
  {
    s.data = data;
    s.bones = bones;
    return;
  }
  bool continues = same_layout && step - s.step <= kMaxGap;
  s.gap = continues ? step - s.step : 1;
  s.prev.swap(s.cur);
  s.cur.resize(size_t(count) * 16);
  s.data = data;
  s.bones = bones;
  s.count = count;
  s.has_prev = continues && s.prev.size() == s.cur.size();
  s.step = step;
}

// A view family's scene (rendering thread): r3 = FSceneRenderer.
extern "C" REX_FUNC(__imp__sub_8285E8D8);
extern "C" REX_FUNC(sub_8285E8D8)
{
  BeforeScene(ctx, base);
  __imp__sub_8285E8D8(ctx, base);
  PutBack(ctx, base);
  Report();
}

// The other scene draw command's Execute (rendering thread): r3 = command.
extern "C" REX_FUNC(__imp__sub_8285E878);
extern "C" REX_FUNC(sub_8285E878)
{
  BeforeScene(ctx, base);
  __imp__sub_8285E878(ctx, base);
  PutBack(ctx, base);
  Report();
}

// GMalloc ([0x8376011C], vtable 0x820AEC58: Realloc +8 sub_827731D8, Free
// +12 sub_827729E0; r4 = the block for both). A watched block is marked
// before the call, while nothing has reused it yet.
extern "C" REX_FUNC(__imp__sub_827729E0);
extern "C" REX_FUNC(sub_827729E0)
{
  NoteFreed(ctx.r4.u32);
  __imp__sub_827729E0(ctx, base);
}

extern "C" REX_FUNC(__imp__sub_827731D8);
extern "C" REX_FUNC(sub_827731D8)
{
  NoteFreed(ctx.r4.u32);
  __imp__sub_827731D8(ctx, base);
}
