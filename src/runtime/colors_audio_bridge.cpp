// ColorsRecomp: host bridge for the module-side game-audio HLE mixer.
//
// The module decodes the game's ADX/ADPCM audio and mixes it at 48 kHz on the
// guest CPU thread.  It hands interleaved little-endian stereo PCM here; the
// bridge converts to Dolphin's big-endian RL streaming-mixer format and queues
// it on the sound stream.  Keeping this in the runtime executable lets the
// module stay free of Dolphin/audio-backend dependencies.

#include "AudioCommon/Mixer.h"
#include "AudioCommon/SoundStream.h"
#include "Core/System.h"
#include "Core/HW/MemoryInterface.h"
#include "Core/CoreTiming.h"
#include "Core/PowerPC/StaticRecomp/StaticRecompCore.h"

#include <atomic>
#include <cstdint>

#if defined(_WIN32)
#define COLORS_AUDIO_EXPORT __declspec(dllexport)
#else
#define COLORS_AUDIO_EXPORT __attribute__((visibility("default")))
#endif

namespace
{
std::atomic<bool> s_rate_initialised{false};
std::atomic<unsigned int> s_screen_width{0};
std::atomic<unsigned int> s_screen_height{0};

inline std::uint16_t Swap16(std::uint16_t v)
{
  return static_cast<std::uint16_t>((v >> 8) | (v << 8));
}
}  // namespace

extern "C" COLORS_AUDIO_EXPORT void colors_runtime_audio_hle_submit(
    const std::int16_t* interleaved_lr, unsigned int frames)
{
  if (!interleaved_lr || frames == 0)
    return;

  Core::System& system = Core::System::GetInstance();
  SoundStream* stream = system.GetSoundStream();
  if (!stream)
    return;
  Mixer* mixer = stream->GetMixer();
  if (!mixer)
    return;

  if (!s_rate_initialised.exchange(true, std::memory_order_relaxed))
  {
    // Our HLE mixer always produces 48 kHz stereo and is independent of the
    // emulated AI/DSP rate the original middleware may configure.
    mixer->SetStreamInputSampleRateDivisor(Mixer::FIXED_SAMPLE_RATE_DIVIDEND / 48000);
  }
  // The game writes AI_VOLUME for the original streaming path (often leaving
  // it at zero because its music runs through the DSP).  Keep the streaming
  // mixer's own gain open for our HLE samples.
  mixer->SetStreamingVolume(0xff, 0xff);

  // Dolphin's Mixer::PushStreamingSamples expects big-endian RL ordered stereo
  // samples.  The input is host-endian interleaved LR.
  constexpr unsigned int kChunk = 512;
  std::int16_t buf[kChunk * 2];
  unsigned int done = 0;
  while (done < frames)
  {
    unsigned int n = frames - done;
    if (n > kChunk)
      n = kChunk;
    const std::int16_t* src = interleaved_lr + static_cast<std::size_t>(done) * 2;
    for (unsigned int i = 0; i < n; ++i)
    {
      const std::uint16_t l = static_cast<std::uint16_t>(src[i * 2 + 0]);
      const std::uint16_t r = static_cast<std::uint16_t>(src[i * 2 + 1]);
      buf[i * 2 + 0] = static_cast<std::int16_t>(Swap16(r));
      buf[i * 2 + 1] = static_cast<std::int16_t>(Swap16(l));
    }
    mixer->PushStreamingSamples(buf, n);
    done += n;
  }
}

extern "C" unsigned long long colors_runtime_hle_virtual_ticks(void);

extern "C" COLORS_AUDIO_EXPORT unsigned long long colors_runtime_audio_hle_ticks(void)
{
  // When the runtime's delta-time clock is active it advances at wall-clock
  // speed regardless of the guest field rate, keeping HLE audio/movie playback
  // synchronized and smoothly paced both below and above 60 Hz.
  const unsigned long long virtual_ticks = colors_runtime_hle_virtual_ticks();
  if (virtual_ticks != 0)
    return virtual_ticks;
  return static_cast<unsigned long long>(
      Core::System::GetInstance().GetCoreTiming().GetTicks());
}

extern "C" COLORS_AUDIO_EXPORT void colors_runtime_audio_hle_active(unsigned int active)
{
  (void)active;
  // The streaming mixer path is independent of the emulated DSP; nothing to
  // toggle in the backend.  The symbol exists so the module can verify the
  // bridge is present.
}

extern "C" COLORS_AUDIO_EXPORT void colors_runtime_gx_write_bytes(
    CPUState* cpu, const unsigned char* data, unsigned int len)
{
  StaticRecompCore::HookExternalWriteGxBytes(cpu, data, len);
}

extern "C" COLORS_AUDIO_EXPORT unsigned short colors_runtime_mi_read16(unsigned int offset)
{
  return Core::System::GetInstance().GetMemoryInterface().FastRead16(offset);
}

extern "C" COLORS_AUDIO_EXPORT void colors_runtime_mi_write16(unsigned int offset,
                                                             unsigned short value)
{
  Core::System::GetInstance().GetMemoryInterface().FastWrite16(offset, value);
}

extern "C" COLORS_AUDIO_EXPORT unsigned int colors_runtime_mi_timer7(void)
{
  return Core::System::GetInstance().GetMemoryInterface().FastReadTimerPacked(7u);
}

extern "C" COLORS_AUDIO_EXPORT void colors_runtime_update_screen_size(
    unsigned int width, unsigned int height)
{
  s_screen_width.store(width, std::memory_order_relaxed);
  s_screen_height.store(height, std::memory_order_relaxed);
}

extern "C" COLORS_AUDIO_EXPORT int colors_runtime_screen_size(
    unsigned int* width, unsigned int* height)
{
  if (!width || !height)
    return 0;
  const unsigned int w = s_screen_width.load(std::memory_order_relaxed);
  const unsigned int h = s_screen_height.load(std::memory_order_relaxed);
  if (w == 0u || h == 0u)
    return 0;
  *width = w;
  *height = h;
  return 1;
}
