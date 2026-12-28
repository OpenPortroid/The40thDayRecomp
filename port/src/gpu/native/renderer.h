// renderer.h - Native D3D12 renderer driven by the PM4 command processor.
#pragma once

#include <cstdint>
#include <filesystem>
#include <thread>
#include <vector>

namespace ao2::gpu
{
  class Pm4Consumer;
  class ShaderCache;
  struct DrawPacket;

  // Queue cached shader variants before starting the command thread.
  struct ShaderPrewarmCounts
  {
    uint32_t total, campaign, versus;
  };
  ShaderPrewarmCounts RendererStartShaderPrewarm(ShaderCache &shaders, const std::filesystem::path &catalog,
                                                  bool multiplayer, bool includeVersus);

  uint32_t RendererPendingPipelines(bool advance);
  void RendererDrainStartupPipelines(std::vector<std::jthread> &workers);

  // Game thread: the next campaign load can use spare loading frames.
  void RendererPrepareCampaignTargets(bool largeShadowMaps);

  // All functions are called on the guest thread that kicks the ring, with the
  // ring mutex held. Initialization is lazy; on failure the renderer stays disabled.
  void RendererDraw(Pm4Consumer &pm4, const DrawPacket &draw, ShaderCache &shaders);
  void RendererResolve(Pm4Consumer &pm4, const DrawPacket &draw);
  // Ends the frame: presents the texture resolved to `frontbuffer` (physical)
  // to the game window.
  void RendererSwap(uint32_t frontbuffer, uint32_t width, uint32_t height, uint64_t idle_ns);
  // Guest occlusion query begin/end (EVENT_WRITE_ZPD; `address` = RB_SAMPLE_COUNT_ADDR).
  // The draws in between are counted on the GPU and the end struct is written
  // when they complete. Returns false when the caller must report counts itself
  // (`fallback_samples` is also reported for queries that could not be counted).
  bool RendererOcclusionEvent(uint32_t address, bool end, uint32_t fallback_samples);
  // The PM4 stream is resetting a sample-count struct for reuse.
  void RendererInvalidateOcclusionResult(uint32_t address);
  // The command thread has nothing to do (or waits in WAIT_REG_MEM): submits
  // recorded work that ended occlusion queries and reports finished ones.
  // Returns true while results are still pending on the GPU.
  bool RendererIdle();
  // Occlusion query results were written to guest memory: a counter that
  // changes with each batch (wait on it with WaitOnAddress).
  volatile uint32_t &OcclusionResultGeneration();
  // Counts written to guest memory outside the renderer (pm4.cpp).
  void RendererNotifyOcclusion();
  // Changes the resolution scale (ao2_native_gpu_resolution_scale, in steps
  // of a quarter) from the next frame on. Any thread; false when the native
  // renderer is not presenting (another GPU backend, not started yet).
  bool RendererSetResolutionScale(double scale);
  // The scale in use (or asked for and not taken yet).
  double RendererResolutionScale();
  // Display gamma ramp for the following presents (Pm4Consumer::gamma_table/pwl).
  void RendererSetGammaRamp(const uint32_t table[256], const uint32_t pwl[128][3], uint32_t luta_control);

  // Shrinks a (non-fullscreen) window that does not fit its monitor's work
  // area to the largest client area of the same aspect that does, centered. Asynchronous
  // (safe from any thread).
  void FitWindowToMonitor(void *native_window_handle);

  // native_graphics_system.cpp
  void NativeLog(const char *format, ...);
} // namespace ao2::gpu
