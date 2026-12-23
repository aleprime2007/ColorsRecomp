// ColorsRecomp: native SFD movie playback HLE.
//
// See movie_hle.h for the overview.  The implementation handles the small
// MWSFD surface used by Sonic Colors' CMoviePlayer:
//   * creation/status/pause/stop calls
//   * filename playback (SFW/MPEG-1 Program Stream with CRI ADX audio)
//   * frame delivery into the game's GX RGBA8 (tiled) output texture
//   * native ADX decoding mixed through audio_hle.c
//
// The MPEG-1 video decoder is the public-domain/MIT pl_mpeg single-header
// implementation vendored as pl_mpeg.h (extended for the TMPGEnc Sofdec
// DC-precision variant used by these movies).  Audio packets are standard
// CRI ADX frames carried after each MPEG-1 PES header in the 2048-byte SFD
// packs; the first audio packet also carries the 0x120-byte ADX header.

#include "movie_hle.h"
#include "audio_hle.h"

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE4_1__)
#include <tmmintrin.h>
#include <smmintrin.h>
#endif

#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"

#define MV_TICKS_PER_SECOND 729000000.0
#define MV_MAX_SLOTS 8
#define MV_HANDLE_BASE 0x4D560001u
#define MV_PATH_MAX 1024

typedef struct MvSlot
{
  bool used;
  int status; // 0 stopped, 2 playing/active, 3 ended, 4 error
  bool paused;
  bool frame_ready;
  plm_t* plm;
  double fps;
  u64 frame_period_ticks;
  int width;
  int height;
  int out_w;
  int out_h;
  int vol_db;
  int audio_ch;
  int sync_mode;
  u64 start_tick;
  u64 next_due_tick;
  u64 paused_accum;
  u64 pause_start_tick;
  bool pause_active;
  u32 frame_id;
  plm_frame_t cur_frame;
  u32 duration_ms;

  // CRI ADX movie soundtrack decoder.
  FILE* afile;
  bool adx_ready;
  bool audio_eof;
  u32 adx_rate;
  int adx_ch;
  int adx_coef1;
  int adx_coef2;
  int adx_s1[2];
  int adx_s2[2];
  s16 adx_pcm[2][32];
  int adx_pos;
  u32 adx_samples_decoded;
  u32 adx_total_samples;
  u8 adx_pkt[2048];
  u32 adx_pkt_len;
  u32 adx_pkt_pos;
  int adx_frame_bytes;
  double audio_frac;
  double audio_step;
  double audio_gain;
  bool have_cur;
  bool have_next;
  s16 cur_l, cur_r, next_l, next_r;
} MvSlot;

static MvSlot g_slots[MV_MAX_SLOTS];
static int g_mv_trace = -1;

static void mv_trace(const char* fmt, ...)
{
  if (g_mv_trace < 0)
  {
    const char* v = getenv("COLORS_MOVIE_HLE_TRACE");
    g_mv_trace = (v && *v && *v != '0') ? 1 : 0;
  }
  if (!g_mv_trace)
    return;
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
}

// ---------------------------------------------------------------------------
// Guest memory / path helpers.
// ---------------------------------------------------------------------------

static inline u8* mv_ptr(CPUState* cpu, u32 addr, u32 len)
{
  if (!cpu || !len)
    return NULL;
  if ((addr & 0x80000000u) != 0u)
  {
    const u32 off = addr & 0x3FFFFFFFu;
    if ((u64)off + len <= cpu->ram_size)
      return cpu->ram ? cpu->ram + off : NULL;
    if (cpu->exram && off >= 0x10000000u &&
        (u64)(off - 0x10000000u) + len <= cpu->exram_size)
    {
      if (__builtin_expect(cpu->exram == cpu->ram + 0x10000000u, 1))
        return cpu->ram ? cpu->ram + off : NULL;
      return cpu->exram + (off - 0x10000000u);
    }
  }
  return NULL;
}

static inline u32 mv_rb32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static inline u16 mv_rb16(const u8* p)
{
  return (u16)(((u16)p[0] << 8) | p[1]);
}

static bool mv_guest_write32(CPUState* cpu, u32 addr, u32 value)
{
  u8* p = mv_ptr(cpu, addr, 4u);
  if (!p)
    return false;
  p[0] = (u8)(value >> 24);
  p[1] = (u8)(value >> 16);
  p[2] = (u8)(value >> 8);
  p[3] = (u8)value;
  return true;
}

static bool mv_guest_read_string(CPUState* cpu, u32 addr, char* out, size_t cap)
{
  if (!out || cap == 0)
    return false;
  out[0] = 0;
  if (!addr)
    return false;
  for (size_t i = 0; i + 1 < cap; ++i)
  {
    const u8* p = mv_ptr(cpu, addr + (u32)i, 1u);
    if (!p)
      return i != 0;
    const u8 c = *p;
    if (c == 0)
      return i != 0;
    out[i] = (char)c;
    out[i + 1] = 0;
  }
  return true;
}

