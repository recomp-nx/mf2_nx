/**
 * @file        audio/switch/switch_audio_system.cpp
 * @brief       Audio output for Nintendo Switch through libnx audout
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <rex/audio/xma/decoder.h>
#include <rex/audio/switch/switch_audio_system.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include <rex/assert.h>
#include <rex/audio/conversion.h>
#include <rex/audio/flags.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include <switch.h>
// mf2 (2026-12-06, from FNXF XIII-2's 2026-11-19): see OutputThreadMain.
// mf2_nx (2026-12-15): core 2 only (4, was 6), as every audio thread: the user's "Put everything audio related to
// core 2 only" (sdk/src/system/xthread.cpp: switch_audio_thread_cores, switch_guest_thread_cores, the named threads).
REXCVAR_DEFINE_INT32(audio_output_thread_cores, 4, "Audio",
                     "Switch: the cores the audio output thread may run on, as a mask (4 = core 2, the default; 6 = "
                     "cores 1 and 2). "
                     "0: where it is created (core 0, beside the game's main thread)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DECLARE(bool, log_diagnostics);  // mf2 (2026-10-25): sdk/src/system/xobject.cpp

// Passive counters: the audio thread neither writes reports nor pauses the game.
extern "C" void RexSwitchPerfAdd(unsigned id, u64 value);
extern "C" void RexSwitchPerfMax(unsigned id, u64 value);

REXCVAR_DEFINE_BOOL(audio_mute, false, "Audio", "Mute audio output");
REXCVAR_DEFINE_BOOL(audio_switch_pump, true, "Audio",
                    "Ask the game for one frame every 5.333 ms (187.5 Hz pump, like "
                    "MarathonRecomp-NX) instead of 4 in a row when each audout buffer is consumed, which "
                    "left the game's audio server voice without a packet (robotic audio); "
                    "read when the audio is opened");
REXCVAR_DEFINE_INT32(audio_switch_frames_in_queue, 10, "Audio",
                     "With audio_switch_pump: game frames kept queued before audout "
                     "(cushion; 10 = 53 ms, 6 up to build 105). A longer queue lets the game wait without cutting the "
                     "output, at the cost of latency: masseffect_audio_wait_server_ms waits up to 30 ms; read "
                     "when the audio is opened");

// mf2_nx (2026-12-16, the user: changing cars in the Carcyclopedia, the audio glitches before the car shows): the audio
// output was short of frames there (rex_profile.log: "requests without data", 4-12 per 10 s) while what the game
// delivered was whole (audio_dump_s: no gap, no jump). This logs each gap between the frames it delivers and asks the
// stall watchdog (app/src/profiler/stall_watch_switch.cpp, RexAudioStallDump) for a dump of every thread during it.
REXCVAR_DEFINE_BOOL(audio_diag_stalls, false, "Audio",
                    "Diagnostic: log every gap of 30 ms or more between the audio frames the game delivers (and the "
                    "frames the output was short of), with a dump of every thread while it lasts (mf2_profiler.log, "
                    "the stall watchdog)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
extern "C" __attribute__((weak)) void RexAudioStallDump(uint32_t gap_ms);

namespace rex::audio::nx {

namespace {

// audio_diag_stalls: when the game last delivered a frame, and the frames the output was short of.
std::atomic<uint64_t> g_last_submit_tick{0};
std::atomic<uint32_t> g_frames_missing{0};
constexpr uint64_t kDiagGapNs = 30'000'000;
constexpr uint32_t kDiagLines = 300;
// mf2_nx (2026-12-16, audio_diag_stalls; the user: in a prerendered cutscene the audio "stops playing for 1-2 seconds",
// "Complete silence"): a stretch of the game's frames all silent (delivered, every sample 0) this long or longer is
// logged when it ends.
constexpr uint64_t kDiagSilenceNs = 100'000'000;

// Guest frames per audout buffer, and buffers kept queued in the device.
// 4 frames are 1024 samples (21.3 ms), the block size MarathonRecomp-NX found
// to be safe on the shared cores; three buffers cap the latency at ~64 ms.
constexpr uint32_t kFramesPerBuffer = 4;
constexpr uint32_t kBufferCount = 3;
constexpr uint32_t kBufferSamples = kFramesPerBuffer * SwitchAudioDriver::kChannelSamples;
constexpr uint32_t kBufferBytes = kBufferSamples * 2 * sizeof(s16);
// audout wants page-aligned sample memory.
constexpr uint32_t kBufferAllocBytes = (kBufferBytes + 0xFFF) & ~0xFFFu;

// Above guest threads (0x3B) so the device is never starved, like the audio
// pump of MarathonRecomp-NX (0x2B).
constexpr int kOutputThreadPriority = 0x2B;
constexpr size_t kOutputThreadStack = 0x10000;
// Bounded so the thread notices shutdown even if the device stops releasing.
constexpr u64 kWaitTimeoutNs = 100'000'000;
// audio_switch_pump: one frame (256 samples) every 5.333 ms with absolute deadlines. With this many
// frames queued or fewer, another one is requested on each tick, and below the minimum one more is
// requested to catch up (the system clock and the audio clock do not match exactly).
constexpr u64 kPumpIntervalNs = 1'000'000'000ull * SwitchAudioDriver::kChannelSamples / 48000;
constexpr size_t kTargetQueuedFrames = 6;
constexpr size_t kMinQueuedFrames = 2;

}  // namespace

/* --- driver ------------------------------------------------------------------ */

