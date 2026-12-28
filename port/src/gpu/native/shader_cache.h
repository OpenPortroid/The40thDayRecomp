// shader_cache.h - Xenos microcode -> analyzed Shader -> HLSL -> DXBC.
//
// Analysis, translation and compilation run on worker threads. DXBC is
// kept in a disk cache keyed by the hash of the HLSL, so a
// translator change invalidates exactly the affected shaders.
#pragma once

#include <d3dcompiler.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/graphics/pipeline/shader/shader.h>

#include "fast_hash.h"
#include "hlsl_translator.h"

namespace ao2::gpu
{
  decltype(&D3DCompile) ShaderCompiler();

  struct CompiledShader
  {
    rex::graphics::Shader *shader = nullptr; // analysis results (bindings etc.)
    uint64_t modification = 0;
    std::vector<uint8_t> bytecode; // empty on failure; valid once ready
    std::string error;
    std::string particle_reference; // unoptimized composite for same-frame captures
    // Vertex shaders: fetch exported unchanged as the position, if any.
    HlslShaderTranslator::PositionFetch position_passthrough;
    std::atomic<bool> ready{false};
    mutable std::atomic<uint32_t> requests{0}; // demand while waiting for compilation
    mutable bool use_logged = false; // command thread only

    bool ok() const { return ready.load(std::memory_order_acquire) && !bytecode.empty(); }
    bool pending() const { return !ready.load(std::memory_order_acquire); }
  };

  class ShaderCache
  {
  public:
    ShaderCache();
    ~ShaderCache();

    // `dwords` are big-endian (guest memory). Returns nullptr only for empty
    // input; the result may still be compiling (see CompiledShader::ready).
    const CompiledShader *Get(rex::graphics::xenos::ShaderType type, const uint32_t *dwords,
                              uint32_t dword_count, uint64_t hash, uint64_t modification);

    void UseAllWorkersForStartup(bool enabled);
    // Blocks until all queued compilations are done.
    void WaitIdle();
    void WaitIdleFor(std::chrono::milliseconds timeout);
    // Prioritizes shaders needed by the current draw over prewarm jobs.
    bool PrepareDraw(const CompiledShader &vertex, const CompiledShader *pixel, bool async);

    uint32_t finished_jobs() const { return finished_jobs_.load(std::memory_order_acquire); }
    uint32_t compiled_count() const { return compiled_count_; }
    uint32_t failed_count() const { return failed_count_; }
    uint32_t disk_hits() const { return disk_hits_; }
    uint32_t persisted_count() const { return disk_hits_ + disk_writes_; }
    uint32_t pending_count() const { return pending_count_; }
    uint64_t completed_draw_waits() const { return completed_draw_waits_.load(std::memory_order_relaxed); }
    bool compiler_started() const { return compiler_started_; }

    // Directory of the DXBC cache (empty = disabled).
    std::string disk_cache_dir = "shader_cache";
    // Directory where failing (and, if dump_all, all) HLSL is written.
    std::string dump_dir = "shader_dump";
    bool dump_all = false;
    void (*log)(const char *, ...) = nullptr;
    // Depth-aware upsampling of the half-resolution smoke at object edges
    // (shader_cache.cpp, ao2_native_gpu_smoke_edges).
    bool patch_smoke_edges = true;
    // Write raw big-endian microcode (<hash>_<modification>.<vs|ps>.bin) of
    // every translated variant, for tools/xenos_hlsl_test.
    bool dump_ucode = false;

  private:
    struct ShaderEntry : rex::graphics::Shader
    {
      using Shader::Shader;
      std::once_flag analyzed;
    };

    struct Job
    {
      CompiledShader *out;
      ShaderEntry *shader;
      rex::graphics::Shader::Translation *translation;
    };

    void Compile(const Job &job, HlslShaderTranslator &translator);
    void WorkerMain(bool draws_only, bool drain = false);

    // Populated by the caller before handing each job to a worker.
    std::unordered_map<uint64_t, std::unique_ptr<ShaderEntry>, FastHash> shaders_;
    std::unordered_map<uint64_t, std::unique_ptr<CompiledShader>, FastHash> compiled_;
    std::atomic<uint32_t> compiled_count_{0}, failed_count_{0}, disk_hits_{0}, pending_count_{0};
    std::atomic<uint32_t> finished_jobs_{0};
    std::atomic<uint64_t> completed_draw_waits_{0};
    std::atomic<uint32_t> disk_writes_{0};
    std::atomic<bool> compiler_started_{false};

    std::mutex jobs_mutex_;
    std::condition_variable jobs_cv_, draw_cv_, idle_cv_;
    std::deque<Job> jobs_, draw_jobs_;
    std::vector<std::thread> workers_;
    std::vector<std::jthread> startup_workers_;
    bool startup_ = false;
    bool stop_ = false;
  };
} // namespace ao2::gpu
