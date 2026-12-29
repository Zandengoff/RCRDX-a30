/* rcr_audio.c -- PCM ring buffer + the host SDL2/ALSA playback device.
 *
 * The engine's audio path on Android is the static SDL2's AudioTrack
 * backend: the game decodes its .bap packs (music, SFX, the chiptune radio
 * stations -- the lib carries a full module-tracker "AudioTrack" engine with
 * g_AT_* mixing globals) into PCM and pushes it through
 * Android_JNI_WriteAudioBuffer, which JNI-writes an android.media.AudioTrack.
 * On this host there is no AudioTrack; rcr_java.c answers the AudioTrack
 * class instead and hands every write() here. This module owns the ring and
 * the device that drains it to ALSA through the device SDL2.
 *
 * First cut (2026-12-20): the exact JNI call sequence inside
 * Android_JNI_WriteAudioBuffer was not fully decoded, so if the engine's
 * PCM does not arrive through AudioTrack.write the device log will show the
 * unhandled JNI calls and the bridge moves here (Phase 3 on hardware).
 */
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "a30.h"
#include "util.h"

/* The engine's SDL audio device asks for 48000 Hz, 16-bit, mono (its
 * SDLActivity.audioInit(48000, is16Bit=1, isStereo=0, 2048) call; see
 * rcr_java.c).  The ring and the SDL device use exactly that format, so the
 * 2048-sample buffers the engine pushes are copied through untouched. */
#define RCR_AUDIO_RATE 48000u
#define RCR_AUDIO_CH 1
/* Low-latency ring.  The engine produces 2048-frame chunks (42.7 ms); a 1 s
 * ring let its audio thread run nearly a full second ahead of the device,
 * which made SFX/menu sounds arrive very late.  3072 frames (64 ms) holds
 * 1.5 chunks: just enough headroom to avoid underruns while keeping the
 * buffered delay down to ~20-60 ms. */
#define RCR_RING_FRAMES 3072u
#define RCR_RING_BYTES ((size_t)RCR_RING_FRAMES * RCR_AUDIO_CH * 2)

static int16_t g_ring[RCR_RING_FRAMES * RCR_AUDIO_CH];
static size_t g_ring_head, g_ring_count; /* frames */
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_space_cond = PTHREAD_COND_INITIALIZER;

static SDL_AudioDeviceID g_dev;
static volatile int g_audio_running;
static volatile int g_paused;
static unsigned long g_writes, g_dropped_frames, g_underruns;

unsigned rcr_audio_rate(void) { return RCR_AUDIO_RATE; }

int rcr_audio_write(const void *pcm, int bytes) {
  if (!pcm || bytes <= 0)
    return 0;
  size_t frames = (size_t)bytes / (size_t)(2 * RCR_AUDIO_CH);
  if (!frames)
    return 0;
  const int16_t *src = (const int16_t *)pcm;
  int wrote = 0;
  pthread_mutex_lock(&g_lock);
  g_writes++;
  if (g_paused) {
    pthread_mutex_unlock(&g_lock);
    return (int)bytes;
  }
  /* The engine's SDL 2.0.4 Android audio backend relies on the blocking
   * Java AudioTrack.write to pace its audio thread (SDL_AudioWaitDevice_Default
   * is a no-op).  Our ring write is the analog: block until the device has
   * drained enough frames to take this buffer.  Bounded waits keep a paused
   * or dead device from hanging the engine's audio thread forever. */
  if (frames <= RCR_RING_FRAMES) {
    int waits = 0;
    while (!g_paused && g_audio_running &&
           frames > RCR_RING_FRAMES - g_ring_count && waits < 50) {
      struct timespec ts;
      clock_gettime(CLOCK_REALTIME, &ts);
      ts.tv_nsec += 20 * 1000 * 1000; /* 20 ms slice */
      if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
      }
      pthread_cond_timedwait(&g_space_cond, &g_lock, &ts);
      waits++;
    }
  }
  size_t free_frames = RCR_RING_FRAMES - g_ring_count;
  if (frames > free_frames) {
    /* Overflow: drop the oldest frames so the output stays live. */
    size_t drop = frames - free_frames;
    g_ring_head = (g_ring_head + drop) % RCR_RING_FRAMES;
    g_ring_count -= drop;
    g_dropped_frames += drop;
    if ((g_writes & 0x3ff) == 0)
      rcr_log("[audio] ring overflow: dropped %lu frames so far", g_dropped_frames);
  }
  /* Write at (head + count) and wrap at the END OF THE BUFFER, not at
   * "free space": first = frames that fit before g_ring[RCR_RING_FRAMES].
   * (Using RCR_RING_FRAMES - count here wrote past the array end whenever the
   * ring was not full but its write position neared the end -- a heap
   * overflow after about a second of audio.) */
  size_t start = (g_ring_head + g_ring_count) % RCR_RING_FRAMES;
  size_t first = RCR_RING_FRAMES - start;
  if (first > frames)
    first = frames;
  memcpy(g_ring + start * RCR_AUDIO_CH, src, first * RCR_AUDIO_CH * 2);
  if (first < frames) {
    memcpy(g_ring, src + first * RCR_AUDIO_CH,
           (frames - first) * RCR_AUDIO_CH * 2);
  }
  g_ring_count += frames;
  wrote = (int)(frames * RCR_AUDIO_CH * 2);
  pthread_mutex_unlock(&g_lock);
  return wrote;
}