SwitchAudioDriver::SwitchAudioDriver(memory::Memory* memory, rex::thread::Semaphore* semaphore)
    : AudioDriver(memory), semaphore_(semaphore) {}

SwitchAudioDriver::~SwitchAudioDriver() {
  std::lock_guard<std::mutex> guard(frames_mutex_);
  while (!frames_unused_.empty()) {
    delete[] frames_unused_.top();
    frames_unused_.pop();
  }
  while (!frames_queued_.empty()) {
    delete[] frames_queued_.front();
    frames_queued_.pop();
  }
}

void SwitchAudioDriver::SubmitFrame(uint32_t frame_ptr) {
  // Runs inside the guest callback while it holds the global critical region:
  // copy and return, never block on the device.
  const auto input_frame = memory_->TranslateVirtual<float*>(frame_ptr);
  float* output_frame;
  {
    std::lock_guard<std::mutex> guard(frames_mutex_);
    if (frames_unused_.empty()) {
      output_frame = new float[kFrameSamples];
    } else {
      output_frame = frames_unused_.top();
      frames_unused_.pop();
    }
  }
  std::memcpy(output_frame, input_frame, kFrameSamples * sizeof(float));
  std::lock_guard<std::mutex> guard(frames_mutex_);
  frames_queued_.push(output_frame);
  g_last_submit_tick.store(armGetSystemTick(), std::memory_order_relaxed);  // mf2_nx (2026-12-16): audio_diag_stalls
}

bool SwitchAudioDriver::MixFrameInto(float* stereo_out, const StereoFold& fold, float gain,
                                     bool release) {
  float* frame;
  {
    std::lock_guard<std::mutex> guard(frames_mutex_);
    if (frames_queued_.empty()) {
      return false;
    }
    frame = frames_queued_.front();
    frames_queued_.pop();
  }
  std::array<float, kChannelSamples * 2> folded;
  conversion::sequential_6_BE_to_interleaved_2_LE(folded.data(), frame, kChannelSamples, fold,
                                                  gain);
  for (size_t i = 0; i < folded.size(); ++i) {
    stereo_out[i] += folded[i];
  }
  {
    std::lock_guard<std::mutex> guard(frames_mutex_);
    frames_unused_.push(frame);
  }
  // Exactly one release per frame really consumed: that is what lets the guest
  // render the next one. With audio_switch_pump, PumpTick requests them at a fixed rate.
  if (release) {
    auto released = semaphore_->Release(1, nullptr);
    assert_true(released);
  }
  return true;
}

size_t SwitchAudioDriver::QueuedFrames() {
  std::lock_guard<std::mutex> guard(frames_mutex_);
  return frames_queued_.size();
}

void SwitchAudioDriver::RequestFrame() {
  // The semaphore has a maximum: if the game does not serve the requests, the excess ones are lost.
  semaphore_->Release(1, nullptr);
}

/* --- system ------------------------------------------------------------------ */

struct SwitchAudioSystem::Output {
  Thread thread{};
  bool thread_created = false;
  std::atomic<bool> running{false};
  bool pump = false;  // audio_switch_pump, read when audio is opened
  size_t frames_in_queue = kTargetQueuedFrames;  // audio_switch_frames_in_queue, read when audio is opened
  // mf2_nx (2026-12-16): audio_diag_stalls, read when audio is opened, and its state (output thread only)
  bool diag = false;
  bool in_gap = false;
  uint64_t gap_from = 0;       // the last frame before the gap
  uint32_t missing_seen = 0;   // g_frames_missing at the last look
  uint32_t lines = 0;
  uint32_t silent_buffers = 0;  // the buffers in a row of the game's frames, all silent
  uint64_t silent_from = 0;     // when the first of them was mixed
  bool audout_initialized = false;
  bool audout_started = false;
  std::array<AudioOutBuffer, kBufferCount> buffers{};
  std::array<s16*, kBufferCount> samples{};
  std::array<float, kBufferSamples * 2> mix{};
};