static bool mv_file_exists(const char* path)
{
  if (!path || !*path)
    return false;
  FILE* f = fopen(path, "rb");
  if (!f)
    return false;
  fclose(f);
  return true;
}

static const char* mv_game_root(void)
{
  static char root[MV_PATH_MAX];
  static bool init;
  if (!init)
  {
    const char* env = getenv("COLORS_GAME_ROOT");
    if (!env || !*env)
      env = "game";
    snprintf(root, sizeof(root), "%s", env);
    size_t n = strlen(root);
    while (n > 1 && (root[n - 1] == '/' || root[n - 1] == '\\'))
      root[--n] = 0;
    init = true;
  }
  return root;
}

static bool mv_resolve_path(const char* relative, char* out, size_t cap)
{
  if (!relative || !*relative || !out || cap == 0)
    return false;
  if (relative[0] == '/' ||
      (((relative[0] >= 'A' && relative[0] <= 'Z') ||
        (relative[0] >= 'a' && relative[0] <= 'z')) &&
       relative[1] == ':'))
  {
    if (mv_file_exists(relative))
    {
      snprintf(out, cap, "%s", relative);
      return true;
    }
    return false;
  }
  char rel[MV_PATH_MAX];
  size_t j = 0;
  const char* p = relative;
  while (*p == '/' || *p == '\\')
    ++p;
  while (*p && j + 1 < sizeof(rel))
  {
    char c = *p++;
    if (c == '\\')
      c = '/';
    if (c == '/' && (j == 0 || rel[j - 1] == '/'))
      continue;
    rel[j++] = c;
  }
  rel[j] = 0;
  if (!rel[0])
    return false;

  char cand[MV_PATH_MAX];
  const char* root = mv_game_root();
  const char* fmts[4] = {"%s", "%s/%s", "%s/files/%s", "%s/files/sonic2010/%s"};
  for (int i = 0; i < 4; ++i)
  {
    if (i == 0)
      snprintf(cand, sizeof(cand), "%s", rel);
    else
      snprintf(cand, sizeof(cand), fmts[i], root, rel);
    if (mv_file_exists(cand))
    {
      snprintf(out, cap, "%s", cand);
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Timing helpers.
// ---------------------------------------------------------------------------

static u64 mv_now_ticks(CPUState* cpu)
{
  const u64 t = colors_audio_hle_current_ticks();
  if (t)
    return t;
  if (!cpu)
    return 0;
  // cpu->timebase is derived from the CoreTiming base; scale it back to the
  // 729 MHz tick domain if the runtime bridge is unavailable.
  return (u64)cpu->timebase * 12ull;
}

static u64 mv_media_ticks(MvSlot* s, u64 now)
{
  if (now <= s->start_tick)
    return 0;
  u64 elapsed = now - s->start_tick;
  u64 pause_total = s->paused_accum;
  if (s->pause_active && now > s->pause_start_tick)
    pause_total += now - s->pause_start_tick;
  if (elapsed <= pause_total)
    return 0;
  return elapsed - pause_total;
}

// ---------------------------------------------------------------------------
// Slot / handle management.
// ---------------------------------------------------------------------------

static MvSlot* mv_slot_from_handle(u32 handle)
{
  if (handle < MV_HANDLE_BASE || handle >= MV_HANDLE_BASE + MV_MAX_SLOTS)
    return NULL;
  const u32 idx = handle - MV_HANDLE_BASE;
  MvSlot* s = &g_slots[idx];
  return s->used ? s : NULL;
}

static MvSlot* mv_slot_create(void)
{
  for (u32 i = 0; i < MV_MAX_SLOTS; ++i)
  {
    if (!g_slots[i].used)
    {
      memset(&g_slots[i], 0, sizeof(g_slots[i]));
      g_slots[i].used = true;
      g_slots[i].width = 640;
      g_slots[i].height = 480;
      g_slots[i].out_w = 640;
      g_slots[i].out_h = 480;
      g_slots[i].fps = 30000.0 / 1001.0;
      g_slots[i].duration_ms = 1;
      return &g_slots[i];
    }
  }
  return NULL;
}

static void mv_audio_close(MvSlot* s)
{
  if (s->afile)
  {
    fclose(s->afile);
    s->afile = NULL;
  }
  s->adx_ready = false;
  s->audio_eof = false;
  s->adx_pkt_len = 0;
  s->adx_pkt_pos = 0;
  s->adx_pos = 32;
  s->adx_samples_decoded = 0;
  s->adx_total_samples = 0;
  s->have_cur = false;
  s->have_next = false;
  s->audio_frac = 0.0;
  s->audio_step = 1.0;
}

static void mv_slot_stop(MvSlot* s)
{
  if (!s)
    return;
  if (s->plm)
  {
    plm_destroy(s->plm);
    s->plm = NULL;
  }
  mv_audio_close(s);
  s->status = 0;
  s->paused = false;
  s->pause_active = false;
  s->frame_ready = false;
  s->frame_id = 0;
  memset(&s->cur_frame, 0, sizeof(s->cur_frame));
}

// ---------------------------------------------------------------------------
// ADX audio decoding.
// ---------------------------------------------------------------------------

static void mv_adx_coeffs(u32 cutoff, u32 rate, int* c1, int* c2)
{
  if (rate == 0)
    rate = 48000;
  const double x = (double)cutoff;
  const double y = (double)rate;
  const double z = cos(2.0 * 3.14159265358979323846 * x / y);
  const double a = 1.4142135623730951 - z;
  const double b = 1.4142135623730951 - 1.0;
  const double c = (a - sqrt((a + b) * (a - b))) / b;
  *c1 = (int)lrint(c * 8192.0);
  *c2 = (int)lrint(-(c * c) * 4096.0);
}

static bool mv_audio_load_packet(MvSlot* s)
{
  if (!s->afile)
    return false;
  u8 block[2048];
  for (;;)
  {
    if (fread(block, 1, sizeof(block), s->afile) != sizeof(block))
    {
      s->audio_eof = true;
      return false;
    }
    u32 pos = 0;
    while (pos + 6u <= sizeof(block))
    {
      if (block[pos] == 0 && block[pos + 1] == 0 && block[pos + 2] == 1)
      {
        const u8 code = block[pos + 3];
        if (code == 0xBA)
        {
          pos += 12u;
          continue;
        }
        if (code == 0xB9)
          break;
        const u32 len = ((u32)block[pos + 4] << 8) | block[pos + 5];
        const u32 body_pos = pos + 6u;
        u32 avail = len;
        if (body_pos + avail > sizeof(block))
          avail = (u32)sizeof(block) - body_pos;
        if (code == 0xC0)
        {
          // MPEG-1 PES header: optional 0xFF stuffing, optional 2-byte
          // STD buffer, then a 0x0F byte or a 5/10-byte PTS/DTS field.
          const u8* body = block + body_pos;
          u32 off = 0;
          while (off < avail && body[off] == 0xFF && off < 16u)
            ++off;
          if (off < avail && (body[off] & 0xC0u) == 0x40u)
            off += 2u;
          if (off < avail)
          {
            const u8 marker = (u8)(body[off] & 0xF0u);
            if (marker == 0x20u)
              off += 5u;
            else if (marker == 0x30u)
              off += 10u;
            else if (body[off] == 0x0Fu)
              off += 1u;
          }
          if (off >= avail)
          {
            pos = body_pos + avail;
            continue;
          }
          const u8* payload = body + off;
          u32 plen_avail = avail - off;
          u32 data_off = 0;
          if (!s->adx_ready)
          {
            if (plen_avail < 24u ||
                payload[0] != 0x80u || payload[1] != 0x00u ||
                payload[4] != 3u || payload[5] != 18u || payload[6] != 4u)
            {
              pos = body_pos + avail;
              continue;
            }
            const u32 hdr = (u32)mv_rb16(payload + 2) + 4u;
            if (hdr < 8u || hdr > plen_avail)
            {
              pos = body_pos + avail;
              continue;
            }
            int ch = payload[7];
            if (ch < 1 || ch > 2)
            {
              pos = body_pos + avail;
              continue;
            }
            u32 rate = mv_rb32(payload + 8);
            if (rate == 0)
              rate = 32000;
            const u32 nsamp = mv_rb32(payload + 12);
            const u32 cutoff = mv_rb16(payload + 16);
            s->adx_ch = ch;
            s->adx_rate = rate;
            s->adx_total_samples = nsamp;
            s->adx_frame_bytes = 18 * ch;
            mv_adx_coeffs(cutoff, rate, &s->adx_coef1, &s->adx_coef2);
            s->adx_s1[0] = s->adx_s1[1] = 0;
            s->adx_s2[0] = s->adx_s2[1] = 0;
            memset(s->adx_pcm, 0, sizeof(s->adx_pcm));
            s->adx_pos = 32;
            s->adx_samples_decoded = 0;
            s->audio_step = (double)rate / 48000.0;
            s->audio_frac = 0.0;
            s->have_cur = false;
            s->have_next = false;
            s->audio_gain = 0.72 * pow(10.0, (double)s->vol_db / 20.0);
            s->adx_ready = true;
            s->audio_eof = false;
            data_off = hdr;
            mv_trace("[mv] adx ch=%d rate=%u nsamp=%u cutoff=%u hdr=%u\n",
                     ch, rate, nsamp, cutoff, hdr);
          }
          if (data_off >= plen_avail)
          {
            pos = body_pos + avail;
            continue;
          }
          u32 dlen = plen_avail - data_off;
          if (dlen > sizeof(s->adx_pkt))
            dlen = (u32)sizeof(s->adx_pkt);
          memcpy(s->adx_pkt, payload + data_off, dlen);
          s->adx_pkt_len = dlen;
          s->adx_pkt_pos = 0;
          return dlen != 0;
        }
        pos = body_pos + avail;
      }
      else
      {
        ++pos;
      }
    }
  }
}

static bool mv_adx_decode_frame(MvSlot* s)
{
  if (!s->adx_ready || s->adx_frame_bytes <= 0)
    return false;
  for (int guard = 0; guard < 4; ++guard)
  {
    if (s->adx_pkt_pos + (u32)s->adx_frame_bytes > s->adx_pkt_len)
    {
      if (!mv_audio_load_packet(s))
        return false;
      if (s->adx_pkt_len < (u32)s->adx_frame_bytes)
      {
        s->adx_pkt_pos = s->adx_pkt_len;
        continue;
      }
    }
    const u8* f = s->adx_pkt + s->adx_pkt_pos;
    s->adx_pkt_pos += (u32)s->adx_frame_bytes;
    for (int c = 0; c < s->adx_ch; ++c)
    {
      const u8* fb = f + (u32)c * 18u;
      const int scale = (int)mv_rb16(fb);
      if (scale & 0x8000)
        return false;
      int s1 = s->adx_s1[c];
      int s2 = s->adx_s2[c];
      for (int i = 0; i < 32; ++i)
      {
        const u8 byte = fb[2 + i / 2];
        int nib = (i & 1) ? (byte & 0x0F) : (byte >> 4);
        if (nib >= 8)
          nib -= 16;
        int s0 = nib * scale + ((s->adx_coef1 * s1 + s->adx_coef2 * s2) >> 12);
        if (s0 > 32767)
          s0 = 32767;
        else if (s0 < -32768)
          s0 = -32768;
        s2 = s1;
        s1 = s0;
        s->adx_pcm[c][i] = (s16)s0;
      }
      s->adx_s1[c] = s1;
      s->adx_s2[c] = s2;
    }
    s->adx_pos = 0;
    return true;
  }
  return false;
}

static bool mv_adx_next_sample(MvSlot* s, s16* out_l, s16* out_r)
{
  if (s->audio_eof)
    return false;
  if (!s->adx_ready && !mv_audio_load_packet(s))
  {
    s->audio_eof = true;
    return false;
  }
  if (!s->adx_ready)
    return false;
  if (s->adx_total_samples && s->adx_samples_decoded >= s->adx_total_samples)
  {
    s->audio_eof = true;
    return false;
  }
  if (s->adx_pos >= 32)
  {
    if (!mv_adx_decode_frame(s))
    {
      s->audio_eof = true;
      return false;
    }
  }
  const int pos = s->adx_pos++;
  ++s->adx_samples_decoded;
  if (s->adx_ch == 1)
    *out_l = *out_r = s->adx_pcm[0][pos];
  else
  {
    *out_l = s->adx_pcm[0][pos];
    *out_r = s->adx_pcm[1][pos];
  }
  return true;
}

void colors_movie_hle_mix_audio(float* mix_l, float* mix_r, unsigned frames)
{
  if (!mix_l || !mix_r || frames == 0)
    return;
  for (u32 si = 0; si < MV_MAX_SLOTS; ++si)
  {
    MvSlot* s = &g_slots[si];
    if (!s->used || s->status != 2 || s->paused || s->audio_eof || !s->afile)
      continue;
    if (!s->have_cur)
    {
      if (!mv_adx_next_sample(s, &s->cur_l, &s->cur_r))
        continue;
      s->have_cur = true;
      if (!mv_adx_next_sample(s, &s->next_l, &s->next_r))
        s->have_next = false;
      else
        s->have_next = true;
    }
    double frac = s->audio_frac;
    const double step = s->audio_step;
    const float gain = (float)(s->audio_gain / 32768.0);
    for (unsigned i = 0; i < frames; ++i)
    {
      float l = (float)s->cur_l;
      float r = (float)s->cur_r;
      if (s->have_next)
      {
        l += ((float)s->next_l - l) * (float)frac;
        r += ((float)s->next_r - r) * (float)frac;
      }
      mix_l[i] += l * gain;
      mix_r[i] += r * gain;
      frac += step;
      while (frac >= 1.0)
      {
        frac -= 1.0;
        if (!s->have_next)
        {
          s->audio_eof = true;
          frac = 0.0;
          break;
        }
        s->cur_l = s->next_l;
        s->cur_r = s->next_r;
        if (!mv_adx_next_sample(s, &s->next_l, &s->next_r))
          s->have_next = false;
      }
      if (s->audio_eof)
        break;
    }
    s->audio_frac = frac;
  }
}

// ---------------------------------------------------------------------------
// GX TF_RGBA8 frame conversion.
// ---------------------------------------------------------------------------

static inline u8 mv_clamp8(int v)
{
  if (v < 0)
    return 0;
  if (v > 255)
    return 255;
  return (u8)v;
}

#if defined(__SSE4_1__)
static inline __m128i mv_pack4_u8(__m128i v)
{
  __m128i v16 = _mm_packus_epi32(v, v);
  return _mm_packus_epi16(v16, v16);
}

// Fast path for the common 640x480 (or any multiple-of-4 4:2:0) frame whose
// dimensions match the output texture exactly.  Processes one 4x4 GX tile at
// a time and emits the RGBA8 tile directly with SSE4.1.
static void mv_convert_frame_tiled_simd(const plm_frame_t* f, u8* dst,
                                        int out_w, int out_h)
{
  const u8* yp = f->y.data;
  const u8* cbp = f->cb.data;
  const u8* crp = f->cr.data;
  const int yw = (int)f->y.width;
  const int cw = (int)f->cb.width;
  const int tiles_x = out_w / 4;
  const int tiles_y = out_h / 4;
  const __m128i alpha = _mm_set1_epi8((char)0xFF);
  for (int ty = 0; ty < tiles_y; ++ty)
  {
    const int y0 = ty * 4;
    const int cy0 = ty * 2;
    for (int tx = 0; tx < tiles_x; ++tx)
    {
      const int x0 = tx * 4;
      const int cx0 = tx * 2;
      u8* tile = dst + ((size_t)ty * (size_t)tiles_x + (size_t)tx) * 64u;
      int ro[4], go[4], bo[4];
      for (int cyi = 0; cyi < 2; ++cyi)
      {
        const int crow = (cy0 + cyi) * cw + cx0;
        for (int cxi = 0; cxi < 2; ++cxi)
        {
          const int ci = crow + cxi;
          const int cb = (int)cbp[ci] - 128;
          const int cr = (int)crp[ci] - 128;
          const int k = cyi * 2 + cxi;
          ro[k] = (cr * 104597) >> 16;
          go[k] = (cb * 25674 + cr * 53278) >> 16;
          bo[k] = (cb * 132201) >> 16;
        }
      }
      for (int cyi = 0; cyi < 2; ++cyi)
      {
        const int k0 = cyi * 2;
        const int k1 = k0 + 1;
        const __m128i r_off = _mm_setr_epi32(ro[k0], ro[k0], ro[k1], ro[k1]);
        const __m128i g_off = _mm_setr_epi32(go[k0], go[k0], go[k1], go[k1]);
        const __m128i b_off = _mm_setr_epi32(bo[k0], bo[k0], bo[k1], bo[k1]);
        for (int sub = 0; sub < 2; ++sub)
        {
          const int r = cyi * 2 + sub;
          const u8* yrow = yp + (size_t)(y0 + r) * (size_t)yw + (size_t)x0;
          int ypack;
          memcpy(&ypack, yrow, sizeof(ypack));
          const __m128i yv = _mm_srai_epi32(
              _mm_mullo_epi32(_mm_sub_epi32(_mm_cvtepu8_epi32(_mm_cvtsi32_si128(ypack)),
                                            _mm_set1_epi32(16)),
                              _mm_set1_epi32(76309)), 16);
          __m128i rv = _mm_add_epi32(yv, r_off);
          __m128i gv = _mm_sub_epi32(yv, g_off);
          __m128i bv = _mm_add_epi32(yv, b_off);
          const __m128i zero = _mm_setzero_si128();
          const __m128i maxv = _mm_set1_epi32(255);
          rv = _mm_min_epi32(_mm_max_epi32(rv, zero), maxv);
          gv = _mm_min_epi32(_mm_max_epi32(gv, zero), maxv);
          bv = _mm_min_epi32(_mm_max_epi32(bv, zero), maxv);
          const __m128i rb = mv_pack4_u8(rv);
          const __m128i gb = mv_pack4_u8(gv);
          const __m128i bb = mv_pack4_u8(bv);
          const __m128i ar = _mm_unpacklo_epi8(alpha, rb);
          const __m128i gbv = _mm_unpacklo_epi8(gb, bb);
          _mm_storel_epi64((__m128i*)(tile + r * 8), ar);
          _mm_storel_epi64((__m128i*)(tile + 32 + r * 8), gbv);
        }
      }
    }
  }
}
#endif

static void mv_convert_frame_tiled(const plm_frame_t* f, u8* dst, int out_w, int out_h)
{
  const int w = (int)f->width < out_w ? (int)f->width : out_w;
  const int h = (int)f->height < out_h ? (int)f->height : out_h;
  if (w <= 0 || h <= 0)
    return;
#if defined(__SSE4_1__)
  if (w == out_w && h == out_h && (out_w & 3) == 0 && (out_h & 3) == 0 &&
      f->y.width >= (unsigned)out_w && f->cb.width >= (unsigned)(out_w / 2) &&
      f->cb.height >= (unsigned)(out_h / 2))
  {
    mv_convert_frame_tiled_simd(f, dst, out_w, out_h);
    return;
  }
#endif
  const int yw = (int)f->y.width;
  const int cw = (int)f->cb.width;
  const u8* yp = f->y.data;
  const u8* cbp = f->cb.data;
  const u8* crp = f->cr.data;
  const int tiles_x = out_w / 4;
  const int tiles_y = out_h / 4;
  for (int ty = 0; ty < tiles_y; ++ty)
  {
    const int y0 = ty * 4;
    const int cy0 = y0 >> 1;
    for (int tx = 0; tx < tiles_x; ++tx)
    {
      const int x0 = tx * 4;
      const int cx0 = x0 >> 1;
      u8* tile = dst + ((size_t)ty * (size_t)tiles_x + (size_t)tx) * 64u;
      for (int r = 0; r < 4; ++r)
      {
        const int yy = y0 + r;
        for (int c = 0; c < 4; ++c)
        {
          const int xx = x0 + c;
          u8 rv = 0, gv = 0, bv = 0;
          if (yy < h && xx < w)
          {
            const int Y = yp[yy * yw + xx];
            const int ci = (cy0 + (r >> 1)) * cw + (cx0 + (c >> 1));
            const int cb = (int)cbp[ci] - 128;
            const int cr = (int)crp[ci] - 128;
            const int yv = ((Y - 16) * 76309) >> 16;
            const int rr = yv + ((cr * 104597) >> 16);
            const int gg = yv - ((cb * 25674 + cr * 53278) >> 16);
            const int bb = yv + ((cb * 132201) >> 16);
            rv = mv_clamp8(rr);
            gv = mv_clamp8(gg);
            bv = mv_clamp8(bb);
          }
          const int pi = (r * 4 + c) * 2;
          tile[pi] = 255;
          tile[pi + 1] = rv;
          tile[32 + pi] = gv;
          tile[32 + pi + 1] = bv;
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// MWSFD handlers.
// ---------------------------------------------------------------------------

bool colors_hle_movie_calc_work(CPUState* cpu)
{
  // The guest allocates a work block of this size and stores it in the
  // creation parameters.  Our native player does not need that memory; a
  // modest positive size keeps the guest allocator bookkeeping happy.
  cpu->gpr[3] = 0x4000u;
  cpu->downcount -= 64;
  return true;
}

bool colors_hle_movie_init_fx(CPUState* cpu)
{
  (void)cpu;
  cpu->gpr[3] = 0;
  return true;
}

bool colors_hle_movie_finish_fx(CPUState* cpu)
{
  (void)cpu;
  for (u32 i = 0; i < MV_MAX_SLOTS; ++i)
  {
    if (g_slots[i].used)
    {
      mv_slot_stop(&g_slots[i]);
      g_slots[i].used = false;
    }
  }
  return true;
}

bool colors_hle_movie_create(CPUState* cpu)
{
  const u32 cprm = cpu->gpr[3];
  MvSlot* s = mv_slot_create();
  if (!s)
  {
    cpu->gpr[3] = 0;
    return true;
  }
  if (cprm)
  {
    const u8* p = mv_ptr(cpu, cprm, 16u);
    if (p)
    {
      const u32 maxw = mv_rb32(p + 8);
      const u32 maxh = mv_rb32(p + 12);
      if (maxw >= 16u && maxw <= 1920u)
        s->out_w = (int)maxw;
      if (maxh >= 16u && maxh <= 1200u)
        s->out_h = (int)maxh;
    }
  }
  const u32 idx = (u32)(s - g_slots);
  cpu->gpr[3] = MV_HANDLE_BASE + idx;
  mv_trace("[mv] create handle=%08X out=%dx%d\n", cpu->gpr[3], s->out_w, s->out_h);
  cpu->downcount -= 256;
  return true;
}

bool colors_hle_movie_destroy(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
  {
    mv_trace("[mv] destroy handle=%08X\n", cpu->gpr[3]);
    mv_slot_stop(s);
    s->used = false;
  }
  cpu->gpr[3] = 0;
  cpu->downcount -= 64;
  return true;
}

bool colors_hle_movie_set_sync_mode(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
    s->sync_mode = (int)(s32)cpu->gpr[4];
  mv_trace("[mv] set_sync_mode h=%08X mode=%d\n", cpu->gpr[3], (int)(s32)cpu->gpr[4]);
  cpu->downcount -= 8;
  return true;
}

bool colors_hle_movie_set_audio_ch(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
    s->audio_ch = (int)(s32)cpu->gpr[4];
  mv_trace("[mv] set_audio_ch h=%08X ch=%d\n", cpu->gpr[3], (int)(s32)cpu->gpr[4]);
  cpu->downcount -= 8;
  return true;
}

bool colors_hle_movie_set_out_vol(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
  {
    s->vol_db = (int)(s32)cpu->gpr[4];
    s->audio_gain = 0.72 * pow(10.0, (double)s->vol_db / 20.0);
  }
  mv_trace("[mv] set_out_vol h=%08X vol=%d\n", cpu->gpr[3], (int)(s32)cpu->gpr[4]);
  cpu->downcount -= 8;
  return true;
}

bool colors_hle_movie_pause(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
  {
    const bool pause = cpu->gpr[4] != 0u;
    mv_trace("[mv] pause h=%08X value=%u\n", cpu->gpr[3], (unsigned)cpu->gpr[4]);
    if (pause && !s->paused)
    {
      s->paused = true;
      s->pause_active = true;
      s->pause_start_tick = mv_now_ticks(cpu);
    }
    else if (!pause && s->paused)
    {
      const u64 now = mv_now_ticks(cpu);
      if (s->pause_active && now > s->pause_start_tick)
      {
        const u64 delta = now - s->pause_start_tick;
        s->paused_accum += delta;
        s->next_due_tick += delta;
      }
      s->paused = false;
      s->pause_active = false;
    }
  }
  cpu->downcount -= 16;
  return true;
}

bool colors_hle_movie_start_fname(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (!s)
  {
    cpu->gpr[3] = 0;
    return true;
  }
  char path[512];
  if (!mv_guest_read_string(cpu, cpu->gpr[4], path, sizeof(path)))
  {
    s->status = 4;
    cpu->gpr[3] = 0;
    return true;
  }
  char host[MV_PATH_MAX];
  if (!mv_resolve_path(path, host, sizeof(host)))
  {
    mv_trace("[mv] start '%s' -> file not found\n", path);
    s->status = 4;
    cpu->gpr[3] = 0;
    return true;
  }
  mv_slot_stop(s);
  plm_t* plm = plm_create_with_filename(host);
  if (!plm)
  {
    mv_trace("[mv] start '%s' -> plm open failed\n", host);
    s->status = 4;
    cpu->gpr[3] = 0;
    return true;
  }
  plm_set_audio_enabled(plm, 0);
  plm_probe(plm, 262144);
  const int w = plm_get_width(plm);
  const int h = plm_get_height(plm);
  double fps = plm_get_framerate(plm);
  if (w > 0)
    s->width = w;
  if (h > 0)
    s->height = h;
  if (fps > 1.0 && fps < 240.0)
    s->fps = fps;
  else
    s->fps = 30000.0 / 1001.0;
  double dur = plm_get_duration(plm);
  if (dur > 0.0 && dur < 3600.0)
    s->duration_ms = (u32)(dur * 1000.0 + 0.5);
  else
    s->duration_ms = 1;
  if (s->duration_ms == 0)
    s->duration_ms = 1;
  s->frame_period_ticks = (u64)(MV_TICKS_PER_SECOND / s->fps + 0.5);
  if (s->frame_period_ticks < 1000000ull)
    s->frame_period_ticks = 1000000ull;
  s->plm = plm;
  s->start_tick = mv_now_ticks(cpu);
  s->next_due_tick = s->start_tick;
  s->paused_accum = 0;
  s->pause_active = false;
  s->paused = false;
  s->frame_ready = false;
  s->frame_id = 0;
  s->status = 2;
  s->afile = fopen(host, "rb");
  s->adx_ready = false;
  s->audio_eof = false;
  s->adx_pkt_len = 0;
  s->adx_pkt_pos = 0;
  s->adx_pos = 32;
  s->adx_samples_decoded = 0;
  s->adx_total_samples = 0;
  s->have_cur = false;
  s->have_next = false;
  s->audio_frac = 0.0;
  s->audio_step = 1.0;
  s->audio_gain = 0.72 * pow(10.0, (double)s->vol_db / 20.0);
  mv_trace("[mv] start '%s' fps=%.4f dur=%ums %dx%d host=%s\n",
           path, s->fps, s->duration_ms, s->width, s->height, host);
  cpu->gpr[3] = 0;
  cpu->downcount -= 4096;
  return true;
}

bool colors_hle_movie_get_stat(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  cpu->gpr[3] = s ? (u32)s->status : 0u;
  cpu->downcount -= 16;
  return true;
}

bool colors_hle_movie_get_pa_stat(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  cpu->gpr[3] = (s && s->status == 2 && !s->paused) ? 0u : 1u;
  cpu->downcount -= 16;
  return true;
}

bool colors_hle_movie_stop(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
  {
    mv_trace("[mv] stop h=%08X\n", cpu->gpr[3]);
    mv_slot_stop(s);
  }
  cpu->gpr[3] = 0;
  cpu->downcount -= 64;
  return true;
}

bool colors_hle_movie_get_time(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  const u32 pa = cpu->gpr[4];
  const u32 pb = cpu->gpr[5];
  if (s && (s->status == 2 || s->status == 3))
  {
    const u64 now = mv_now_ticks(cpu);
    u64 media = mv_media_ticks(s, now);
    u64 ms = media * 1000ull / (u64)MV_TICKS_PER_SECOND;
    if (ms > s->duration_ms)
      ms = s->duration_ms;
    mv_guest_write32(cpu, pa, (u32)ms);
    mv_guest_write32(cpu, pb, s->duration_ms ? s->duration_ms : 1u);
  }
  else
  {
    if (pa)
      mv_guest_write32(cpu, pa, 0);
    if (pb)
      mv_guest_write32(cpu, pb, 0);
  }
  cpu->downcount -= 16;
  return true;
}

bool colors_hle_movie_set_out_size(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
  {
    const u32 pitch = cpu->gpr[4];
    const u32 h = cpu->gpr[5];
    if (pitch && (pitch & 3u) == 0u && pitch <= 7680u)
      s->out_w = (int)(pitch >> 2);
    if (h >= 16u && h <= 1200u)
      s->out_h = (int)h;
  }
  cpu->downcount -= 8;
  return true;
}

bool colors_hle_movie_get_frame(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  const u32 id_ptr = cpu->gpr[4];
  const u32 info_ptr = cpu->gpr[5];
  u32 ret = 0;
  if (s && s->status == 2 && !s->paused && s->plm)
  {
    const u64 now = mv_now_ticks(cpu);
    if (now >= s->next_due_tick)
    {
      plm_frame_t* f = plm_decode_video(s->plm);
      if (!f)
      {
        if (s->status != 3)
          mv_trace("[mv] end h=%08X frame_id=%u\n", cpu->gpr[3], s->frame_id);
        s->status = 3;
        s->frame_ready = false;
      }
      else
      {
        s->cur_frame = *f;
        s->frame_ready = true;
        ++s->frame_id;
        if (s->frame_id == 0)
          ++s->frame_id;
        if (id_ptr)
          mv_guest_write32(cpu, id_ptr, s->frame_id);
        if (info_ptr)
        {
          u8* info = mv_ptr(cpu, info_ptr, 168u);
          if (info)
          {
            memset(info, 0, 168u);
            info[12] = (u8)(f->width >> 24);
            info[13] = (u8)(f->width >> 16);
            info[14] = (u8)(f->width >> 8);
            info[15] = (u8)f->width;
            info[16] = (u8)(f->height >> 24);
            info[17] = (u8)(f->height >> 16);
            info[18] = (u8)(f->height >> 8);
            info[19] = (u8)f->height;
          }
        }
        s->next_due_tick += s->frame_period_ticks;
        if (s->next_due_tick <= now)
          s->next_due_tick = now + s->frame_period_ticks;
        ret = 1;
      }
    }
  }
  cpu->gpr[3] = ret;
  cpu->downcount -= 64;
  return true;
}

bool colors_hle_movie_convert_frame(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  const u32 outbuf = cpu->gpr[5];
  if (s && s->frame_ready && outbuf)
  {
    const int w = s->out_w > 0 ? s->out_w : s->width;
    const int h = s->out_h > 0 ? s->out_h : s->height;
    u8* dst = mv_ptr(cpu, outbuf, (u32)(w * h * 4));
    if (dst)
      mv_convert_frame_tiled(&s->cur_frame, dst, w, h);
  }
  cpu->downcount -= 64;
  return true;
}

bool colors_hle_movie_rel_frame(CPUState* cpu)
{
  MvSlot* s = mv_slot_from_handle(cpu->gpr[3]);
  if (s)
  {
    s->frame_ready = false;
    memset(&s->cur_frame, 0, sizeof(s->cur_frame));
  }
  cpu->downcount -= 8;
  return true;
}
