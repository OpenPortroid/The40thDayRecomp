// shader_cache.cpp - see shader_cache.h.
#include "shader_cache.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <d3dcompiler.h>
#include <fmt/format.h>

#include <rex/hash.h>
#include <rex/logging.h>
#include <rex/string/buffer.h>

namespace ao2::gpu
{
  using namespace rex::graphics;

  decltype(&D3DCompile) ShaderCompiler()
  {
    static const auto compile = []() -> decltype(&D3DCompile) {
      if (GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"))
      {
        // A separate module name bypasses Wine's built-in d3dcompiler_47.
        std::array<wchar_t, 32768> exe_path;
        const DWORD length = GetModuleFileNameW(nullptr, exe_path.data(), DWORD(exe_path.size()));
        if (length && length < exe_path.size())
        {
          const auto path = std::filesystem::path(exe_path.data()).parent_path() / L"ao40_d3dcompiler_47.dll";
          if (HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
          {
            if (auto proc = GetProcAddress(module, "D3DCompile"))
            {
              REXLOG_INFO("shader compiler: bundled Microsoft D3DCompiler_47");
              return reinterpret_cast<decltype(&D3DCompile)>(proc);
            }
            FreeLibrary(module);
          }
        }
        REXLOG_WARN("shader compiler: bundled Microsoft D3DCompiler_47 unavailable under Wine; using system compiler");
      }
      return &D3DCompile;
    }();
    return compile;
  }

  namespace
  {
    // Smoke, fire and heat haze of the game's half-resolution particles are
    // put over the picture by a composite pixel shader, one variant per kind
    // of scene fog (seen: D2119A8BC0131E15, 77367CE8B9DE1A63,
    // 54D68CBE314E9701, BA8C9B775BF75A77). It takes the half-resolution
    // buffers bilinearly, but discards (and marks in the stencil) a pixel
    // where the four half-resolution depths around it disagree or its own
    // depth differs from them - the edges of whatever stands in the smoke or
    // in front of / behind the haze. The game then draws fog and the
    // particles again at full resolution into the marked pixels only, and
    // those come out much darker than the half-resolution smoke next to
    // them: the half-resolution pass lets the picture through by the
    // shader's second output, the full-resolution one by its alpha. On the
    // console the edges were a pixel wide at 720p; here they showed as a
    // black, stepped outline around everything in smoke or heat haze, which
    // flickered on whatever moved through it (debris of explosions). Only
    // D2119A8BC0131E15 was patched at first, so levels with another fog
    // (03_01) still had the outlines. Instead of the discards, such a pixel
    // takes the smoke of the half-resolution texel nearest to it in depth
    // (depth-aware upsampling) and stays unmarked, so the full-resolution
    // passes skip it.
    //
    // The variants are found by their shape, not by their hashes: exactly
    // two kills against c255.x; before the first, one texture (the
    // half-resolution depth) fetched four times; before the second, one
    // other texture (the full-resolution depth) fetched once; after the
    // second, two more textures (the colour and the second output), whose
    // coordinates are moved to the nearest texel.
    const char kKillTest[] = "bool xe_kill = any((xe_c[255].xxxx) > (";
    const char kKillDiscard[] = "      if (xe_kill) {\n        discard;\n      }\n";
    const char kKillEdge[] = "      xe_ao2_edge = xe_ao2_edge || xe_kill;\n";
    const char kResultDecl[] = "  XePixelOut xe_result = (XePixelOut)0;\n";

    // Bindings N of the `xe_texN.Sample(` in [from, to), in order.
    std::vector<int> Samples(const std::string &hlsl, size_t from, size_t to)
    {
      std::vector<int> out;
      for (size_t at = hlsl.find("xe_tex", from); at < to; at = hlsl.find("xe_tex", at + 1))
      {
        size_t i = at + 6;
        if (i + 9 < hlsl.size() && hlsl[i] >= '0' && hlsl[i] <= '9' && hlsl.compare(i + 1, 8, ".Sample(") == 0)
        {
          out.push_back(hlsl[i] - '0');
        }
      }
      return out;
    }

    // The register (`xe_r[N]`) and the first two components of the next
    // `float4 xe_tc = (xe_r[N].ab..);` after `from`, and where its block starts.
    bool NextCoordinates(const std::string &hlsl, size_t from, std::string &reg, char comp[2], size_t &block)
    {
      const char kTc[] = "float4 xe_tc = (";
      size_t at = hlsl.find(std::string(kTc) + "xe_r[", from);
      if (at == std::string::npos)
      {
        return false;
      }
      size_t open = at + sizeof(kTc) - 1;
      size_t dot = hlsl.find("].", open);
      if (dot == std::string::npos || dot - open > 8 || dot + 4 > hlsl.size())
      {
        return false;
      }
      reg = hlsl.substr(open, dot + 1 - open);
      comp[0] = hlsl[dot + 2];
      comp[1] = hlsl[dot + 3];
      block = hlsl.rfind("     {\n", at);
      return block != std::string::npos && block > from && std::strchr("xyzw", comp[0]) &&
             std::strchr("xyzw", comp[1]) && comp[0] != comp[1];
    }

    bool PatchSmokeComposite(std::string &hlsl, bool fast)
    {
      size_t k0 = hlsl.find(kKillTest);
      size_t k1 = k0 == std::string::npos ? k0 : hlsl.find(kKillTest, k0 + 1);
      if (k1 == std::string::npos || hlsl.find(kKillTest, k1 + 1) != std::string::npos ||
          hlsl.find("discard;") < k0)
      {
        return false;
      }
      std::vector<int> before = Samples(hlsl, 0, k0), between = Samples(hlsl, k0, k1),
                       after = Samples(hlsl, k1, hlsl.size());
      int half = -1;
      for (int t : before)
      {
        if (std::count(before.begin(), before.end(), t) == 4)
        {
          half = t;
        }
      }
      std::vector<int> others;
      for (int t : before)
      {
        if (t != half)
        {
          others.push_back(t);
        }
      }
      others.insert(others.end(), between.begin(), between.end());
      if (half < 0 || others.size() != 1 || others[0] == half || after.size() != 2 || after[0] == after[1] ||
          after[0] == half || after[1] == half || after[0] == others[0] || after[1] == others[0])
      {
        return false;
      }
      int full = others[0];
      std::string reg;
      char comp[2] = {};
      size_t block = 0;
      size_t d0 = hlsl.find(kKillDiscard, k0), d1 = hlsl.find(kKillDiscard, k1), decl = hlsl.find(kResultDecl);
      if (!NextCoordinates(hlsl, k1, reg, comp, block) || d0 == std::string::npos || d0 > k1 ||
          d1 == std::string::npos || d1 > block || decl == std::string::npos || decl > k0)
      {
        return false;
      }

      std::string F = std::to_string(full), H = std::to_string(half);
      // Reuse the game's full-depth sample. SV_Position may refer to a
      // different viewport or resolution than the resolved depth texture.
      const size_t sample = hlsl.find(" = xe_tex_post(xe_tex" + F + ".Sample(");
      if (sample == std::string::npos || sample > k1)
        return false;
      const size_t var = hlsl.rfind("float4 xe_store", sample);
      const size_t end = hlsl.find(';', sample);
      if (var == std::string::npos || var <= decl || end >= k1 || sample - var > 24)
        return false;
      const std::string depth = hlsl.substr(var + 7, sample - var - 7);
      std::string remap;
      remap += "     {\n";
      remap += "      // ao2: depth-aware upsampling in the active resolve rectangle\n";
      remap += "      float2 xe_hs = xe_tex_size[" + H + "].xy * asfloat(xe_tex_info[" + H + "].zw);\n";
      remap += "      if (xe_ao2_edge && all(xe_hs >= 1.0)) {\n";
      remap += "        float2 xe_hp = " + reg + "." + comp[0] + comp[1] + " * xe_hs - 0.5;\n";
      remap += "        int2 xe_last = int2(ceil(xe_hs - 0.502)) - 1;\n";
      remap += "        int2 xe_i0 = int2(floor(xe_hp));\n";
      remap += "        float xe_best = 3.0e38;\n";
      remap += "        float xe_best_dist = 3.0e38;\n";
      remap += "        int2 xe_bt = clamp(xe_i0, int2(0, 0), xe_last);\n";
      // Fetch the same four red values in raster order. Keep the gather
      // inside the active rectangle and duplicate its boundary samples,
      // independently of sampler addressing and texture padding.
      remap += "        int2 xe_q = clamp(xe_i0, int2(0, 0), max(xe_last - 1, 0));\n";
      remap += "        float2 xe_guv = float2(xe_q + 1) / xe_tex_size[" + H + "].xy;\n";
      remap += "        float4 xe_depths = xe_tex" + H + ".GatherRed(xe_smp" + H + ", xe_guv).wzxy;\n";
      remap += "        if (xe_i0.x < 0 || xe_last.x == 0) xe_depths = xe_depths.xxzz;\n";
      remap += "        else if (xe_i0.x >= xe_last.x) xe_depths = xe_depths.yyww;\n";
      remap += "        if (xe_i0.y < 0 || xe_last.y == 0) xe_depths = xe_depths.xyxy;\n";
      remap += "        else if (xe_i0.y >= xe_last.y) xe_depths = xe_depths.zwzw;\n";
      remap += "        uint4 xe_di = xe_tex_info[" + H + "]; xe_di.x = (xe_di.x & 3u) * 0x55u;\n";
      remap += "        xe_depths = xe_tex_post(xe_depths, xe_di); uint xe_pick = 0;\n";
      // Equal depths give the original bilinear position regardless of
      // the winning corner. For a unique nearest depth, the tie breaker
      // cannot affect the result. Keep the original loop for all ties.
      if (fast)
      {
        remap += R"(
        float2 xe_safe = clamp(xe_hp, 0.0, float2(xe_last));
        float2 xe_pos = xe_safe;
        [branch] if (!all(xe_depths == xe_depths.xxxx)) {
          float4 xe_diff = abs(xe_depths - xe_full);
          float xe_min = min(min(xe_diff.x, xe_diff.y), min(xe_diff.z, xe_diff.w));
          bool4 xe_win = xe_diff == xe_min;
          [branch] if (xe_min < 3.0e38 && dot(float4(xe_win), 1.0.xxxx) == 1.0) {
            xe_pick = xe_win.x ? 0u : (xe_win.y ? 1u : (xe_win.z ? 2u : 3u));
            xe_bt = clamp(xe_i0 + int2(xe_pick & 1, xe_pick >> 1), int2(0, 0), xe_last);
          } else {
)";
      }
      remap += "        [unroll] for (int xe_k = 0; xe_k < 4; ++xe_k) {\n";
      remap += "          int2 xe_t = clamp(xe_i0 + int2(xe_k & 1, xe_k >> 1), int2(0, 0), xe_last);\n";
      remap += "          float xe_d = abs(xe_depths[xe_k] - xe_full);\n";
      // Equal depths are common on flat surfaces. Prefer the texel nearest
      // the pixel center instead of always picking the upper left sample.
      remap += "          float2 xe_delta = float2(xe_t) - xe_hp;\n";
      remap += "          float xe_dist = dot(xe_delta, xe_delta);\n";
      remap += "          if (xe_d < xe_best || (xe_d == xe_best && xe_dist < xe_best_dist)) {\n";
      remap += "            xe_best = xe_d;\n";
      remap += "            xe_best_dist = xe_dist;\n";
      remap += "            xe_bt = xe_t; xe_pick = xe_k;\n";
      remap += "          }\n";
      remap += "        }\n";
      // Preserve linear filtering along a flat edge. Never interpolate
      // across a depth discontinuity, including the opposite diagonal.
      if (fast)
        remap += "          }\n          xe_pos = float2(xe_bt);\n";
      else
        remap += "        float2 xe_safe = clamp(xe_hp, 0.0, float2(xe_last));\n        float2 xe_pos = float2(xe_bt);\n";
      remap += "        bool4 xe_same = xe_depths == xe_depths[xe_pick];\n";
      remap += "        if (all(xe_same)) xe_pos = xe_safe;\n";
      remap += "        else if (xe_same[xe_pick ^ 1u]) xe_pos.x = xe_safe.x;\n";
      remap += "        else if (xe_same[xe_pick ^ 2u]) xe_pos.y = xe_safe.y;\n";
      if (fast)
        remap += "        }\n";
      remap += "        float2 xe_buv = (xe_pos + 0.5) / xe_hs;\n";
      remap += "        " + reg + "." + comp[0] + " = xe_buv.x;\n";
      remap += "        " + reg + "." + comp[1] + " = xe_buv.y;\n";
      remap += "      }\n";
      remap += "    }\n";
      // Back to front, so the earlier offsets stay valid.
      hlsl.insert(block, remap);
      hlsl.replace(d1, sizeof(kKillDiscard) - 1, kKillEdge);
      const size_t sample_end = end + 1;
      if (sample_end > d0)
        hlsl.insert(sample_end, "\n        xe_full = " + depth + ".x;");
      hlsl.replace(d0, sizeof(kKillDiscard) - 1, kKillEdge);
      if (sample_end <= d0)
        hlsl.insert(sample_end, "\n        xe_full = " + depth + ".x;");
      hlsl.insert(decl + sizeof(kResultDecl) - 1, "  bool xe_ao2_edge = false; float xe_full = 0.0;\n");
      return true;
    }

    bool PatchHlsl(uint64_t hash, std::string &hlsl, bool smoke_edges, bool fast)
    {
      if (!smoke_edges || hlsl.find(kKillTest) == std::string::npos)
      {
        return false;
      }
      static const uint64_t kSeen[] = {0xD2119A8BC0131E15ull, 0x77367CE8B9DE1A63ull, 0x54D68CBE314E9701ull,
                                       0xBA8C9B775BF75A77ull};
      bool seen = std::find(std::begin(kSeen), std::end(kSeen), hash) != std::end(kSeen);
      if (PatchSmokeComposite(hlsl, fast))
      {
        if (!seen)
        {
          std::fprintf(stderr, "ao2: smoke composite edges patched in another variant, ps %016llX\n",
                       (unsigned long long)hash);
        }
        return true;
      }
      if (seen)
      {
        std::fprintf(stderr, "ao2: smoke composite shader patch did not apply, ps %016llX\n",
                     (unsigned long long)hash);
      }
      return false;
    }

    bool ReadFile(const std::string &path, std::vector<uint8_t> &out)
    {
      FILE *f = std::fopen(path.c_str(), "rb");
      if (!f)
      {
        return false;
      }
      std::fseek(f, 0, SEEK_END);
      long size = std::ftell(f);
      std::fseek(f, 0, SEEK_SET);
      out.resize(size > 0 ? size_t(size) : 0);
      bool ok = size > 0 && std::fread(out.data(), 1, out.size(), f) == out.size();
      std::fclose(f);
      return ok;
    }

    bool WriteFile(const std::string &path, const void *data, size_t size)
    {
      // Write to a temporary name first so a crash never leaves a truncated entry.
      // Multiple workers or processes may produce the same DXBC.
      std::string temp = fmt::format("{}.{}.{}.tmp", path, GetCurrentProcessId(), GetCurrentThreadId());
      if (FILE *f = std::fopen(temp.c_str(), "wb"))
      {
        bool ok = std::fwrite(data, 1, size, f) == size;
        ok = std::fclose(f) == 0 && ok;
        std::error_code ec;
        if (ok)
        {
          std::filesystem::rename(temp, path, ec);
        }
        if (!ok || ec)
        {
          std::filesystem::remove(temp, ec);
          return false;
        }
        return true;
      }
      return false;
    }
  } // namespace

  ShaderCache::ShaderCache()
  {
    const auto cpus = std::thread::hardware_concurrency();
    const auto background = std::clamp(cpus / 4, 2u, 6u);
    // Keep spare capacity for first-use draws even if every catalog worker
    // is inside a long D3DCompile. Small machines keep the shared pool.
    const auto total = std::clamp(cpus / 2, background, 8u);
    for (uint32_t i = 0; i < total; ++i)
    {
      workers_.emplace_back([this, draws_only = i >= background] { WorkerMain(draws_only); });
    }
  }

  ShaderCache::~ShaderCache()
  {
    {
      std::lock_guard lock(jobs_mutex_);
      stop_ = true;
    }
    jobs_cv_.notify_all();
    draw_cv_.notify_all();
    for (auto &t : workers_)
    {
      t.join();
    }
  }

  void ShaderCache::WorkerMain(bool draws_only, bool drain)
  {
    SetThreadDescription(GetCurrentThread(), draws_only ? L"Native GPU draw shaders" : L"Native GPU shaders");
    // Give visible draws precedence over speculative catalog work.
    // Shared workers can switch queues, so track priority per job.
    bool catalog_priority = false;
    HlslShaderTranslator translator;
    for (;;)
    {
      Job job;
      bool catalog;
      {
        std::unique_lock lock(jobs_mutex_);
        // The entire startup catalog is queued before temporary workers start.
        if (drain && jobs_.empty())
          return;
        auto &cv = draws_only ? draw_cv_ : jobs_cv_;
        cv.wait(lock, [this, draws_only] {
          return stop_ || !draw_jobs_.empty() || ((!draws_only || startup_) && !jobs_.empty());
        });
        if (stop_)
        {
          return;
        }
        catalog = draw_jobs_.empty();
        if (catalog)
        {
          job = jobs_.front();
          jobs_.pop_front();
        }
        else
        {
          // A shared shader may unblock hundreds of draws. Keep FIFO ties
          // and sample each counter once, without reordering on every draw.
          auto best = draw_jobs_.begin();
          uint32_t highest = 0;
          for (auto it = draw_jobs_.begin(); it != draw_jobs_.end(); ++it)
          {
            const auto demand = it->out->requests.load(std::memory_order_relaxed);
            if (demand > highest)
            {
              best = it;
              highest = demand;
            }
          }
          job = *best;
          draw_jobs_.erase(best);
        }
      }
      if (catalog != catalog_priority)
      {
        SetThreadPriority(GetCurrentThread(), catalog ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_NORMAL);
        catalog_priority = catalog;
      }
      Compile(job, translator);
      // Publish only after Compile has set ready (including cache hits and failures).
      finished_jobs_.fetch_add(1, std::memory_order_release);
      {
        std::lock_guard lock(jobs_mutex_);
        --pending_count_;
      }
      idle_cv_.notify_all();
    }
  }

  void ShaderCache::UseAllWorkersForStartup(bool enabled)
  {
    // No guest draws can arrive during blocking precompilation.
    {
      std::lock_guard lock(jobs_mutex_);
      startup_ = enabled;
    }
    if (!enabled)
    {
      startup_workers_.clear();
      return;
    }
    draw_cv_.notify_all();
    const auto target = std::min(std::thread::hardware_concurrency(), pending_count());
    for (size_t i = workers_.size(); i < target; ++i)
      startup_workers_.emplace_back([this] { WorkerMain(false, true); });
  }

  void ShaderCache::WaitIdle()
  {
    std::unique_lock lock(jobs_mutex_);
    idle_cv_.wait(lock, [this] { return pending_count_ == 0; });
  }

  void ShaderCache::WaitIdleFor(std::chrono::milliseconds timeout)
  {
    std::unique_lock lock(jobs_mutex_);
    idle_cv_.wait_for(lock, timeout, [this] { return pending_count_ == 0; });
  }

  bool ShaderCache::PrepareDraw(const CompiledShader &vertex, const CompiledShader *pixel, bool async)
  {
    auto ready = [&] { return !vertex.pending() && (!pixel || !pixel->pending()); };
    if (ready())
      return true;
    // Only the first draw using a pending variant needs to touch the queue.
    auto first_request = [](const CompiledShader &shader) {
      return shader.pending() && shader.requests.fetch_add(1, std::memory_order_relaxed) == 0;
    };
    const bool promote_vs = first_request(vertex);
    const bool promote_ps = pixel && first_request(*pixel);
    if (async && !promote_vs && !promote_ps)
      return false;
    std::unique_lock lock(jobs_mutex_);
    auto prioritize = [&](const CompiledShader *shader) {
      auto job = std::find_if(jobs_.begin(), jobs_.end(), [&](const Job &item) { return item.out == shader; });
      if (job != jobs_.end())
      {
        draw_jobs_.push_back(std::move(*job));
        jobs_.erase(job);
        draw_cv_.notify_one();
      }
    };
    if (promote_ps)
      prioritize(pixel);
    if (promote_vs)
      prioritize(&vertex);
    if (async)
      return ready();
    idle_cv_.wait(lock, ready);
    completed_draw_waits_.fetch_add(1, std::memory_order_relaxed);
    return true;
  }

  void ShaderCache::Compile(const Job &job, HlslShaderTranslator &translator)
  {
    ShaderEntry &shader = *job.shader;
    CompiledShader &out = *job.out;
    auto type = shader.type();
    uint64_t hash = shader.ucode_data_hash();
    const char *stage = type == xenos::ShaderType::kVertex ? "vs" : "ps";

    std::call_once(shader.analyzed, [&shader] {
      rex::string::StringBuffer disasm;
      shader.AnalyzeUcode(disasm);
    });
    if (dump_ucode)
    {
      std::error_code ec;
      std::filesystem::create_directories(dump_dir, ec);
      std::string name = fmt::format("{}/{:016X}_{:X}.{}.bin", dump_dir, hash, out.modification, stage);
      std::vector<uint32_t> dwords(shader.ucode_data());
      for (uint32_t &word : dwords)
      {
        word = __builtin_bswap32(word);
      }
      WriteFile(name, dwords.data(), dwords.size() * sizeof(uint32_t));
    }

    auto &translation = *job.translation;
    bool translated = translator.Translate(translation);
    if (type == xenos::ShaderType::kVertex)
    {
      out.position_passthrough = translator.position_passthrough();
    }
    for (const auto &error : translation.errors())
    {
      out.error += error.message;
      out.error += "\n";
    }
    if (!translated)
    {
      if (log)
        log("shader translation failed: %016llX_%llX.%s: %s\n",
            static_cast<unsigned long long>(hash), static_cast<unsigned long long>(out.modification),
            stage, out.error.c_str());
      ++failed_count_;
      out.ready.store(true, std::memory_order_release);
      return;
    }

    std::string hlsl = translation.GetTranslatedBinaryString();
    if (type == xenos::ShaderType::kPixel)
    {
      if (PatchHlsl(hash, hlsl, patch_smoke_edges, true))
      {
        out.particle_reference = translation.GetTranslatedBinaryString();
        PatchHlsl(hash, out.particle_reference, true, false);
      }
    }
    std::string cache_path;
    if (!disk_cache_dir.empty())
    {
      cache_path = fmt::format("{}/{:016X}.{}{}.dxbc", disk_cache_dir,
                               XXH3_64bits(hlsl.data(), hlsl.size()), stage,
                               ShaderCompiler() == &D3DCompile ? "" : ".fxc");
      if (ReadFile(cache_path, out.bytecode))
      {
        ++disk_hits_;
        ++compiled_count_;
        out.ready.store(true, std::memory_order_release);
        return;
      }
      out.bytecode.clear();
      std::error_code ec;
      std::filesystem::create_directories(disk_cache_dir, ec);
    }

    ID3DBlob *code = nullptr;
    ID3DBlob *errors = nullptr;
    compiler_started_ = true;
    HRESULT hr = ShaderCompiler()(hlsl.data(), hlsl.size(), nullptr, nullptr, nullptr, "main",
                                  type == xenos::ShaderType::kVertex ? "vs_5_1" : "ps_5_1",
                                  D3DCOMPILE_OPTIMIZATION_LEVEL1, 0, &code, &errors);
    if (SUCCEEDED(hr) && code)
    {
      auto *p = static_cast<const uint8_t *>(code->GetBufferPointer());
      out.bytecode.assign(p, p + code->GetBufferSize());
      if (!cache_path.empty() && WriteFile(cache_path, out.bytecode.data(), out.bytecode.size()))
      {
        ++disk_writes_;
      }
    }
    if (errors)
    {
      out.error.append(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize());
      errors->Release();
    }
    if (code)
    {
      code->Release();
    }

    bool ok = !out.bytecode.empty();
    ok ? ++compiled_count_ : ++failed_count_;
    if (!ok || dump_all)
    {
      if (!ok && log)
        log("shader compile failed: %016llX_%llX.%s HRESULT %08lX: %s\n",
            static_cast<unsigned long long>(hash), static_cast<unsigned long long>(out.modification),
            stage, static_cast<unsigned long>(hr), out.error.c_str());
      std::error_code ec;
      std::filesystem::create_directories(dump_dir, ec);
      std::string base = fmt::format("{}/{:016X}_{:X}.{}", dump_dir, hash, out.modification, stage);
      WriteFile(base + ".hlsl", hlsl.data(), hlsl.size());
      std::string text = out.shader->ucode_disassembly() + "\n--- errors ---\n" + out.error;
      WriteFile(base + ".txt", text.data(), text.size());
    }
    out.ready.store(true, std::memory_order_release);
  }

  const CompiledShader *ShaderCache::Get(xenos::ShaderType type, const uint32_t *dwords, uint32_t dword_count,
                                         uint64_t hash, uint64_t modification)
  {
    if (!dwords || !dword_count)
    {
      return nullptr;
    }
    uint64_t shader_key = hash ^ (uint64_t(type) << 63);
    uint64_t key = shader_key * 0x9E3779B97F4A7C15ull ^ modification;
    auto it = compiled_.find(key);
    if (it != compiled_.end())
    {
      return it->second.get();
    }

    auto &shader = shaders_[shader_key];
    if (!shader)
    {
      shader = std::make_unique<ShaderEntry>(type, hash, dwords, dword_count, std::endian::big);
    }
    auto owned = std::make_unique<CompiledShader>();
    CompiledShader *out = owned.get();
    out->shader = shader.get();
    out->modification = modification;
    compiled_.emplace(key, std::move(owned));

    Job job{out, shader.get(), shader->GetOrCreateTranslation(modification)};
    {
      std::lock_guard lock(jobs_mutex_);
      ++pending_count_;
      jobs_.push_back(job);
    }
    jobs_cv_.notify_one();
    return out;
  }
} // namespace ao2::gpu