std::unique_ptr<AudioSystem> SwitchAudioSystem::Create(
    runtime::FunctionDispatcher* function_dispatcher) {
  return std::make_unique<SwitchAudioSystem>(function_dispatcher);
}

SwitchAudioSystem::SwitchAudioSystem(runtime::FunctionDispatcher* function_dispatcher)
    : AudioSystem(function_dispatcher) {}

SwitchAudioSystem::~SwitchAudioSystem() {
  StopOutput();
}

X_STATUS SwitchAudioSystem::CreateDriver([[maybe_unused]] size_t index,
                                         rex::thread::Semaphore* semaphore,
                                         AudioDriver** out_driver) {
  assert_not_null(out_driver);
  // The device opens with the first client and then stays open, playing
  // silence while nobody renders.
  if (!output_ && !StartOutput()) {
    return X_STATUS_UNSUCCESSFUL;
  }
  auto driver = new SwitchAudioDriver(memory_, semaphore);
  {
    std::lock_guard<std::mutex> guard(drivers_mutex_);
    drivers_.push_back(driver);
  }
  *out_driver = driver;
  return X_STATUS_SUCCESS;
}

void SwitchAudioSystem::DestroyDriver(AudioDriver* driver) {
  assert_not_null(driver);
  auto switch_driver = static_cast<SwitchAudioDriver*>(driver);
  {
    std::lock_guard<std::mutex> guard(drivers_mutex_);
    drivers_.erase(std::remove(drivers_.begin(), drivers_.end(), switch_driver), drivers_.end());
  }
  delete switch_driver;
}

bool SwitchAudioSystem::StartOutput() {
  auto output = std::make_unique<Output>();
  output->pump = REXCVAR_GET(audio_switch_pump);
  output->frames_in_queue = static_cast<size_t>(std::clamp(REXCVAR_GET(audio_switch_frames_in_queue), 2, 32));
  output->diag = REXCVAR_GET(audio_diag_stalls);
  if (REXCVAR_GET(log_diagnostics)) REXLOG_INFO("SwitchAudioSystem: 187.5 Hz pump {}, {} frames queued", output->pump ? "active" : "off",
              output->frames_in_queue);

  Result rc = audoutInitialize();
  if (R_FAILED(rc)) {
    REXLOG_ERROR("SwitchAudioSystem: audoutInitialize failed: 0x{:08X}", rc);
    return false;
  }
  output->audout_initialized = true;
  if (REXCVAR_GET(log_diagnostics)) REXLOG_INFO("SwitchAudioSystem: audout {} Hz, {} channels, PCM format {}",
              audoutGetSampleRate(), audoutGetChannelCount(), int(audoutGetPcmFormat()));
  if (audoutGetSampleRate() != 48000 || audoutGetChannelCount() != 2 ||
      audoutGetPcmFormat() != PcmFormat_Int16) {
    REXLOG_ERROR("SwitchAudioSystem: unexpected audout format");
    audoutExit();
    return false;
  }

  for (size_t i = 0; i < kBufferCount; ++i) {
    output->samples[i] = static_cast<s16*>(std::aligned_alloc(0x1000, kBufferAllocBytes));
    if (!output->samples[i]) {
      REXLOG_ERROR("SwitchAudioSystem: out of memory for audio buffers");
      output_ = std::move(output);
      StopOutput();
      return false;
    }
    std::memset(output->samples[i], 0, kBufferAllocBytes);
    AudioOutBuffer& buffer = output->buffers[i];
    buffer.next = nullptr;
    buffer.buffer = output->samples[i];
    buffer.buffer_size = kBufferAllocBytes;
    buffer.data_size = kBufferBytes;
    buffer.data_offset = 0;
  }

  rc = audoutStartAudioOut();
  if (R_FAILED(rc)) {
    REXLOG_ERROR("SwitchAudioSystem: audoutStartAudioOut failed: 0x{:08X}", rc);
    output_ = std::move(output);
    StopOutput();
    return false;
  }
  output->audout_started = true;

  output_ = std::move(output);
  output_->running = true;
  rc = threadCreate(
      &output_->thread,
      [](void* arg) { static_cast<SwitchAudioSystem*>(arg)->OutputThreadMain(); }, this, nullptr,
      kOutputThreadStack, kOutputThreadPriority, -2);
  if (R_FAILED(rc)) {
    REXLOG_ERROR("SwitchAudioSystem: threadCreate failed: 0x{:08X}", rc);
    output_->running = false;
    StopOutput();
    return false;
  }
  output_->thread_created = true;
  rc = threadStart(&output_->thread);
  if (R_FAILED(rc)) {
    REXLOG_ERROR("SwitchAudioSystem: threadStart failed: 0x{:08X}", rc);
    output_->running = false;
    StopOutput();
    return false;
  }
  return true;
}