static void audio_callback(void *userdata, Uint8 *stream, int len) {
  (void)userdata;
  size_t want = (size_t)len;
  memset(stream, 0, want);
  if (!g_audio_running || g_paused)
    return;
  pthread_mutex_lock(&g_lock);
  size_t frames = want / (2 * RCR_AUDIO_CH);
  if (g_ring_count < frames) {
    frames = g_ring_count;
    g_underruns++;
    if ((g_underruns & 0xff) == 1)
      rcr_log("[audio] underrun #%lu (%lu frames buffered)", g_underruns,
              (unsigned long)g_ring_count);
  }
  size_t n1 = frames;
  size_t tail = RCR_RING_FRAMES - g_ring_head;
  if (n1 > tail)
    n1 = tail;
  memcpy(stream, g_ring + g_ring_head * RCR_AUDIO_CH, n1 * RCR_AUDIO_CH * 2);
  if (frames > n1)
    memcpy(stream + n1 * RCR_AUDIO_CH * 2, g_ring,
           (frames - n1) * RCR_AUDIO_CH * 2);
  g_ring_head = (g_ring_head + frames) % RCR_RING_FRAMES;
  g_ring_count -= frames;
  pthread_cond_broadcast(&g_space_cond);
  pthread_mutex_unlock(&g_lock);
}

int rcr_audio_start(void) {
  if (g_dev)
    return 1;
  SDL_AudioSpec want, have;
  memset(&want, 0, sizeof want);
  want.freq = RCR_AUDIO_RATE;
  want.format = AUDIO_S16SYS;
  want.channels = RCR_AUDIO_CH;
  want.samples = 512;
  want.callback = audio_callback;
  want.userdata = NULL;

  g_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have,
                              SDL_AUDIO_ALLOW_FREQUENCY_CHANGE |
                                  SDL_AUDIO_ALLOW_SAMPLES_CHANGE);
  if (!g_dev) {
    rcr_log("[audio] SDL_OpenAudioDevice failed: %s", SDL_GetError());
    return 0;
  }
  if (have.format != AUDIO_S16SYS || have.channels != RCR_AUDIO_CH) {
    rcr_log("[audio] device returned format=0x%x channels=%d; need S16 stereo",
            (unsigned)have.format, (int)have.channels);
    SDL_CloseAudioDevice(g_dev);
    g_dev = 0;
    return 0;
  }
  pthread_mutex_lock(&g_lock);
  g_ring_head = g_ring_count = 0;
  pthread_mutex_unlock(&g_lock);
  g_paused = 0;
  g_audio_running = 1;
  SDL_PauseAudioDevice(g_dev, 0);
  rcr_log("[audio] device up: %d Hz %d ch samples=%d (ring %lu frames, %lu bytes)",
          (int)have.freq, (int)have.channels, (int)have.samples,
          (unsigned long)RCR_RING_FRAMES, (unsigned long)RCR_RING_BYTES);
  return 1;
}

void rcr_audio_stop(void) {
  g_audio_running = 0;
  if (g_dev) {
    SDL_PauseAudioDevice(g_dev, 1);
    SDL_CloseAudioDevice(g_dev);
    g_dev = 0;
  }
  rcr_log("[audio] stopped after %lu writes, %lu dropped frames, %lu underruns",
          g_writes, g_dropped_frames, g_underruns);
}

void rcr_audio_pause(int paused) {
  g_paused = paused;
  if (g_dev)
    SDL_PauseAudioDevice(g_dev, paused ? 1 : 0);
  rcr_log("[audio] %s", paused ? "paused" : "resumed");
}