void SwitchAudioSystem::StopOutput() {
  if (!output_) {
    return;
  }
  output_->running = false;
  if (output_->thread_created) {
    threadWaitForExit(&output_->thread);
    threadClose(&output_->thread);
  }
  if (output_->audout_started) {
    audoutStopAudioOut();
  }
  if (output_->audout_initialized) {
    audoutExit();
  }
  for (s16* samples : output_->samples) {
    std::free(samples);
  }
  output_.reset();
}

void SwitchAudioSystem::FillAndAppend(size_t buffer_index) {
  Output& output = *output_;
  XmaDiagReport();  // mf2 (2026-10-21)
  output.mix.fill(0.0f);
  // Snapshot once, so a change mid-buffer cannot split it across two mixes.
  const StereoFold fold = GetStereoFold();
  const float gain = GetOutputGain();
  uint32_t frames_mixed = 0;
  uint32_t frames_missing = 0;
  {
    std::lock_guard<std::mutex> guard(drivers_mutex_);
    for (uint32_t frame = 0; frame < kFramesPerBuffer; ++frame) {
      float* out = output.mix.data() + frame * SwitchAudioDriver::kChannelSamples * 2;
      for (SwitchAudioDriver* driver : drivers_) {
        // A client with nothing queued contributes silence and gets no
        // release, exactly as the SDL driver does on underrun.
        if (driver->MixFrameInto(out, fold, gain, !output.pump)) {
          ++frames_mixed;
        } else {
          ++frames_missing;
        }
      }
    }
  }
  s16* samples = output.samples[buffer_index];
  bool pcm_nonzero = false;
  // How much the mix saturates before it is clipped (the crackling in handheld mode). Counting only.
  float pico = 0.0f;
  uint32_t saturated = 0;
  if (REXCVAR_GET(audio_mute)) {
    std::memset(samples, 0, kBufferBytes);
  } else {
    for (size_t i = 0; i < output.mix.size(); ++i) {
      const float value = std::isfinite(output.mix[i]) ? output.mix[i] : 0.0f;
      const float magnitude = std::fabs(value);
      pico = std::max(pico, magnitude);
      saturated += magnitude > 1.0f ? 1 : 0;
      samples[i] = static_cast<s16>(std::lrint(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
      pcm_nonzero |= samples[i] != 0;
    }
  }
  // mf2_nx (2026-12-16, audio_diag_stalls): a stretch of silence in the frames the game delivered.
  if (output.diag && !REXCVAR_GET(audio_mute)) {
    if (!pcm_nonzero && frames_mixed != 0) {
      if (output.silent_buffers++ == 0)
        output.silent_from = armGetSystemTick();
    } else if (output.silent_buffers != 0) {
      const uint64_t ns = uint64_t(output.silent_buffers) * kBufferSamples * 1'000'000'000ull / 48000;
      if (ns >= kDiagSilenceNs && output.lines < kDiagLines) {
        ++output.lines;
        REXLOG_INFO("[audio] {:.0f} ms of silence in the game's frames ({} buffers in a row, every sample 0; began "
                    "{:.0f} ms ago, the sound back now)",
                    double(ns) / 1e6, output.silent_buffers,
                    double(armTicksToNs(armGetSystemTick() - output.silent_from)) / 1e6);
      }
      output.silent_buffers = 0;
    }
  }
  RexSwitchPerfAdd(21, saturated);
  RexSwitchPerfAdd(22, pico >= 0.98f ? 1 : 0);
  RexSwitchPerfMax(23, static_cast<u64>(std::min(pico, 100.0f) * 10000.0f));
  output.buffers[buffer_index].data_size = kBufferBytes;
  output.buffers[buffer_index].data_offset = 0;
  Result rc = audoutAppendAudioOutBuffer(&output.buffers[buffer_index]);
  RexSwitchPerfAdd(24, frames_mixed);
  RexSwitchPerfAdd(25, frames_missing);
  if (frames_missing != 0)
    g_frames_missing.fetch_add(frames_missing, std::memory_order_relaxed);  // mf2_nx (2026-12-16)
  if (R_SUCCEEDED(rc)) {
    RexSwitchPerfAdd(26, pcm_nonzero ? 1 : 0);
    RexSwitchPerfAdd(27, 1);
  }
  if (R_FAILED(rc)) {
    REXLOG_ERROR("SwitchAudioSystem: audoutAppendAudioOutBuffer failed: 0x{:08X}", rc);
  }
}

void SwitchAudioSystem::PumpTick() {
  std::lock_guard<std::mutex> guard(drivers_mutex_);
  for (SwitchAudioDriver* driver : drivers_) {
    const size_t queued = driver->QueuedFrames();
    if (queued <= output_->frames_in_queue) {
      driver->RequestFrame();
    }
    if (queued < kMinQueuedFrames) {
      driver->RequestFrame();  // the queue has emptied: one more to catch up
    }
  }
}

// mf2_nx (2026-12-16, audio_diag_stalls): output thread, at each pump tick.
void SwitchAudioSystem::DiagStallsTick() {
  Output& output = *output_;
  const uint64_t last = g_last_submit_tick.load(std::memory_order_relaxed);
  if (last == 0)
    return;
  const uint64_t now = armGetSystemTick();
  const uint32_t missing = g_frames_missing.load(std::memory_order_relaxed);
  size_t queued = 0;
  {
    std::lock_guard<std::mutex> guard(drivers_mutex_);
    for (SwitchAudioDriver* driver : drivers_)
      queued += driver->QueuedFrames();
  }
  if (!output.in_gap) {
    if (now - last >= armNsToTicks(kDiagGapNs)) {
      output.in_gap = true;
      output.gap_from = last;
      if (RexAudioStallDump)
        RexAudioStallDump(uint32_t(armTicksToNs(now - last) / 1'000'000));
    } else if (missing != output.missing_seen && output.lines < kDiagLines) {
      ++output.lines;
      REXLOG_INFO("[audio] the output was short of {} frames (the last frame from the game {:.1f} ms ago, {} queued)",
                  missing - output.missing_seen, double(armTicksToNs(now - last)) / 1e6, queued);
      output.missing_seen = missing;
    }
    return;
  }
  if (last == output.gap_from)
    return;  // the gap goes on
  output.in_gap = false;
  if (output.lines < kDiagLines) {
    ++output.lines;
    REXLOG_INFO("[audio] the game delivered no frame for {:.1f} ms; the output was short of {} frames since the last "
                "line ({} queued now)",
                double(armTicksToNs(last - output.gap_from)) / 1e6, missing - output.missing_seen, queued);
  }
  output.missing_seen = missing;
}

void SwitchAudioSystem::OutputThreadMain() {
  Output& output = *output_;
  // mf2 (2026-12-06, from FNXF XIII-2's 2026-11-19): threadCreate's -2 puts this thread on the process's default
  // core, core 0, where it runs above the game's main thread (0x2B against 0x3B). audio_output_thread_cores gives it
  // other cores.
  if (const int mask = REXCVAR_GET(audio_output_thread_cores) & 0x7; mask != 0) {
    const int preferred = 31 - __builtin_clz(unsigned(mask));
    const bool ok = R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, preferred, u32(mask)));
    REXLOG_INFO("SwitchAudioSystem: output thread on cores mask 0x{:X}, preferred {}{}", mask, preferred,
                ok ? "" : " (NOT accepted)");
  }
  for (size_t i = 0; i < kBufferCount; ++i) {
    FillAndAppend(i);
  }
  const u64 interval = armNsToTicks(kPumpIntervalNs);
  u64 deadline = armGetSystemTick() + interval;
  while (output.running.load(std::memory_order_relaxed)) {
    u64 timeout_ns = kWaitTimeoutNs;
    if (output.pump) {
      const u64 now = armGetSystemTick();
      if (now >= deadline) {
        PumpTick();
        if (output.diag)
          DiagStallsTick();
        deadline += interval;
        if (now >= deadline) {
          deadline = now + interval;  // more than one tick late: no catch-up burst
        }
        continue;
      }
      timeout_ns = armTicksToNs(deadline - now);  // at most until the next deadline
    }
    AudioOutBuffer* released = nullptr;
    u32 released_count = 0;
    Result rc = audoutWaitPlayFinish(&released, &released_count, timeout_ns);
    // libnx hands back one released buffer per call; drain the rest so none is
    // left out of the rotation.
    while (R_SUCCEEDED(rc) && released && released_count) {
      const ptrdiff_t index = released - output.buffers.data();
      if (index >= 0 && index < ptrdiff_t(kBufferCount)) {
        FillAndAppend(size_t(index));
      }
      released = nullptr;
      released_count = 0;
      rc = audoutGetReleasedAudioOutBuffer(&released, &released_count);
    }
  }
}

}  // namespace rex::audio::nx
