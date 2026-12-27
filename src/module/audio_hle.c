// ColorsRecomp: high-level emulation of Sonic Colors' game audio.
//
// The recompiled title's sound subsystem drives the CRI Audio Wii middleware
// through a small surface of CRI Audio player methods.  This module replaces
// that middleware with a native implementation:
//
//   * CSB cue sheets are parsed straight from the game CPK (or loose files).
//   * Cues resolve through the CSB synth graph to ADX streams (external AAX)
//     or embedded Nintendo DSP ADPCM audio (AAX in SOUND_ELEMENT).
//   * ADX and DSP ADPCM are decoded incrementally, resampled to 48 kHz and
//     mixed on the guest CPU thread.
//   * Mixed stereo samples are handed to the runtime's Dolphin mixer through
//     a small host bridge symbol.
//
// The game-side sound manager still runs unchanged; it performs cue selection,
// voice allocation, fades and game-state logic.  The HLE layer supplies the
// CRI player method semantics and actual audible output.

#include "audio_hle.h"
#include "cpk_hle.h"

#include <math.h>
#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#endif
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
extern void colors_runtime_audio_hle_submit(const short* samples, unsigned frames)
    __attribute__((weak));
extern void colors_runtime_audio_hle_active(unsigned active) __attribute__((weak));
extern unsigned long long colors_runtime_audio_hle_ticks(void) __attribute__((weak));
static pthread_mutex_t g_ah_mutex = PTHREAD_MUTEX_INITIALIZER;
#define AH_LOCK() pthread_mutex_lock(&g_ah_mutex)
#define AH_UNLOCK() pthread_mutex_unlock(&g_ah_mutex)
#endif
#ifndef AH_LOCK
#define AH_LOCK() ((void)0)
#define AH_UNLOCK() ((void)0)
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define AH_OUT_RATE 48000
#define AH_WII_CPU_CLOCK 729000000.0
static int g_trace = -1;
static void ah_trace(const char* fmt, ...)
{
  if (g_trace < 0)
  {
    const char* v = getenv("COLORS_AUDIO_HLE_TRACE");
    g_trace = (v && *v && *v != '0') ? 1 : 0;
  }
  if (!g_trace)
    return;
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
}


#define AH_PATH_MAX 256
#define AH_MAX_CSB_CACHE 96
#define AH_MAX_AAX_CACHE 16
#define AH_MAX_PLAYERS 64
#define AH_MAX_PLAN_LEAVES 24
#define AH_MAX_VOICES 128
#define AH_MAX_UTF_COLS 128
#define AH_OUT_CHUNK 512
#define AH_MAX_AISAC_POINTS 8
#define AH_MAX_LEAF_AISACS 4
#define AH_MAX_AISAC_CONTROLS 64
#define AH_AISAC_NAME_MAX 64
#define AH_CUE_SN_BOOST 200007u
#define AH_CUE_SN_BOOST_LOOP 200008u

// ---------------------------------------------------------------------------
// Guest memory helpers (match the CPK HLE layer's access semantics).
// ---------------------------------------------------------------------------

static bool ah_guest_read_byte(CPUState* cpu, u32 addr, u8* out)
{
  const u32 masked = addr & ~0x40000000u;
  if (cpu->exram && masked >= 0x90000000u)
  {
    const u32 off = masked - 0x90000000u;
    if (off < cpu->exram_size)
    {
      *out = cpu->exram[off];
      return true;
    }
  }
  if (cpu->ram && masked >= 0x80000000u)
  {
    const u32 off = masked - 0x80000000u;
    if (off < cpu->ram_size)
    {
      *out = cpu->ram[off];
      return true;
    }
  }
  return false;
}

static bool ah_guest_write_byte(CPUState* cpu, u32 addr, u8 value)
{
  const u32 masked = addr & ~0x40000000u;
  if (cpu->exram && masked >= 0x90000000u)
  {
    const u32 off = masked - 0x90000000u;
    if (off < cpu->exram_size)
    {
      cpu->exram[off] = value;
      return true;
    }
  }
  if (cpu->ram && masked >= 0x80000000u)
  {
    const u32 off = masked - 0x80000000u;
    if (off < cpu->ram_size)
    {
      cpu->ram[off] = value;
      return true;
    }
  }
  return false;
}

static bool ah_guest_write32(CPUState* cpu, u32 addr, u32 value)
{
  if (!addr)
    return false;
  for (u32 i = 0; i < 4; ++i)
  {
    if (!ah_guest_write_byte(cpu, addr + i, (u8)(value >> (24 - 8 * i))))
      return false;
  }
  return true;
}

static bool ah_guest_read32(CPUState* cpu, u32 addr, u32* out)
{
  u32 v = 0;
  for (u32 i = 0; i < 4; ++i)
  {
    u8 b = 0;
    if (!ah_guest_read_byte(cpu, addr + i, &b))
      return false;
    v = (v << 8) | b;
  }
  *out = v;
  return true;
}

static bool ah_guest_read_string(CPUState* cpu, u32 addr, char* out, size_t cap)
{
  if (!out || cap == 0)
    return false;
  out[0] = 0;
  if (!addr)
    return false;
  size_t i = 0;
  while (i + 1 < cap)
  {
    u8 c = 0;
    if (!ah_guest_read_byte(cpu, addr + (u32)i, &c))
      break;
    if (c == 0)
      break;
    out[i++] = (char)c;
  }
  out[i] = 0;
  return i > 0;
}

static void ah_normalize_path(const char* in, char* out, size_t cap)
{
  if (!out || cap == 0)
    return;
  size_t j = 0;
  const char* p = in ? in : "";
  while (*p)
  {
    while (*p == '/' || *p == '\\')
      ++p;
    if (!*p)
      break;
    const char* seg = p;
    while (*p && *p != '/' && *p != '\\')
      ++p;
    const size_t len = (size_t)(p - seg);
    if (len == 1 && seg[0] == '.')
      continue;
    if (j && j + 1 < cap)
      out[j++] = '/';
    for (size_t i = 0; i < len && j + 1 < cap; ++i)
    {
      char c = seg[i];
      if (c >= 'A' && c <= 'Z')
        c = (char)(c - 'A' + 'a');
      out[j++] = c;
    }
  }
  out[j] = 0;
}

static bool ah_ends_with_ci(const char* s, const char* suffix)
{
  if (!s || !suffix)
    return false;
  const size_t ns = strlen(s), nf = strlen(suffix);
  if (ns < nf)
    return false;
  for (size_t i = 0; i < nf; ++i)
  {
    char a = s[ns - nf + i], b = suffix[i];
    if (a >= 'A' && a <= 'Z')
      a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z')
      b = (char)(b - 'A' + 'a');
    if (a != b)
      return false;
  }
  return true;
}

// ---------------------------------------------------------------------------
// CRI @UTF table reader.
// ---------------------------------------------------------------------------

typedef struct
{
  char name[64];
  u8 storage;
  u8 type;
  u32 row_off;
  u64 const_num;
  u32 const_str_off;
  u32 const_data_off;
  u32 const_data_len;
  bool has_const;
} AhUtfCol;

typedef struct
{
  const u8* data;
  u32 len;
  u32 base;
  u32 rows_off;
  u32 str_off;
  u32 data_off;
  u16 ncols;
  u16 row_len;
  u32 nrows;
  AhUtfCol cols[AH_MAX_UTF_COLS];
  u32 parsed_cols;
} AhUtf;

static u16 ah_rb16(const u8* p)
{
  return (u16)(((u16)p[0] << 8) | p[1]);
}

static u32 ah_rb32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

static u64 ah_rb64(const u8* p)
{
  return ((u64)ah_rb32(p) << 32) | ah_rb32(p + 4);
}

static s32 ah_sign_extend(u64 v, u8 type)
{
  switch (type)
  {
  case 1:
    return (s32)(s8)v;
  case 3:
    return (s32)(s16)v;
  case 5:
    return (s32)v;
  default:
    return (s32)v;
  }
}

static u32 ah_utf_type_size(u8 type)
{
  switch (type)
  {
  case 0:
  case 1:
    return 1;
  case 2:
  case 3:
    return 2;
  case 4:
  case 5:
  case 8:
  case 10:
    return 4;
  case 6:
  case 7:
  case 9:
  case 11:
    return 8;
  default:
    return 0;
  }
}

static bool ah_utf_string_at(const AhUtf* t, u32 off, char* out, size_t cap)
{
  if (!out || cap == 0)
    return false;
  out[0] = 0;
  if (!t || !t->data)
    return false;
  const u64 start64 = (u64)t->base + t->str_off + off;
  if (start64 >= t->len)
    return false;
  const u32 start = (u32)start64;
  size_t i = 0;
  while (start + i < t->len && i + 1 < cap)
  {
    const u8 c = t->data[start + i];
    if (c == 0)
      break;
    out[i++] = (char)c;
  }
  out[i] = 0;
  return true;
}

static u64 ah_utf_read_cell(const u8* p, u8 type, const u8* table_base, u32 str_off,
                            u32 data_off)
{
  switch (type)
  {
  case 0:
    return *p;
  case 1:
    return (u64)(s64)(s8)*p;
  case 2:
    return ah_rb16(p);
  case 3:
    return (u64)(s64)(s16)ah_rb16(p);
  case 4:
  case 8:
    return ah_rb32(p);
  case 5:
    return (u64)(s64)(s32)ah_rb32(p);
  case 6:
  case 9:
    return ah_rb64(p);
  case 7:
    return ah_rb64(p);
  case 10:
    return ah_rb32(p);
  case 11:
    return ah_rb32(p); // offset part; length follows
  default:
    return 0;
  }
}

static bool ah_utf_init(AhUtf* t, const u8* data, u32 len)
{
  memset(t, 0, sizeof(*t));
  if (!data || len < 8 + 24)
    return false;
  if (memcmp(data, "@UTF", 4) != 0)
    return false;
  const u32 size = ah_rb32(data + 4);
  if ((u64)size + 8 > len)
    return false;
  t->data = data;
  t->len = len;
  t->base = 8;
  const u32 p = 8;
  t->rows_off = ah_rb32(data + p + 0);
  t->str_off = ah_rb32(data + p + 4);
  t->data_off = ah_rb32(data + p + 8);
  t->ncols = ah_rb16(data + p + 16);
  t->row_len = ah_rb16(data + p + 18);
  t->nrows = ah_rb32(data + p + 20);
  if (t->ncols > AH_MAX_UTF_COLS)
    return false;
  if ((u64)t->base + t->rows_off + (u64)t->nrows * t->row_len > len ||
      (u64)t->base + t->str_off > len || (u64)t->base + t->data_off > len)
    return false;

  u32 cp = p + 24;
  u32 row_off = 0;
  for (u32 i = 0; i < t->ncols; ++i)
  {
    if ((u64)cp + 5 > len)
      return false;
    const u8 flags = data[cp];
    const u32 name_off = ah_rb32(data + cp + 1);
    cp += 5;
    AhUtfCol* c = &t->cols[i];
    c->storage = flags & 0xF0u;
    c->type = flags & 0x0Fu;
    if (!ah_utf_string_at(t, name_off, c->name, sizeof(c->name)))
      c->name[0] = 0;
    c->row_off = UINT32_MAX;
    const u32 csz = ah_utf_type_size(c->type);
    if (c->storage == 0x50)
    {
      c->row_off = row_off;
      row_off += csz;
    }
    else if (c->storage == 0x30 || c->storage == 0x70)
    {
      if ((u64)cp + csz > len)
        return false;
      c->has_const = true;
      if (c->type == 10)
      {
        c->const_str_off = ah_rb32(data + cp);
        c->const_num = c->const_str_off;
      }
      else if (c->type == 11)
      {
        c->const_data_off = ah_rb32(data + cp);
        c->const_data_len = ah_rb32(data + cp + 4);
        c->const_num = c->const_data_off;
      }
      else
      {
        c->const_num = ah_utf_read_cell(data + cp, c->type, data + 8, t->str_off,
                                        t->data_off);
      }
      cp += csz;
    }
    t->parsed_cols = i + 1;
  }
  return row_off <= t->row_len;
}

static int ah_utf_col(const AhUtf* t, const char* name)
{
  for (u32 i = 0; i < t->parsed_cols; ++i)
  {
    if (strcmp(t->cols[i].name, name) == 0)
      return (int)i;
  }
  return -1;
}

static bool ah_utf_cell(const AhUtf* t, u32 row, int col, u32* addr)
{
  if (!t || col < 0 || row >= t->nrows)
    return false;
  const AhUtfCol* c = &t->cols[col];
  if (c->storage != 0x50 || c->row_off == UINT32_MAX)
    return false;
  const u64 a = (u64)t->base + t->rows_off + (u64)row * t->row_len + c->row_off;
  const u32 sz = ah_utf_type_size(c->type);
  if (a + sz > t->len)
    return false;
  *addr = (u32)a;
  return true;
}

static u64 ah_utf_get_u64(const AhUtf* t, u32 row, int col, u64 def)
{
  if (!t || col < 0)
    return def;
  const AhUtfCol* c = &t->cols[col];
  if (c->storage == 0x30 || c->storage == 0x70)
    return c->const_num;
  u32 a = 0;
  if (!ah_utf_cell(t, row, col, &a))
    return def;
  return ah_utf_read_cell(t->data + a, c->type, t->data, t->str_off, t->data_off);
}

static s32 ah_utf_get_i32(const AhUtf* t, u32 row, int col, s32 def)
{
  if (!t || col < 0)
    return def;
  const AhUtfCol* c = &t->cols[col];
  if (c->storage == 0x30 || c->storage == 0x70)
  {
    if (c->type == 10 || c->type == 11)
      return def;
    return ah_sign_extend(c->const_num, c->type);
  }
  u32 a = 0;
  if (!ah_utf_cell(t, row, col, &a))
    return def;
  const u64 v = ah_utf_read_cell(t->data + a, c->type, t->data, t->str_off, t->data_off);
  return ah_sign_extend(v, c->type);
}

static bool ah_utf_get_string(const AhUtf* t, u32 row, int col, char* out, size_t cap)
{
  if (!out || cap == 0)
    return false;
  out[0] = 0;
  if (!t || col < 0)
    return false;
  const AhUtfCol* c = &t->cols[col];
  if (c->type != 10)
    return false;
  if (c->storage == 0x30 || c->storage == 0x70)
    return ah_utf_string_at(t, c->const_str_off, out, cap);
  u32 a = 0;
  if (!ah_utf_cell(t, row, col, &a))
    return false;
  return ah_utf_string_at(t, ah_rb32(t->data + a), out, cap);
}

static bool ah_utf_get_blob(const AhUtf* t, u32 row, int col, const u8** out_data, u32* out_len)
{
  if (!out_data || !out_len)
    return false;
  *out_data = NULL;
  *out_len = 0;
  if (!t || col < 0)
    return false;
  const AhUtfCol* c = &t->cols[col];
  if (c->type != 11)
    return false;
  u32 off = 0, len = 0;
  if (c->storage == 0x30 || c->storage == 0x70)
  {
    off = c->const_data_off;
    len = c->const_data_len;
  }
  else
  {
    u32 a = 0;
    if (!ah_utf_cell(t, row, col, &a))
      return false;
    off = ah_rb32(t->data + a);
    len = ah_rb32(t->data + a + 4);
  }
  const u64 start = (u64)t->base + t->data_off + off;
  if (start + len > t->len)
    return false;
  *out_data = t->data + (u32)start;
  *out_len = len;
  return true;
}

static float ah_utf_get_f32(const AhUtf* t, u32 row, int col, float def)
{
  if (!t || col < 0)
    return def;
  const u32 bits = (u32)ah_utf_get_u64(t, row, col, 0);
  float f = def;
  memcpy(&f, &bits, sizeof(f));
  return isfinite(f) ? f : def;
}

// ---------------------------------------------------------------------------
// CSB / AAX asset caches.
// ---------------------------------------------------------------------------

typedef struct
{
  const u8* data;
  u32 len;
  u8 loop;
} AhAaxSegment;

typedef struct
{
  bool used;
  char path[AH_PATH_MAX];
  u8* raw;
  u32 raw_len;
  AhAaxSegment segs[8];
  u32 nseg;
  u32 refs;
  u64 lru;
} AhCachedAax;

typedef struct
{
  bool used;
  char path[AH_PATH_MAX];
  u8* raw;
  u32 raw_len;
  AhUtf root;
  AhUtf cue;
  AhUtf synth;
  AhUtf se;
  AhUtf vlg;
  AhUtf isaac;
  bool has_root;
  bool has_cue;
  bool has_synth;
  bool has_se;
  bool has_vlg;
  bool has_isaac;
  u32 refs;
  u64 lru;
} AhCachedCsb;

static AhCachedCsb g_csb_cache[AH_MAX_CSB_CACHE];
static AhCachedAax g_aax_cache[AH_MAX_AAX_CACHE];
static u64 g_lru_clock;

static AhCachedCsb* ah_get_csb(const char* path);
static AhCachedAax* ah_get_aax(const char* path);

static void ah_free_csb(AhCachedCsb* c)
{
  if (!c)
    return;
  free(c->raw);
  memset(c, 0, sizeof(*c));
}

static void ah_free_aax(AhCachedAax* a)
{
  if (!a)
    return;
  free(a->raw);
  memset(a, 0, sizeof(*a));
}

static bool ah_parse_csb_tables(AhCachedCsb* c)
{
  if (!ah_utf_init(&c->root, c->raw, c->raw_len))
    return false;
  c->has_root = true;
  const int cn = ah_utf_col(&c->root, "name");
  const int cu = ah_utf_col(&c->root, "utf");
  if (cn < 0 || cu < 0)
    return false;
  for (u32 r = 0; r < c->root.nrows; ++r)
  {
    char name[64];
    if (!ah_utf_get_string(&c->root, r, cn, name, sizeof(name)))
      continue;
    const u8* blob = NULL;
    u32 blen = 0;
    if (!ah_utf_get_blob(&c->root, r, cu, &blob, &blen))
      continue;
    if (strcmp(name, "CUE") == 0 && ah_utf_init(&c->cue, blob, blen))
      c->has_cue = true;
    else if (strcmp(name, "SYNTH") == 0 && ah_utf_init(&c->synth, blob, blen))
      c->has_synth = true;
    else if (strcmp(name, "SOUND_ELEMENT") == 0 && ah_utf_init(&c->se, blob, blen))
      c->has_se = true;
    else if (strcmp(name, "VOICE_LIMIT_GROUP") == 0 && ah_utf_init(&c->vlg, blob, blen))
      c->has_vlg = true;
    else if (strcmp(name, "ISAAC") == 0 && ah_utf_init(&c->isaac, blob, blen))
      c->has_isaac = true;
  }
  return c->has_cue && c->has_synth;
}

static AhCachedCsb* ah_get_csb(const char* path)
{
  char norm[AH_PATH_MAX];
  ah_normalize_path(path, norm, sizeof(norm));
  if (!norm[0])
    return NULL;
  for (u32 i = 0; i < AH_MAX_CSB_CACHE; ++i)
  {
    if (g_csb_cache[i].used && strcmp(g_csb_cache[i].path, norm) == 0)
    {
      g_csb_cache[i].lru = ++g_lru_clock;
      return &g_csb_cache[i];
    }
  }
  u8* raw = NULL;
  u32 raw_len = 0;
  if (!colors_cpk_hle_read_file(norm, &raw, &raw_len) || !raw || !raw_len)
    return NULL;

  AhCachedCsb* slot = NULL;
  for (u32 i = 0; i < AH_MAX_CSB_CACHE; ++i)
  {
    if (!g_csb_cache[i].used)
    {
      slot = &g_csb_cache[i];
      break;
    }
  }
  if (!slot)
  {
    u64 best = UINT64_MAX;
    for (u32 i = 0; i < AH_MAX_CSB_CACHE; ++i)
    {
      if (g_csb_cache[i].refs == 0 && g_csb_cache[i].lru < best)
      {
        best = g_csb_cache[i].lru;
        slot = &g_csb_cache[i];
      }
    }
  }
  if (!slot)
  {
    free(raw);
    return NULL;
  }
  if (slot->used)
    ah_free_csb(slot);
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  snprintf(slot->path, sizeof(slot->path), "%s", norm);
  slot->raw = raw;
  slot->raw_len = raw_len;
  slot->lru = ++g_lru_clock;
  if (!ah_parse_csb_tables(slot))
  {
    // Keep the slot only if at least the root parsed; otherwise free.
    ah_free_csb(slot);
    return NULL;
  }
  return slot;
}

static bool ah_parse_aax(AhCachedAax* a)
{
  AhUtf root;
  if (!ah_utf_init(&root, a->raw, a->raw_len))
    return false;
  const int cd = ah_utf_col(&root, "data");
  const int cl = ah_utf_col(&root, "lpflg");
  if (cd < 0)
    return false;
  a->nseg = 0;
  for (u32 r = 0; r < root.nrows && a->nseg < 8; ++r)
  {
    const u8* blob = NULL;
    u32 blen = 0;
    if (!ah_utf_get_blob(&root, r, cd, &blob, &blen))
      continue;
    if (!blob || blen < 0x20 || memcmp(blob, "\x80\x00", 2) != 0)
      continue;
    a->segs[a->nseg].data = blob;
    a->segs[a->nseg].len = blen;
    a->segs[a->nseg].loop = (u8)(cl >= 0 ? ah_utf_get_i32(&root, r, cl, 0) : 0);
    ++a->nseg;
  }
  return a->nseg > 0;
}

static AhCachedAax* ah_get_aax(const char* path)
{
  char norm[AH_PATH_MAX];
  ah_normalize_path(path, norm, sizeof(norm));
  if (!norm[0])
    return NULL;
  for (u32 i = 0; i < AH_MAX_AAX_CACHE; ++i)
  {
    if (g_aax_cache[i].used && strcmp(g_aax_cache[i].path, norm) == 0)
    {
      g_aax_cache[i].lru = ++g_lru_clock;
      return &g_aax_cache[i];
    }
  }
  u8* raw = NULL;
  u32 raw_len = 0;
  if (!colors_cpk_hle_read_file(norm, &raw, &raw_len) || !raw || !raw_len)
    return NULL;
  AhCachedAax* slot = NULL;
  for (u32 i = 0; i < AH_MAX_AAX_CACHE; ++i)
  {
    if (!g_aax_cache[i].used)
    {
      slot = &g_aax_cache[i];
      break;
    }
  }
  if (!slot)
  {
    u64 best = UINT64_MAX;
    for (u32 i = 0; i < AH_MAX_AAX_CACHE; ++i)
    {
      if (g_aax_cache[i].refs == 0 && g_aax_cache[i].lru < best)
      {
        best = g_aax_cache[i].lru;
        slot = &g_aax_cache[i];
      }
    }
  }
  if (!slot)
  {
    free(raw);
    return NULL;
  }
  if (slot->used)
    ah_free_aax(slot);
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  snprintf(slot->path, sizeof(slot->path), "%s", norm);
  slot->raw = raw;
  slot->raw_len = raw_len;
  slot->lru = ++g_lru_clock;
  if (!ah_parse_aax(slot))
  {
    ah_free_aax(slot);
    return NULL;
  }
  return slot;
}

// ---------------------------------------------------------------------------
// AISAC controls and curves.
// ---------------------------------------------------------------------------

typedef struct
{
  u8 control_slot;
  u8 npoints;
  s16 in[AH_MAX_AISAC_POINTS];
  s16 out[AH_MAX_AISAC_POINTS];
  float imin;
  float imax;
  float omin;
  float omax;
} AhAisacCurve;

typedef struct
{
  char name[AH_AISAC_NAME_MAX];
} AhAisacControl;

static AhAisacControl g_aisac_controls[AH_MAX_AISAC_CONTROLS];
static u32 g_aisac_control_count;
// CRI Audio AISAC control values are per-player.  Keeping them global made a
// control left behind on one player (for example the BGM boost switch) leak
// into unrelated players or into the next stage's music.
static float g_aisac_values[AH_MAX_PLAYERS][AH_MAX_AISAC_CONTROLS];

static int ah_aisac_control_slot(const char* name)
{
  if (!name || !*name)
    return -1;
  for (u32 i = 0; i < g_aisac_control_count; ++i)
  {
    if (strcmp(g_aisac_controls[i].name, name) == 0)
      return (int)i;
  }
  if (g_aisac_control_count >= AH_MAX_AISAC_CONTROLS)
    return -1;
  AhAisacControl* c = &g_aisac_controls[g_aisac_control_count];
  snprintf(c->name, sizeof(c->name), "%s", name);
  return (int)g_aisac_control_count++;
}

static void ah_aisac_control_set(u32 player_idx, const char* name, float value)
{
  if (player_idx >= AH_MAX_PLAYERS)
    return;
  const int slot = ah_aisac_control_slot(name);
  if (slot >= 0)
    g_aisac_values[player_idx][slot] = value;
}

static void ah_aisac_control_clear(u32 player_idx)
{
  if (player_idx < AH_MAX_PLAYERS)
    memset(g_aisac_values[player_idx], 0, sizeof(g_aisac_values[player_idx]));
}

static float ah_aisac_control_get(u32 player_idx, u8 slot)
{
  if (player_idx >= AH_MAX_PLAYERS || slot >= g_aisac_control_count)
    return 0.0f;
  return g_aisac_values[player_idx][slot];
}

static bool ah_csb_read_aisac_curve(AhCachedCsb* csb, const char* control_name,
                                    const char* path, AhAisacCurve* out)
{
  if (!csb || !csb->has_isaac || !control_name || !path || !out)
    return false;
  const AhUtf* t = &csb->isaac;
  const int cn = ah_utf_col(t, "name");
  const int cp = ah_utf_col(t, "ptname");
  const int cg = ah_utf_col(t, "grph");
  if (cn < 0 || cp < 0 || cg < 0)
    return false;
  char name_buf[AH_AISAC_NAME_MAX];
  char path_buf[256];
  const int slot = ah_aisac_control_slot(control_name);
  if (slot < 0)
    return false;
  for (u32 r = 0; r < t->nrows; ++r)
  {
    if (!ah_utf_get_string(t, r, cn, name_buf, sizeof(name_buf)) ||
        strcmp(name_buf, control_name) != 0)
      continue;
    if (!ah_utf_get_string(t, r, cp, path_buf, sizeof(path_buf)) ||
        strcmp(path_buf, path) != 0)
      continue;
    const u8* gblob = NULL;
    u32 glen = 0;
    if (!ah_utf_get_blob(t, r, cg, &gblob, &glen))
      continue;
    AhUtf graph;
    if (!ah_utf_init(&graph, gblob, glen) || graph.nrows == 0)
      continue;
    const int ctype = ah_utf_col(&graph, "type");
    // Graph type 0 is volume; other targets (filter/pitch/etc.) are not gains.
    if (ctype >= 0 && ah_utf_get_i32(&graph, 0, ctype, 0) != 0)
      return false;
    const u8* pblob = NULL;
    u32 plen = 0;
    const int cpts = ah_utf_col(&graph, "points");
    if (cpts < 0 || !ah_utf_get_blob(&graph, 0, cpts, &pblob, &plen))
      return false;
    AhUtf pts;
    if (!ah_utf_init(&pts, pblob, plen) || pts.nrows == 0)
      return false;
    const int cin = ah_utf_col(&pts, "in");
    const int cout = ah_utf_col(&pts, "out");
    if (cin < 0 || cout < 0)
      return false;
    u32 np = pts.nrows;
    if (np > AH_MAX_AISAC_POINTS)
      np = AH_MAX_AISAC_POINTS;
    memset(out, 0, sizeof(*out));
    out->control_slot = (u8)slot;
    out->npoints = (u8)np;
    out->imin = ah_utf_get_f32(&graph, 0, ah_utf_col(&graph, "imin"), 0.0f);
    out->imax = ah_utf_get_f32(&graph, 0, ah_utf_col(&graph, "imax"), 1.0f);
    out->omin = ah_utf_get_f32(&graph, 0, ah_utf_col(&graph, "omin"), 0.0f);
    out->omax = ah_utf_get_f32(&graph, 0, ah_utf_col(&graph, "omax"), 1.0f);
    for (u32 i = 0; i < np; ++i)
    {
      out->in[i] = (s16)ah_utf_get_i32(&pts, i, cin, 0);
      out->out[i] = (s16)ah_utf_get_i32(&pts, i, cout, 0);
    }
    for (u32 i = 1; i < np; ++i)
    {
      const s16 kin = out->in[i];
      const s16 kout = out->out[i];
      u32 j = i;
      while (j > 0 && out->in[j - 1] > kin)
      {
        out->in[j] = out->in[j - 1];
        out->out[j] = out->out[j - 1];
        --j;
      }
      out->in[j] = kin;
      out->out[j] = kout;
    }
    ah_trace("[ah] aisac curve '%s' slot=%u pts=%u in=%g..%g out=%g..%g\n",
             control_name, out->control_slot, out->npoints, (double)out->imin,
             (double)out->imax, (double)out->omin, (double)out->omax);
    return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// Cue resolution into a playable leaf plan.
// ---------------------------------------------------------------------------

typedef enum
{
  AH_LEAF_ADX,
  AH_LEAF_ADPCM_WII,
} AhLeafKind;

typedef struct
{
  AhLeafKind kind;
  float gain;
  float pitch_scale;
  u32 delay_frames;
  u16 env_dly_ms;
  u16 env_atk_ms;
  u16 env_hld_ms;
  u16 env_dcy_ms;
  u16 env_sus;
  u16 release_ms;
  // External AAX/ADX leaf.
  AhCachedAax* aax;
  // Embedded Wii DSP ADPCM leaf (points into csb->raw).
  AhCachedCsb* csb;
  const u8* adpcm_header;
  u32 adpcm_header_len;
  const u8* adpcm_data;
  u32 adpcm_data_len;
  u32 nsmpl;
  u32 sfreq;
  int nch;
  int loop;
  // CSB voice-limit group (0 = ungrouped).
  u64 voice_group;
  u32 voice_group_limit;
  u8 voice_priority;
  // AISAC control curves inherited from this synth and its ancestors.
  AhAisacCurve aisac[AH_MAX_LEAF_AISACS];
  u8 naisac;
} AhLeafDef;

typedef struct
{
  bool valid;
  u32 cue_id;
  char cue_name[96];
  AhLeafDef leaves[AH_MAX_PLAN_LEAVES];
  u32 nleaves;
} AhCuePlan;

static bool ah_find_cue_row(const AhCachedCsb* csb, u32 cue_id, u32* out_row)
{
  if (!csb || !csb->has_cue)
    return false;
  const AhUtf* t = &csb->cue;
  const int cid = ah_utf_col(t, "id");
  if (cid < 0)
    return false;
  bool found = false;
  for (u32 r = 0; r < t->nrows; ++r)
  {
    if ((u32)ah_utf_get_i32(t, r, cid, -1) == cue_id)
    {
      if (out_row)
        *out_row = r;
      found = true;
      break;
    }
  }
  return found;
}

static const u8* ah_find_synth_row(const AhCachedCsb* csb, const char* name, u32* out_row,
                                   u32* out_len)
{
  if (!csb || !csb->has_synth || !name)
    return NULL;
  const AhUtf* t = &csb->synth;
  const int cn = ah_utf_col(t, "synname");
  if (cn < 0)
    return NULL;
  char buf[256];
  for (u32 r = 0; r < t->nrows; ++r)
  {
    if (!ah_utf_get_string(t, r, cn, buf, sizeof(buf)))
      continue;
    if (strcmp(buf, name) == 0)
    {
      if (out_row)
        *out_row = r;
      if (out_len)
        *out_len = (u32)strlen(buf);
      return t->data;
    }
  }
  return NULL;
}

static bool ah_find_sound_element(const AhCachedCsb* csb, const char* name,
                                  const u8** out_data, u32* out_len, int* out_nch,
                                  u32* out_sfreq, u32* out_nsmpl, int* out_loop,
                                  const u8** out_hdr, u32* out_hdr_len)
{
  if (!csb || !csb->has_se || !name)
    return false;
  const AhUtf* t = &csb->se;
  const int cn = ah_utf_col(t, "name");
  const int cd = ah_utf_col(t, "data");
  if (cn < 0 || cd < 0)
    return false;
  char buf[512];
  for (u32 r = 0; r < t->nrows; ++r)
  {
    if (!ah_utf_get_string(t, r, cn, buf, sizeof(buf)))
      continue;
    if (strcmp(buf, name) != 0)
      continue;
    const u8* blob = NULL;
    u32 blen = 0;
    if (!ah_utf_get_blob(t, r, cd, &blob, &blen))
      continue;
    AhUtf adpcm;
    if (!ah_utf_init(&adpcm, blob, blen))
      continue;
    const int cf = ah_utf_col(&adpcm, "sfreq");
    const int cn2 = ah_utf_col(&adpcm, "nsmpl");
    const int cch = ah_utf_col(&adpcm, "nch");
    const int clp = ah_utf_col(&adpcm, "lpflg");
    const int cdta = ah_utf_col(&adpcm, "data");
    const int chdr = ah_utf_col(&adpcm, "header");
    const u8* d = NULL;
    u32 dlen = 0;
    const u8* h = NULL;
    u32 hlen = 0;
    if (cdta < 0 || !ah_utf_get_blob(&adpcm, 0, cdta, &d, &dlen))
      continue;
    if (chdr < 0 || !ah_utf_get_blob(&adpcm, 0, chdr, &h, &hlen))
      continue;
    *out_data = d;
    *out_len = dlen;
    *out_nch = ah_utf_get_i32(&adpcm, 0, cch, 1);
    *out_sfreq = (u32)ah_utf_get_i32(&adpcm, 0, cf, 22050);
    *out_nsmpl = (u32)ah_utf_get_i32(&adpcm, 0, cn2, 0);
    *out_loop = ah_utf_get_i32(&adpcm, 0, clp, 0) != 0;
    *out_hdr = h;
    *out_hdr_len = hlen;
    return true;
  }
  return false;
}

static void ah_plan_clear(AhCuePlan* plan)
{
  if (!plan)
    return;
  for (u32 i = 0; i < plan->nleaves; ++i)
  {
    AhLeafDef* l = &plan->leaves[i];
    if (l->kind == AH_LEAF_ADX && l->aax)
    {
      if (l->aax->refs > 0)
        --l->aax->refs;
    }
    else if (l->kind == AH_LEAF_ADPCM_WII && l->csb)
    {
      if (l->csb->refs > 0)
        --l->csb->refs;
    }
  }
  memset(plan, 0, sizeof(*plan));
}

static void ah_leaf_add_gain(AhLeafDef* l, float gain)
{
  if (l->gain <= 0.0f)
    l->gain = gain;
  else
    l->gain *= gain;
}

static u32 ah_hash_string(const char* s)
{
  u32 h = 2166136261u;
  for (; s && *s; ++s)
  {
    h ^= (u8)*s;
    h *= 16777619u;
  }
  return h ? h : 1u;
}

static u32 ah_voice_group_limit(const AhCachedCsb* csb, const char* group)
{
  if (!csb || !csb->has_vlg || !group || !*group)
    return 0;
  const AhUtf* t = &csb->vlg;
  const int cn = ah_utf_col(t, "vlgname");
  const int cl = ah_utf_col(t, "vlgnvoice");
  if (cn < 0 || cl < 0)
    return 0;
  for (u32 r = 0; r < t->nrows; ++r)
  {
    char name[64];
    if (!ah_utf_get_string(t, r, cn, name, sizeof(name)))
      continue;
    if (strcmp(name, group) == 0)
    {
      const s32 n = ah_utf_get_i32(t, r, cl, 0);
      return n > 0 ? (u32)n : 0u;
    }
  }
  return 0;
}

static bool ah_resolve_synth(AhCachedCsb* csb, const char* synth_name, float gain,
                             float pitch_cents, u32 delay_ms, int depth, AhCuePlan* plan,
                             const AhAisacCurve* inherited, u8 ninherited)
{
  if (!csb || !synth_name || depth > 8 || plan->nleaves >= AH_MAX_PLAN_LEAVES)
    return false;
  u32 row = 0;
  if (!ah_find_synth_row(csb, synth_name, &row, NULL))
    return false;
  const AhUtf* t = &csb->synth;
  const int ctype = ah_utf_col(t, "syntype");
  const int ccmplx = ah_utf_col(t, "cmplxtype");
  const int clnk = ah_utf_col(t, "lnkname");
  const int cvol = ah_utf_col(t, "volume");
  const int cpitch = ah_utf_col(t, "pitch");
  const int cdly = ah_utf_col(t, "dlytim");
  const int cprob = ah_utf_col(t, "probability");
  const int cisset = ah_utf_col(t, "issetname");
  const int ceg_dly = ah_utf_col(t, "eg_dly");
  const int ceg_atk = ah_utf_col(t, "eg_atk");
  const int ceg_hld = ah_utf_col(t, "eg_hld");
  const int ceg_dcy = ah_utf_col(t, "eg_dcy");
  const int ceg_rel = ah_utf_col(t, "eg_rel");
  const int ceg_sus = ah_utf_col(t, "eg_sus");
  const s32 syntype = ah_utf_get_i32(t, row, ctype, 0);
  const s32 cmplx = ah_utf_get_i32(t, row, ccmplx, 0);
  const s32 vol = ah_utf_get_i32(t, row, cvol, 1000);
  const s32 pitch = cpitch >= 0 ? ah_utf_get_i32(t, row, cpitch, 0) : 0;
  const s32 dly = ah_utf_get_i32(t, row, cdly, 0);
  (void)cprob;
  char lnk[1024];
  if (clnk < 0 || !ah_utf_get_string(t, row, clnk, lnk, sizeof(lnk)))
    return false;
  const float local_gain = gain * ((float)(vol > 0 ? vol : 0) / 1000.0f);
  const float local_pitch = pitch_cents + (float)pitch;
  const u32 total_delay_ms = delay_ms + (u32)(dly > 0 ? dly : 0);

  AhAisacCurve active[AH_MAX_LEAF_AISACS];
  u8 nactive = 0;
  for (u8 i = 0; i < ninherited && nactive < AH_MAX_LEAF_AISACS; ++i)
    active[nactive++] = inherited[i];
  if (cisset >= 0)
  {
    char isset[2048];
    if (ah_utf_get_string(t, row, cisset, isset, sizeof(isset)) && isset[0] &&
        strcmp(isset, "<NULL>") != 0)
    {
      char* line = isset;
      while (*line)
      {
        char* nl = strpbrk(line, "\r\n");
        if (nl)
          *nl = 0;
        while (*line == ' ' || *line == '\t')
          ++line;
        char* sep = strstr(line, "::");
        if (sep && nactive < AH_MAX_LEAF_AISACS)
        {
          *sep = 0;
          const char* cname = line;
          const char* path = sep + 2;
          AhAisacCurve curve;
          if (*cname && *path && ah_csb_read_aisac_curve(csb, cname, path, &curve))
            active[nactive++] = curve;
        }
        if (!nl)
          break;
        line = nl + 1;
      }
    }
  }

  if (syntype == 0)
  {
    AhLeafDef leaf;
    memset(&leaf, 0, sizeof(leaf));
    leaf.gain = local_gain;
    leaf.pitch_scale =
        (local_pitch > -2400.0f && local_pitch < 2400.0f)
            ? powf(2.0f, local_pitch / 1200.0f)
            : 1.0f;
    leaf.delay_frames = total_delay_ms * (AH_OUT_RATE / 1000);
    const s32 eg_dly = ceg_dly >= 0 ? ah_utf_get_i32(t, row, ceg_dly, 0) : 0;
    const s32 eg_atk = ceg_atk >= 0 ? ah_utf_get_i32(t, row, ceg_atk, 0) : 0;
    const s32 eg_hld = ceg_hld >= 0 ? ah_utf_get_i32(t, row, ceg_hld, 0) : 0;
    const s32 eg_dcy = ceg_dcy >= 0 ? ah_utf_get_i32(t, row, ceg_dcy, 0) : 0;
    const s32 eg_rel = ceg_rel >= 0 ? ah_utf_get_i32(t, row, ceg_rel, 0) : 0;
    const s32 eg_sus = ceg_sus >= 0 ? ah_utf_get_i32(t, row, ceg_sus, 1000) : 1000;
    leaf.env_dly_ms = (u16)(eg_dly < 0 ? 0 : (eg_dly > 60000 ? 60000 : eg_dly));
    leaf.env_atk_ms = (u16)(eg_atk < 0 ? 0 : (eg_atk > 60000 ? 60000 : eg_atk));
    leaf.env_hld_ms = (u16)(eg_hld < 0 ? 0 : (eg_hld > 60000 ? 60000 : eg_hld));
    leaf.env_dcy_ms = (u16)(eg_dcy < 0 ? 0 : (eg_dcy > 60000 ? 60000 : eg_dcy));
    leaf.env_sus = (u16)(eg_sus < 0 ? 0 : (eg_sus > 1000 ? 1000 : eg_sus));
    leaf.release_ms = (u16)(eg_rel < 0 ? 0 : (eg_rel > 2000 ? 2000 : eg_rel));
    for (u8 i = 0; i < nactive && i < AH_MAX_LEAF_AISACS; ++i)
      leaf.aisac[leaf.naisac++] = active[i];
    const int cgroup = ah_utf_col(t, "vl_gname");
    const int cprio = ah_utf_col(t, "vl_prio");
    if (cgroup >= 0)
    {
      char group[64];
      if (ah_utf_get_string(t, row, cgroup, group, sizeof(group)) && group[0] &&
          strcmp(group, "<NULL>") != 0)
      {
        const u32 limit = ah_voice_group_limit(csb, group);
        if (limit > 0)
        {
          leaf.voice_group = ((u64)ah_hash_string(csb->path) << 32) |
                             (u64)ah_hash_string(group);
          leaf.voice_group_limit = limit;
          if (cprio >= 0)
          {
            const s32 prio = ah_utf_get_i32(t, row, cprio, 0);
            leaf.voice_priority = (u8)(prio < 0 ? 0 : (prio > 255 ? 255 : prio));
          }
        }
      }
    }
    if (ah_ends_with_ci(lnk, ".aax"))
    {
      char path[AH_PATH_MAX];
      snprintf(path, sizeof(path), "sound/%s", lnk);
      AhCachedAax* aax = ah_get_aax(path);
      if (!aax)
        return false;
      leaf.kind = AH_LEAF_ADX;
      leaf.aax = aax;
      leaf.loop = 1; // segment lpflg decides; cue flags may clear this
      aax->refs++;
      plan->leaves[plan->nleaves++] = leaf;
      return true;
    }
    // Embedded Wii DSP ADPCM audio element.
    const u8* data = NULL;
    u32 data_len = 0, sfreq = 0, nsmpl = 0, hdr_len = 0;
    const u8* hdr = NULL;
    int nch = 0, loop = 0;
    if (!ah_find_sound_element(csb, lnk, &data, &data_len, &nch, &sfreq, &nsmpl, &loop,
                               &hdr, &hdr_len))
      return false;
    leaf.kind = AH_LEAF_ADPCM_WII;
    leaf.csb = csb;
    leaf.adpcm_header = hdr;
    leaf.adpcm_header_len = hdr_len;
    leaf.adpcm_data = data;
    leaf.adpcm_data_len = data_len;
    leaf.nsmpl = nsmpl;
    leaf.sfreq = sfreq ? sfreq : 22050;
    leaf.nch = nch > 0 ? nch : 1;
    leaf.loop = loop;
    leaf.gain = local_gain;
    leaf.delay_frames = total_delay_ms * (AH_OUT_RATE / 1000);
    csb->refs++;
    plan->leaves[plan->nleaves++] = leaf;
    return true;
  }

  if (syntype == 1)
  {
    // Newline-separated child synth names.  cmplxtype 0 is treated as a
    // parallel/layered stack (stage BGM main + fx, delayed composites);
    // other complex types pick one child (random/sequence variations).
    char children[16][256];
    int nchild = 0;
    const char* p = lnk;
    while (*p && nchild < 16)
    {
      while (*p == '\r' || *p == '\n')
        ++p;
      if (!*p)
        break;
      const char* start = p;
      while (*p && *p != '\r' && *p != '\n')
        ++p;
      size_t n = (size_t)(p - start);
      if (n >= sizeof(children[0]))
        n = sizeof(children[0]) - 1;
      memcpy(children[nchild], start, n);
      children[nchild][n] = 0;
      ++nchild;
    }
    if (nchild == 0)
      return false;
    if (cmplx == 0)
    {
      bool any = false;
      for (int i = 0; i < nchild; ++i)
      {
        if (ah_resolve_synth(csb, children[i], local_gain, local_pitch, total_delay_ms,
                             depth + 1, plan, active, nactive))
          any = true;
      }
      return any;
    }
    // Random variations (and one-shot combinations with cmplxtype != 0)
    // pick a single child per play; advance a small LCG so repeated cues
    // cycle through their recorded variations.
    static u32 s_variation_state = 0x9e3779b9u;
    s_variation_state = s_variation_state * 1664525u + 1013904223u;
    const int start = (int)((s_variation_state >> 16) % (u32)nchild);
    for (int k = 0; k < nchild; ++k)
    {
      const int idx = (start + k) % nchild;
      if (ah_resolve_synth(csb, children[idx], local_gain, local_pitch, total_delay_ms,
                           depth + 1, plan, active, nactive))
        return true;
    }
    return false;
  }
  return false;
}

static bool ah_build_plan_for_csb(AhCachedCsb* csb, u32 cue_id, AhCuePlan* plan)
{
  u32 crow = 0;
  if (!ah_find_cue_row(csb, cue_id, &crow))
    return false;
  const AhUtf* ct = &csb->cue;
  const int csynth = ah_utf_col(ct, "synth");
  const int cname = ah_utf_col(ct, "name");
  const int cflags = ah_utf_col(ct, "flags");
  char synth_name[256];
  if (csynth < 0 || !ah_utf_get_string(ct, crow, csynth, synth_name, sizeof(synth_name)))
    return false;
  if (cname >= 0)
    ah_utf_get_string(ct, crow, cname, plan->cue_name, sizeof(plan->cue_name));
  const u32 flags = cflags >= 0 ? (u32)ah_utf_get_i32(ct, crow, cflags, 0) : 0u;
  plan->cue_id = cue_id;
  ah_resolve_synth(csb, synth_name, 1.0f, 0.0f, 0, 0, plan, NULL, 0);
  // Cue flag bit 0 is the loop switch.  Some non-looping cues still carry
  // loop points on their child waveforms (e.g. one-shot gate/catapult/engine
  // effects); those must play through once and end instead of looping until
  // an explicit Stop that the game never issues.
  if ((flags & 1u) == 0u)
  {
    for (u32 i = 0; i < plan->nleaves; ++i)
      plan->leaves[i].loop = 0;
  }
  ah_trace("[ah] cue %u '%s' from %s -> %u leaves\n", cue_id, plan->cue_name,
           csb->path, plan->nleaves);
  for (u32 i = 0; i < plan->nleaves; ++i)
  {
    if (plan->leaves[i].naisac > 0)
      ah_trace("[ah] leaf %u aisac=%u\n", i, plan->leaves[i].naisac);
  }
  return plan->nleaves > 0;
}

static bool ah_csb_has_cue_raw(const u8* raw, u32 len, u32 cue_id)
{
  AhUtf root;
  if (!ah_utf_init(&root, raw, len))
    return false;
  const int cn = ah_utf_col(&root, "name");
  const int cu = ah_utf_col(&root, "utf");
  if (cn < 0 || cu < 0)
    return false;
  for (u32 r = 0; r < root.nrows; ++r)
  {
    char name[64];
    if (!ah_utf_get_string(&root, r, cn, name, sizeof(name)) || strcmp(name, "CUE") != 0)
      continue;
    const u8* blob = NULL;
    u32 blen = 0;
    if (!ah_utf_get_blob(&root, r, cu, &blob, &blen))
      continue;
    AhUtf cue;
    if (!ah_utf_init(&cue, blob, blen))
      return false;
    const int cid = ah_utf_col(&cue, "id");
    if (cid < 0)
      return false;
    for (u32 i = 0; i < cue.nrows; ++i)
    {
      if ((u32)ah_utf_get_i32(&cue, i, cid, -1) == cue_id)
        return true;
    }
  }
  return false;
}

static bool ah_path_is_jp_variant(const char* path)
{
  return path && strstr(path, "_j.") != NULL;
}

typedef struct
{
  u32 cue_id;
  char path[AH_PATH_MAX];
} AhCuePathCacheEntry;

#define AH_MAX_CUE_PATH_CACHE 512
static AhCuePathCacheEntry g_cue_path_cache[AH_MAX_CUE_PATH_CACHE];
static u32 g_cue_path_cache_next;

static bool ah_cue_path_cache_get(u32 cue_id, char* out_path, size_t cap)
{
  for (u32 i = 0; i < AH_MAX_CUE_PATH_CACHE; ++i)
  {
    if (g_cue_path_cache[i].cue_id == cue_id && g_cue_path_cache[i].path[0])
    {
      snprintf(out_path, cap, "%s", g_cue_path_cache[i].path);
      return true;
    }
  }
  return false;
}

static void ah_cue_path_cache_add(u32 cue_id, const char* path)
{
  if (!path || !*path)
    return;
  for (u32 i = 0; i < AH_MAX_CUE_PATH_CACHE; ++i)
  {
    if (g_cue_path_cache[i].cue_id == cue_id)
    {
      snprintf(g_cue_path_cache[i].path, AH_PATH_MAX, "%s", path);
      return;
    }
  }
  AhCuePathCacheEntry* e = &g_cue_path_cache[g_cue_path_cache_next++ % AH_MAX_CUE_PATH_CACHE];
  e->cue_id = cue_id;
  snprintf(e->path, sizeof(e->path), "%s", path);
}

static bool ah_find_csb_path_for_cue(u32 cue_id, char* out_path, size_t cap)
{
  if (ah_cue_path_cache_get(cue_id, out_path, cap))
  {
    AhCachedCsb* csb = ah_get_csb(out_path);
    if (csb && ah_find_cue_row(csb, cue_id, NULL))
      return true;
  }
  // Prefer sheets already parsed in memory; consecutive cues usually come
  // from the same bank and this avoids re-reading the CPK entries.
  for (u32 i = 0; i < AH_MAX_CSB_CACHE; ++i)
  {
    AhCachedCsb* csb = &g_csb_cache[i];
    if (csb->used && ah_find_cue_row(csb, cue_id, NULL))
    {
      snprintf(out_path, cap, "%s", csb->path);
      ah_cue_path_cache_add(cue_id, csb->path);
      return true;
    }
  }

  // Scan the archive's CSB entries; prefer English voice sheets over the
  // Japanese alternates when both exist.  The archive lists some entries more
  // than once, so collapse duplicates and parse each sheet through the normal
  // cache.  Re-reading and re-decompressing every CSB on each new cue caused
  // large audio hitches when a stage introduced a new sound bank.
  char* list = (char*)malloc(262144);
  if (!list)
    return false;
  const u32 count = colors_cpk_hle_list_files(".csb", list, 262144);
  const char* unique[512];
  u32 nuniq = 0;
  const char* p = list;
  for (u32 i = 0; i < count && *p; ++i)
  {
    const char* end = p + strlen(p);
    bool dup = false;
    for (u32 k = 0; k < nuniq; ++k)
    {
      if (strcmp(unique[k], p) == 0)
      {
        dup = true;
        break;
      }
    }
    if (!dup && nuniq < (u32)(sizeof(unique) / sizeof(unique[0])))
      unique[nuniq++] = p;
    p = end + 1;
  }
  bool found = false;
  for (int pass = 0; pass < 2 && !found; ++pass)
  {
    for (u32 i = 0; i < nuniq; ++i)
    {
      const char* path = unique[i];
      const bool is_jp = ah_path_is_jp_variant(path);
      if ((pass == 0 && is_jp) || (pass == 1 && !is_jp))
        continue;
      AhCachedCsb* csb = ah_get_csb(path);
      if (csb && ah_find_cue_row(csb, cue_id, NULL))
      {
        snprintf(out_path, cap, "%s", csb->path);
        ah_cue_path_cache_add(cue_id, csb->path);
        found = true;
        break;
      }
    }
  }
  free(list);
  return found;
}

static bool ah_resolve_cue(u32 cue_id, AhCuePlan* plan)
{
  memset(plan, 0, sizeof(*plan));
  char path[AH_PATH_MAX];
  if (!ah_find_csb_path_for_cue(cue_id, path, sizeof(path)))
    return false;
  AhCachedCsb* csb = ah_get_csb(path);
  if (!csb)
    return false;
  if (!ah_build_plan_for_csb(csb, cue_id, plan))
  {
    ah_plan_clear(plan);
    return false;
  }
  plan->valid = true;
  return true;
}

// ---------------------------------------------------------------------------
// Codec decoders.
// ---------------------------------------------------------------------------

typedef struct
{
  bool active;
  u32 player_idx;
  u64 start_order;
  AhLeafDef leaf;

  // Common resampling state.
  double step;
  double phase;
  bool decoder_ready;
  bool src_done;
  s16 prev_l, prev_r;
  s16 curr_l, curr_r;
  u32 delay_frames;
  u32 env_frame;
  u32 fade_left;
  u32 fade_total;

  // ADX state (external AAX stream).
  u32 aax_seg;
  const u8* adx_data;
  u32 adx_data_len;
  u32 adx_data_off;
  u32 adx_nsamp;
  u32 adx_rate;
  int adx_channels;
  int adx_coef1, adx_coef2;
  int adx_s1[2], adx_s2[2];
  s16 adx_pcm[2][32];
  u32 adx_frame_idx;
  int adx_frame_pos;
  u32 adx_sample_pos;
  u8 adx_loop;

  // Wii DSP ADPCM state (embedded in CSB).
  u32 adpcm_sample_idx;
  int adpcm_nch;
  u32 adpcm_rate;
  int adpcm_loop;
  int adpcm_coefs[2][8][2];
  u32 adpcm_ch_off[2];
  u32 adpcm_byte_pos[2];
  int adpcm_frame_pos[2];
  int adpcm_yn1[2], adpcm_yn2[2];
  int adpcm_scale[2];
  int adpcm_coef_idx[2];
  u8 adpcm_frame[2][8];
} AhVoice;

static int ah_adx_coeffs(u32 cutoff, u32 rate, int* c1, int* c2)
{
  if (rate == 0)
    rate = 48000;
  double x = (double)cutoff;
  double y = (double)rate;
  double z = cos(2.0 * M_PI * x / y);
  double a = 1.4142135623730951 - z;
  double b = 1.4142135623730951 - 1.0;
  double c = (a - sqrt((a + b) * (a - b))) / b;
  int16_t coef1 = (int16_t)(c * 8192.0);
  int16_t coef2 = (int16_t)(c * c * -4096.0);
  *c1 = coef1;
  *c2 = coef2;
  return 0;
}

static bool ah_adx_load_segment(AhVoice* v, u32 seg_index)
{
  AhCachedAax* aax = v->leaf.aax;
  if (!aax || seg_index >= aax->nseg)
    return false;
  const AhAaxSegment* seg = &aax->segs[seg_index];
  const u8* d = seg->data;
  const u32 len = seg->len;
  if (len < 0x28 || d[0] != 0x80 || d[1] != 0x00)
    return false;
  u32 hdr = (u32)ah_rb16(d + 2) + 4;
  if (hdr > len || hdr < 8)
    return false;
  const int ch = d[7];
  if (ch <= 0 || ch > 2)
    return false;
  u32 rate = ah_rb32(d + 8);
  if (rate == 0)
    rate = 48000;
  u32 nsamp = ah_rb32(d + 12);
  if (nsamp == 0)
    return false;
  u32 cutoff = ah_rb16(d + 0x10);
  u16 version = ah_rb16(d + 0x12);
  int c1 = 0, c2 = 0;
  ah_adx_coeffs(cutoff, rate, &c1, &c2);
  v->aax_seg = seg_index;
  v->adx_data = d;
  v->adx_data_len = len;
  v->adx_data_off = hdr;
  v->adx_nsamp = nsamp;
  v->adx_rate = rate;
  v->adx_channels = ch;
  v->adx_coef1 = c1;
  v->adx_coef2 = c2;
  v->adx_frame_idx = 0;
  v->adx_frame_pos = 32;
  v->adx_sample_pos = 0;
  v->adx_loop = (u8)(v->leaf.loop ? seg->loop : 0);
  for (int i = 0; i < 2; ++i)
  {
    v->adx_s1[i] = 0;
    v->adx_s2[i] = 0;
    v->adx_pcm[i][0] = 0;
  }
  (void)version;
  return true;
}

static bool ah_adx_decode_frame(AhVoice* v)
{
  const int ch = v->adx_channels;
  const u32 fbytes = 18u * (u32)ch;
  const u64 off = (u64)v->adx_frame_idx * fbytes;
  if (off + fbytes > v->adx_data_len || v->adx_data_off + off + fbytes > v->adx_data_len)
    return false;
  const u8* f = v->adx_data + v->adx_data_off + (u32)off;
  int ncoef1 = v->adx_coef1, ncoef2 = v->adx_coef2;
  for (int c = 0; c < ch; ++c)
  {
    const u8* fb = f + (u32)c * 18u;
    const int scale = (int)ah_rb16(fb);
    if (scale & 0x8000)
      return false;
    int s1 = v->adx_s1[c], s2 = v->adx_s2[c];
    for (int i = 0; i < 32; ++i)
    {
      const u8 byte = fb[2 + i / 2];
      int nib = (i & 1) ? (byte & 0x0F) : (byte >> 4);
      if (nib >= 8)
        nib -= 16;
      int s0 = nib * scale + ((ncoef1 * s1 + ncoef2 * s2) >> 12);
      if (s0 > 32767)
        s0 = 32767;
      else if (s0 < -32768)
        s0 = -32768;
      s2 = s1;
      s1 = s0;
      v->adx_pcm[c][i] = (s16)s0;
    }
    v->adx_s1[c] = s1;
    v->adx_s2[c] = s2;
  }
  ++v->adx_frame_idx;
  v->adx_frame_pos = 0;
  return true;
}

static bool ah_adx_next_raw(AhVoice* v, s16* out_l, s16* out_r)
{
  for (int guard = 0; guard < 4; ++guard)
  {
    if (v->adx_sample_pos >= v->adx_nsamp)
    {
      if (v->adx_loop)
      {
        if (!ah_adx_load_segment(v, v->aax_seg))
          return false;
        continue;
      }
      if (v->aax_seg + 1 < v->leaf.aax->nseg &&
          ah_adx_load_segment(v, v->aax_seg + 1))
        continue;
      return false;
    }
    if (v->adx_frame_pos >= 32)
    {
      if (!ah_adx_decode_frame(v))
      {
        // Treat a truncated stream as end of this segment.
        v->adx_sample_pos = v->adx_nsamp;
        continue;
      }
    }
    const int pos = v->adx_frame_pos++;
    ++v->adx_sample_pos;
    if (v->adx_channels == 1)
    {
      *out_l = *out_r = v->adx_pcm[0][pos];
    }
    else
    {
      *out_l = v->adx_pcm[0][pos];
      *out_r = v->adx_pcm[1][pos];
    }
    return true;
  }
  return false;
}

static u32 ah_align8(u32 v)
{
  return (v + 7u) & ~7u;
}

static bool ah_adpcm_init(AhVoice* v)
{
  const AhLeafDef* l = &v->leaf;
  if (!l->adpcm_header || !l->adpcm_data || l->nch <= 0 || l->nsmpl == 0)
    return false;
  v->adpcm_nch = l->nch > 2 ? 2 : l->nch;
  v->adpcm_rate = l->sfreq ? l->sfreq : 22050;
  v->adpcm_loop = l->loop;
  v->adpcm_sample_idx = 0;
  u32 ch0_bytes = 0;
  for (int ch = 0; ch < v->adpcm_nch; ++ch)
  {
    const u8* h = l->adpcm_header + (u32)ch * 0x60u;
    if ((u32)(ch * 0x60 + 0x60) > l->adpcm_header_len)
      return false;
    for (int i = 0; i < 8; ++i)
    {
      v->adpcm_coefs[ch][i][0] = (int)(s16)ah_rb16(h + 0x1c + (u32)i * 4u);
      v->adpcm_coefs[ch][i][1] = (int)(s16)ah_rb16(h + 0x1c + (u32)i * 4u + 2u);
    }
    v->adpcm_yn1[ch] = 0;
    v->adpcm_yn2[ch] = 0;
    v->adpcm_frame_pos[ch] = 14;
    v->adpcm_scale[ch] = 0;
    v->adpcm_coef_idx[ch] = 0;
    const u32 nibbles = ah_rb32(h + 4);
    u32 bytes = (nibbles + 1u) / 2u;
    if (bytes == 0)
      bytes = (l->nsmpl * 2u + 13u) / 14u * 7u + (l->nsmpl + 13u) / 14u;
    if (ch == 0)
      ch0_bytes = bytes;
  }
  v->adpcm_ch_off[0] = 0;
  v->adpcm_ch_off[1] = ah_align8(ch0_bytes);
  for (int ch = 0; ch < 2; ++ch)
  {
    v->adpcm_byte_pos[ch] = v->adpcm_ch_off[ch];
    if (ch >= v->adpcm_nch)
      v->adpcm_byte_pos[ch] = 0;
  }
  return true;
}

static bool ah_adpcm_next_raw(AhVoice* v, s16* out_l, s16* out_r)
{
  if (v->adpcm_nch <= 0)
    return false;
  if (v->adpcm_sample_idx >= v->leaf.nsmpl)
  {
    if (!v->adpcm_loop)
      return false;
    v->adpcm_sample_idx = 0;
    for (int ch = 0; ch < v->adpcm_nch; ++ch)
    {
      v->adpcm_yn1[ch] = 0;
      v->adpcm_yn2[ch] = 0;
      v->adpcm_frame_pos[ch] = 14;
      v->adpcm_byte_pos[ch] = v->adpcm_ch_off[ch];
    }
  }
  s16 samp[2] = {0, 0};
  for (int ch = 0; ch < v->adpcm_nch; ++ch)
  {
    if (v->adpcm_frame_pos[ch] >= 14)
    {
      u32 bp = v->adpcm_byte_pos[ch];
      memset(v->adpcm_frame[ch], 0, 8);
      for (u32 i = 0; i < 8; ++i)
      {
        if (bp + i < v->leaf.adpcm_data_len)
          v->adpcm_frame[ch][i] = v->leaf.adpcm_data[bp + i];
      }
      const u8 h = v->adpcm_frame[ch][0];
      v->adpcm_coef_idx[ch] = (h >> 4) & 7;
      v->adpcm_scale[ch] = 1 << (h & 0x0F);
      v->adpcm_byte_pos[ch] += 8;
      v->adpcm_frame_pos[ch] = 0;
    }
    const int fp = v->adpcm_frame_pos[ch]++;
    const u8 byte = v->adpcm_frame[ch][1 + fp / 2];
    int nib = (fp & 1) ? (byte & 0x0F) : (byte >> 4);
    if (nib >= 8)
      nib -= 16;
    const int ci = v->adpcm_coef_idx[ch];
    const int c1 = v->adpcm_coefs[ch][ci][0];
    const int c2 = v->adpcm_coefs[ch][ci][1];
    int val = v->adpcm_scale[ch] * nib +
              ((0x400 + c1 * v->adpcm_yn1[ch] + c2 * v->adpcm_yn2[ch]) >> 11);
    if (val > 32767)
      val = 32767;
    else if (val < -32768)
      val = -32768;
    v->adpcm_yn2[ch] = v->adpcm_yn1[ch];
    v->adpcm_yn1[ch] = val;
    samp[ch] = (s16)val;
  }
  ++v->adpcm_sample_idx;
  if (v->adpcm_nch == 1)
  {
    *out_l = *out_r = samp[0];
  }
  else
  {
    *out_l = samp[0];
    *out_r = samp[1];
  }
  return true;
}

static bool ah_voice_next_raw(AhVoice* v, s16* l, s16* r)
{
  if (v->leaf.kind == AH_LEAF_ADX)
    return ah_adx_next_raw(v, l, r);
  return ah_adpcm_next_raw(v, l, r);
}

static bool ah_voice_init(AhVoice* v, u32 player_idx, const AhLeafDef* leaf)
{
  memset(v, 0, sizeof(*v));
  v->active = true;
  v->player_idx = player_idx;
  v->leaf = *leaf;
  v->delay_frames = leaf->delay_frames;
  if (leaf->kind == AH_LEAF_ADX)
  {
    if (!ah_adx_load_segment(v, 0))
      return false;
    v->step = (double)v->adx_rate / (double)AH_OUT_RATE;
  }
  else
  {
    if (!ah_adpcm_init(v))
      return false;
    v->step = (double)v->adpcm_rate / (double)AH_OUT_RATE;
  }
  if (!(v->step > 0.0))
    v->step = 1.0;
  if (leaf->pitch_scale > 0.0f && isfinite(leaf->pitch_scale))
    v->step *= (double)leaf->pitch_scale;
  return true;
}

static float ah_aisac_eval(const AhAisacCurve* c, float value)
{
  if (!c || c->npoints == 0)
    return 1.0f;
  const float denom = c->imax - c->imin;
  float norm;
  if (fabsf(denom) > 1e-9f)
    norm = (value - c->imin) / denom;
  else
    norm = value >= c->imin ? 1.0f : 0.0f;
  if (norm < 0.0f)
    norm = 0.0f;
  else if (norm > 1.0f)
    norm = 1.0f;
  const float x = norm * 10000.0f;
  const u32 n = c->npoints;
  float out;
  if (x <= (float)c->in[0])
  {
    out = (float)c->out[0];
  }
  else if (x >= (float)c->in[n - 1])
  {
    out = (float)c->out[n - 1];
  }
  else
  {
    out = (float)c->out[n - 1];
    for (u32 i = 1; i < n; ++i)
    {
      if (x <= (float)c->in[i])
      {
        const float span = (float)c->in[i] - (float)c->in[i - 1];
        if (span > 0.0f)
        {
          const float t = (x - (float)c->in[i - 1]) / span;
          out = (float)c->out[i - 1] + ((float)c->out[i] - (float)c->out[i - 1]) * t;
        }
        else
        {
          out = (float)c->out[i];
        }
        break;
      }
    }
  }
  float gain = c->omin + (out / 10000.0f) * (c->omax - c->omin);
  if (!isfinite(gain) || gain < 0.0f)
    gain = 0.0f;
  else if (gain > 4.0f)
    gain = 4.0f;
  return gain;
}

static float ah_leaf_aisac_gain(const AhLeafDef* leaf, u32 player_idx)
{
  float g = 1.0f;
  for (u8 i = 0; i < leaf->naisac && i < AH_MAX_LEAF_AISACS; ++i)
  {
    const AhAisacCurve* c = &leaf->aisac[i];
    g *= ah_aisac_eval(c, ah_aisac_control_get(player_idx, c->control_slot));
  }
  return g;
}

static float ah_envelope_gain(const AhLeafDef* leaf, u32 frame)
{
  const u32 fr_per_ms = AH_OUT_RATE / 1000u;
  u32 delay = (u32)leaf->env_dly_ms * fr_per_ms;
  if (frame < delay)
    return 0.0f;
  frame -= delay;
  const u32 attack = (u32)leaf->env_atk_ms * fr_per_ms;
  if (frame < attack)
    return (float)frame / (float)attack;
  frame -= attack;
  const u32 hold = (u32)leaf->env_hld_ms * fr_per_ms;
  if (frame < hold)
    return 1.0f;
  frame -= hold;
  const float sustain = (float)leaf->env_sus / 1000.0f;
  const u32 decay = (u32)leaf->env_dcy_ms * fr_per_ms;
  if (frame < decay)
  {
    const float t = (float)frame / (float)decay;
    return 1.0f + (sustain - 1.0f) * t;
  }
  return sustain;
}

// Mix one active voice into a block of 48 kHz output frames.  Voice state stays
// in registers across the whole block and accumulation keeps the same per-frame
// voice order as the old frame-at-a-time mixer.
static void ah_voice_mix_block(AhVoice* v, float master_gain, float* mix_l,
                               float* mix_r, u32 frames)
{
  const float voice_gain =
      v->leaf.gain * master_gain * ah_leaf_aisac_gain(&v->leaf, v->player_idx);
  const u32 env_total =
      ((u32)v->leaf.env_dly_ms + v->leaf.env_atk_ms + v->leaf.env_hld_ms +
       v->leaf.env_dcy_ms) *
      (AH_OUT_RATE / 1000u);
  for (u32 f = 0; f < frames; ++f)
  {
    if (!v->active)
      return;
    if (v->delay_frames > 0)
    {
      --v->delay_frames;
      continue;
    }
    if (!v->decoder_ready)
    {
      s16 l0 = 0, r0 = 0;
      if (!ah_voice_next_raw(v, &l0, &r0))
      {
        v->active = false;
        return;
      }
      v->prev_l = l0;
      v->prev_r = r0;
      v->curr_l = l0;
      v->curr_r = r0;
      s16 l1 = 0, r1 = 0;
      if (ah_voice_next_raw(v, &l1, &r1))
      {
        v->curr_l = l1;
        v->curr_r = r1;
      }
      else
      {
        v->src_done = true;
      }
      v->phase = 0.0;
      v->decoder_ready = true;
    }

    while (v->phase >= 1.0)
    {
      if (v->src_done)
        break;
      v->prev_l = v->curr_l;
      v->prev_r = v->curr_r;
      s16 l = 0, r = 0;
      if (!ah_voice_next_raw(v, &l, &r))
      {
        v->src_done = true;
        v->phase = 0.0;
        break;
      }
      v->curr_l = l;
      v->curr_r = r;
      v->phase -= 1.0;
    }

    if (v->src_done)
    {
      v->active = false;
      return;
    }

    const double t = v->phase;
    const double dl = (double)v->curr_l - (double)v->prev_l;
    const double dr = (double)v->curr_r - (double)v->prev_r;
    float fade = 1.0f;
    bool fade_done = false;
    if (v->fade_left > 0 && v->fade_total > 0)
    {
      fade = (float)v->fade_left / (float)v->fade_total;
      if (--v->fade_left == 0)
        fade_done = true;
    }
    const u32 ef = v->env_frame++;
    const float env_gain = ah_envelope_gain(&v->leaf, ef);
    const float out_l =
        (float)(((double)v->prev_l + dl * t) / 32768.0) * voice_gain * fade * env_gain;
    const float out_r =
        (float)(((double)v->prev_r + dr * t) / 32768.0) * voice_gain * fade * env_gain;
    mix_l[f] += out_l;
    mix_r[f] += out_r;
    if (fade_done || (v->leaf.env_sus == 0 && env_total > 0 && ef >= env_total))
    {
      v->active = false;
      return;
    }
    v->phase += v->step;
    if (v->phase >= 2.0)
      v->phase = 1.999999; // guard against pathological sample-rate metadata
  }
}

// ---------------------------------------------------------------------------
// Player state and mixer.
// ---------------------------------------------------------------------------

typedef struct
{
  bool used;
  u32 primary;
  int status;        // 0=stop, 1=prep, 2=playing, 3=paused/ended, 4=error
  float volume;
  float pan;
  u32 flags;
  bool paused;
  AhCuePlan plan;
  s64 voice_start[AH_MAX_VOICES];
  u32 voice_count;
} AhPlayer;

static AhPlayer g_players[AH_MAX_PLAYERS];
static AhVoice g_voices[AH_MAX_VOICES];
static AhCuePlan g_temp_plan;
static u64 g_voice_start_order;

static AhPlayer* ah_find_player(u32 primary, bool create)
{
  for (u32 i = 0; i < AH_MAX_PLAYERS; ++i)
  {
    if (g_players[i].used && g_players[i].primary == primary)
      return &g_players[i];
  }
  if (!create)
    return NULL;
  for (u32 i = 0; i < AH_MAX_PLAYERS; ++i)
  {
    if (!g_players[i].used)
    {
      memset(&g_players[i], 0, sizeof(g_players[i]));
      g_players[i].used = true;
      g_players[i].primary = primary;
      g_players[i].volume = 1.0f;
      g_players[i].status = 0;
      ah_aisac_control_clear(i);
      return &g_players[i];
    }
  }
  return NULL;
}

static void ah_player_stop_voices_ex(AhPlayer* p, bool use_release)
{
  if (!p)
    return;
  for (u32 i = 0; i < AH_MAX_VOICES; ++i)
  {
    AhVoice* v = &g_voices[i];
    if (!v->active || v->player_idx >= AH_MAX_PLAYERS ||
        &g_players[v->player_idx] != p)
      continue;
    if (use_release && v->delay_frames == 0 && v->leaf.release_ms > 0 &&
        v->fade_left == 0)
    {
      u32 frames = (u32)v->leaf.release_ms * (AH_OUT_RATE / 1000u);
      if (frames == 0u)
        frames = 1u;
      v->fade_left = frames;
      v->fade_total = frames;
    }
    else
    {
      v->active = false;
    }
  }
  p->voice_count = 0;
}

static void ah_player_stop_voices(AhPlayer* p)
{
  ah_player_stop_voices_ex(p, false);
}

// The boost ignition cue (sn_boost) and its sustain loop (sn_boost_loop) are
// started on separate players, but the game only explicitly stops the sustain
// player when boost ends.  Retire the associated ignition cue as well (using
// the leaf's release envelope), without touching an ignition started after the
// loop being stopped.
static void ah_player_stop_older_cue(u32 cue_id, u64 before_order, const AhPlayer* except)
{
  for (u32 i = 0; i < AH_MAX_PLAYERS; ++i)
  {
    AhPlayer* q = &g_players[i];
    if (!q->used || q == except || q->plan.cue_id != cue_id)
      continue;
    bool stop = false;
    for (u32 v = 0; v < AH_MAX_VOICES; ++v)
    {
      if (g_voices[v].active && g_voices[v].player_idx < AH_MAX_PLAYERS &&
          &g_players[g_voices[v].player_idx] == q &&
          g_voices[v].start_order < before_order)
      {
        stop = true;
        break;
      }
    }
    if (stop)
    {
      ah_player_stop_voices_ex(q, true);
      q->status = 0;
      q->paused = false;
    }
  }
}

static void ah_player_release(AhPlayer* p)
{
  if (!p)
    return;
  ah_player_stop_voices(p);
  ah_plan_clear(&p->plan);
  p->status = 0;
  p->paused = false;
}

// CRI voice-limit groups cap how many voices of a named group may sound at
// once.  When a group is full the oldest/lowest-priority voice is stolen; a
// lower-priority newcomer that cannot displace an active voice is skipped.
static bool ah_voice_limit_allow(const AhLeafDef* leaf)
{
  if (!leaf || leaf->voice_group == 0u || leaf->voice_group_limit == 0u)
    return true;
  for (;;)
  {
    u32 count = 0;
    s32 victim = -1;
    u8 victim_prio = 255;
    u64 victim_order = UINT64_MAX;
    for (u32 i = 0; i < AH_MAX_VOICES; ++i)
    {
      AhVoice* v = &g_voices[i];
      if (!v->active || v->leaf.voice_group != leaf->voice_group)
        continue;
      ++count;
      if (victim < 0 || v->leaf.voice_priority < victim_prio ||
          (v->leaf.voice_priority == victim_prio && v->start_order < victim_order))
      {
        victim = (s32)i;
        victim_prio = v->leaf.voice_priority;
        victim_order = v->start_order;
      }
    }
    if (count < leaf->voice_group_limit)
      return true;
    if (victim < 0)
      return true;
    if (victim_prio > leaf->voice_priority)
      return false;
    AhVoice* v = &g_voices[victim];
    v->active = false;
    if (v->player_idx < AH_MAX_PLAYERS)
    {
      AhPlayer* owner = &g_players[v->player_idx];
      if (owner->voice_count > 0u)
        --owner->voice_count;
      if (owner->voice_count == 0u && owner->status == 2)
        owner->status = 0;
    }
  }
}

static bool ah_player_start_cue(AhPlayer* p)
{
  if (!p)
    return false;
  ah_player_stop_voices(p);
  if (!p->plan.valid || p->plan.nleaves == 0)
    return false;
  u32 player_idx = (u32)(p - g_players);
  for (u32 l = 0; l < p->plan.nleaves && p->voice_count < 16u; ++l)
  {
    AhVoice* slot = NULL;
    for (u32 i = 0; i < AH_MAX_VOICES; ++i)
    {
      if (!g_voices[i].active)
      {
        slot = &g_voices[i];
        break;
      }
    }
    if (!slot)
      break;
    AhVoice tmp;
    if (!ah_voice_init(&tmp, player_idx, &p->plan.leaves[l]))
      continue;
    if (!ah_voice_limit_allow(&p->plan.leaves[l]))
      continue;
    tmp.start_order = ++g_voice_start_order;
    *slot = tmp;
    ++p->voice_count;
  }
  if (p->voice_count == 0u)
  {
    p->status = 0;
    return false;
  }
  p->status = 2; // playing immediately (sources are fully available locally)
  p->paused = false;
  return true;
}

static inline s32 ah_float_to_s32(float value)
{
#if defined(__x86_64__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
  return _mm_cvtss_si32(_mm_set_ss(value));
#else
  return (s32)lrintf(value);
#endif
}

extern void colors_movie_hle_mix_audio(float* mix_l, float* mix_r, unsigned frames)
    __attribute__((visibility("hidden")));

static void ah_mix_samples(s16* out, u32 frames)
{
  // Player master volume is already folded in via the SoundPlayer update
  // (slot 0x50).  Keep a modest fixed headroom for layered BGM main+fx.
  const float master = 0.72f;
  AhVoice* active[AH_MAX_VOICES];
  float active_gain[AH_MAX_VOICES];
  u32 active_count = 0;
  if (frames != 0)
  {
    for (u32 v = 0; v < AH_MAX_VOICES; ++v)
    {
      AhVoice* vo = &g_voices[v];
      if (!vo->active || vo->player_idx >= AH_MAX_PLAYERS)
        continue;
      AhPlayer* owner = &g_players[vo->player_idx];
      if (!owner->used || owner->paused)
        continue;
      // Releasing voices continue to mix even after their player reports stopped.
      if (owner->status != 2 && vo->fade_left == 0)
        continue;
      const float pvol = owner->volume > 0.0f ? owner->volume : 0.0f;
      active[active_count] = vo;
      active_gain[active_count++] = master * pvol;
    }
  }
  float mix_l[AH_OUT_CHUNK];
  float mix_r[AH_OUT_CHUNK];
  if (frames > AH_OUT_CHUNK)
    frames = AH_OUT_CHUNK;
  memset(mix_l, 0, (size_t)frames * sizeof(float));
  memset(mix_r, 0, (size_t)frames * sizeof(float));
  for (u32 i = 0; i < active_count; ++i)
    ah_voice_mix_block(active[i], active_gain[i], mix_l, mix_r, frames);
  colors_movie_hle_mix_audio(mix_l, mix_r, frames);
  for (u32 f = 0; f < frames; ++f)
  {
    float l = mix_l[f], r = mix_r[f];
    // Soft-limit the mix to avoid harsh clipping on layered passages.
    if (l > 1.0f)
      l = 1.0f;
    else if (l < -1.0f)
      l = -1.0f;
    if (r > 1.0f)
      r = 1.0f;
    else if (r < -1.0f)
      r = -1.0f;
    s32 il = ah_float_to_s32(l * 32767.0f);
    s32 ir = ah_float_to_s32(r * 32767.0f);
    if (il > 32767) il = 32767;
    if (il < -32768) il = -32768;
    if (ir > 32767) ir = 32767;
    if (ir < -32768) ir = -32768;
    out[f * 2 + 0] = (s16)il;
    out[f * 2 + 1] = (s16)ir;
  }

  // Retire players whose one-shot cues have fully finished.
  for (u32 pidx = 0; pidx < AH_MAX_PLAYERS; ++pidx)
  {
    AhPlayer* p = &g_players[pidx];
    if (!p->used || p->status != 2 || p->voice_count == 0)
      continue;
    bool any = false;
    for (u32 v = 0; v < AH_MAX_VOICES; ++v)
    {
      if (g_voices[v].active && g_voices[v].player_idx == pidx)
      {
        any = true;
        break;
      }
    }
    if (!any)
    {
      p->status = 0;
      p->voice_count = 0;
    }
  }
}

// ---------------------------------------------------------------------------
// Host audio submission and timebase pacing.
// ---------------------------------------------------------------------------

typedef void (*AhSubmitFn)(const short*, unsigned);
typedef unsigned long long (*AhTicksFn)(void);
static AhSubmitFn g_submit_fn;
static AhTicksFn g_ticks_fn;
static bool g_bridge_tried;
static FILE* g_raw_dump;
static bool g_raw_tried;
static u64 g_last_timebase;
static bool g_have_timebase;
static double g_sample_accum;
static s16 g_pending[AH_OUT_CHUNK * 2];
static u32 g_pending_frames;
static u32 g_tick_divider;

static void ah_init_bridge(void)
{
  if (g_bridge_tried)
    return;
  g_bridge_tried = true;
#if defined(_WIN32)
  HMODULE hm = GetModuleHandleA(NULL);
  if (hm)
  {
    g_submit_fn = (AhSubmitFn)(void*)GetProcAddress(hm, "colors_runtime_audio_hle_submit");
    g_ticks_fn = (AhTicksFn)(void*)GetProcAddress(hm, "colors_runtime_audio_hle_ticks");
  }
#else
  if (colors_runtime_audio_hle_submit)
    g_submit_fn = colors_runtime_audio_hle_submit;
  if (colors_runtime_audio_hle_ticks)
    g_ticks_fn = colors_runtime_audio_hle_ticks;
#endif
#if !defined(_WIN32)
  if (colors_runtime_audio_hle_active)
    colors_runtime_audio_hle_active(1);
#endif
  const char* raw = getenv("COLORS_AUDIO_HLE_RAW");
  if (raw && *raw)
  {
    g_raw_dump = fopen(raw, "wb");
    g_raw_tried = true;
  }
}

static void ah_submit(const s16* samples, u32 frames)
{
  if (!g_submit_fn)
    return;
  g_submit_fn(samples, frames);
}

static void ah_flush_pending(void)
{
  if (g_pending_frames == 0)
    return;
  if (g_submit_fn)
    ah_submit(g_pending, g_pending_frames);
  if (g_raw_dump)
  {
    fwrite(g_pending, sizeof(s16), (size_t)g_pending_frames * 2, g_raw_dump);
    fflush(g_raw_dump);
  }
  g_pending_frames = 0;
}

static void ah_generate_frames(u32 frames)
{
  while (frames > 0)
  {
    u32 space = AH_OUT_CHUNK - g_pending_frames;
    u32 take = frames < space ? frames : space;
    ah_mix_samples(g_pending + g_pending_frames * 2, take);
    g_pending_frames += take;
    frames -= take;
    if (g_pending_frames == AH_OUT_CHUNK)
      ah_flush_pending();
  }
}

// ---------------------------------------------------------------------------
// Dedicated audio mixing worker.
//
// The guest CPU thread only queues sample-count requests and drains finished
// PCM from the ring; ADPCM/ADX decoding, voice mixing/resampling and movie
// audio mixing happen on this worker.
// ---------------------------------------------------------------------------

#if !defined(_WIN32)
#define AH_RING_FRAMES 32768u
#define AH_REQ_BATCH 128u
static s16 g_ah_ring[AH_RING_FRAMES * 2];
static u32 g_ah_ring_read;
static u32 g_ah_ring_write;
static u32 g_ah_req_frames;
static u32 g_ah_req_local;
static pthread_mutex_t g_ah_io_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ah_req_cond = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_ah_space_cond = PTHREAD_COND_INITIALIZER;
static pthread_t g_ah_worker_thread;
static bool g_ah_worker_started;
static bool g_ah_worker_failed;

static void* ah_audio_worker_main(void* arg)
{
  (void)arg;
  for (;;)
  {
    u32 take = 0;
    u32 write_pos = 0;
    pthread_mutex_lock(&g_ah_io_mutex);
    for (;;)
    {
      u32 req = g_ah_req_frames;
      if (req > AH_OUT_CHUNK)
        req = AH_OUT_CHUNK;
      if (req == 0u)
      {
        pthread_cond_wait(&g_ah_req_cond, &g_ah_io_mutex);
        continue;
      }
      const u32 used = g_ah_ring_write - g_ah_ring_read;
      if (used >= AH_RING_FRAMES || AH_RING_FRAMES - used < req)
      {
        pthread_cond_wait(&g_ah_space_cond, &g_ah_io_mutex);
        continue;
      }
      take = req;
      g_ah_req_frames -= take;
      write_pos = g_ah_ring_write;
      break;
    }
    pthread_mutex_unlock(&g_ah_io_mutex);

    s16 mixed[AH_OUT_CHUNK * 2];
    AH_LOCK();
    ah_mix_samples(mixed, take);
    AH_UNLOCK();

    pthread_mutex_lock(&g_ah_io_mutex);
    for (u32 i = 0; i < take; ++i)
    {
      const u32 p = (write_pos + i) % AH_RING_FRAMES;
      g_ah_ring[p * 2u + 0u] = mixed[i * 2u + 0u];
      g_ah_ring[p * 2u + 1u] = mixed[i * 2u + 1u];
    }
    __atomic_store_n(&g_ah_ring_write, write_pos + take, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_ah_io_mutex);
  }
  return NULL;
}

static bool ah_audio_worker_ensure(void)
{
  if (g_ah_worker_started)
    return true;
  if (g_ah_worker_failed)
    return false;
  const char* sync_env = getenv("COLORS_AUDIO_HLE_SYNC");
  if (sync_env && *sync_env && *sync_env != '0')
  {
    g_ah_worker_failed = true;
    return false;
  }
  if (pthread_create(&g_ah_worker_thread, NULL, ah_audio_worker_main, NULL) != 0)
  {
    g_ah_worker_failed = true;
    return false;
  }
  pthread_detach(g_ah_worker_thread);
  g_ah_worker_started = true;
  return true;
}

static void ah_audio_drain_ring(void)
{
  for (;;)
  {
    if (__atomic_load_n(&g_ah_ring_write, __ATOMIC_ACQUIRE) == g_ah_ring_read)
      break;
    s16 out[4096 * 2];
    u32 take = 0;
    pthread_mutex_lock(&g_ah_io_mutex);
    const u32 avail =
        __atomic_load_n(&g_ah_ring_write, __ATOMIC_ACQUIRE) - g_ah_ring_read;
    if (avail == 0u)
    {
      pthread_mutex_unlock(&g_ah_io_mutex);
      break;
    }
    take = avail > 4096u ? 4096u : avail;
    for (u32 i = 0; i < take; ++i)
    {
      const u32 p = (g_ah_ring_read + i) % AH_RING_FRAMES;
      out[i * 2u + 0u] = g_ah_ring[p * 2u + 0u];
      out[i * 2u + 1u] = g_ah_ring[p * 2u + 1u];
    }
    g_ah_ring_read += take;
    pthread_cond_broadcast(&g_ah_space_cond);
    pthread_mutex_unlock(&g_ah_io_mutex);
    if (g_submit_fn)
      ah_submit(out, take);
    if (g_raw_dump)
    {
      fwrite(out, sizeof(s16), (size_t)take * 2u, g_raw_dump);
      fflush(g_raw_dump);
    }
  }
}
#endif

unsigned long long colors_audio_hle_current_ticks(void)
{
  ah_init_bridge();
  return g_ticks_fn ? (unsigned long long)g_ticks_fn() : 0ull;
}

void colors_audio_hle_tick(CPUState* cpu)
{
  if (!cpu)
    return;
  ah_init_bridge();
  if ((g_tick_divider++ & 7u) != 0u)
    return;
  u64 tb = g_ticks_fn ? (u64)g_ticks_fn() : (u64)cpu->timebase;
  if (!g_have_timebase)
  {
    g_have_timebase = true;
    g_last_timebase = tb;
    return;
  }
  u64 delta = tb >= g_last_timebase ? tb - g_last_timebase : 0;
  g_last_timebase = tb;
  // A timebase discontinuity (state load, debug jump) should not flood the
  // sound stream with minutes of audio.
  if (delta > 729000000ull / 2ull)
    delta = 729000000ull / 60ull;
  if (delta == 0)
    return;
  g_sample_accum += (double)delta * (double)AH_OUT_RATE / AH_WII_CPU_CLOCK;
  if (g_sample_accum < 1.0)
    return;
  u32 n = (u32)g_sample_accum;
  g_sample_accum -= (double)n;
  if (n > 8192)
    n = 8192;
#if !defined(_WIN32)
  if (ah_audio_worker_ensure())
  {
    g_ah_req_local += n;
    if (g_ah_req_local >= AH_REQ_BATCH)
    {
      if (g_ah_req_local > AH_RING_FRAMES)
        g_ah_req_local = AH_RING_FRAMES;
      pthread_mutex_lock(&g_ah_io_mutex);
      if (g_ah_req_frames + g_ah_req_local > AH_RING_FRAMES)
        g_ah_req_frames = AH_RING_FRAMES - g_ah_req_local;
      g_ah_req_frames += g_ah_req_local;
      g_ah_req_local = 0u;
      pthread_cond_signal(&g_ah_req_cond);
      pthread_mutex_unlock(&g_ah_io_mutex);
    }
    ah_audio_drain_ring();
    return;
  }
#endif
  AH_LOCK();
  ah_generate_frames(n);
  AH_UNLOCK();
}

// ---------------------------------------------------------------------------
// CRI Audio player virtual-method HLE.
// ---------------------------------------------------------------------------

enum
{
  AH_M_GET_STATUS,
  AH_M_SET_CUE,
  AH_M_RELEASE,
  AH_M_RESET,
  AH_M_START,
  AH_M_UPDATE,
  AH_M_STOP_FLAG,
  AH_M_PAUSE_SET,
  AH_M_PAUSE_GET,
  AH_M_SET_VOLUME,
  AH_M_SET_OTHER,
  AH_M_SET_FLAGS,
  AH_M_SET_AISAC,
};

typedef struct
{
  u32 addr;
  int method;
  bool thunk;
} AhMethodAddr;

static const AhMethodAddr g_method_addrs[] = {
    // Secondary-vtable thunks used by the game's sound manager.
    {0x805EDDD0u, AH_M_GET_STATUS, true},
    {0x805EDDA8u, AH_M_SET_CUE, true},
    {0x805EDD90u, AH_M_RELEASE, true},
    {0x805EDD88u, AH_M_RESET, true},
    {0x805EDD78u, AH_M_START, true},
    {0x805EDD70u, AH_M_UPDATE, true},
    {0x805EDD68u, AH_M_STOP_FLAG, true},
    {0x805EDD58u, AH_M_PAUSE_SET, true},
    {0x805EDD50u, AH_M_PAUSE_GET, true},
    {0x805EDD40u, AH_M_SET_VOLUME, true},
    {0x805EDCE0u, AH_M_SET_OTHER, true},
    {0x805EDDF8u, AH_M_SET_FLAGS, true},
    // Real player methods (in case a call reaches them directly).
    {0x805FD614u, AH_M_GET_STATUS, false},
    {0x805FD980u, AH_M_SET_CUE, false},
    {0x805FDD04u, AH_M_RELEASE, false},
    {0x8060059Cu, AH_M_RESET, false},
    {0x805FDDA0u, AH_M_START, false},
    {0x805FE470u, AH_M_UPDATE, false},
    {0x805FEADCu, AH_M_STOP_FLAG, false},
    {0x805FEB8Cu, AH_M_PAUSE_SET, false},
    {0x805FEBE4u, AH_M_PAUSE_GET, false},
    {0x805FEBF4u, AH_M_SET_VOLUME, false},
    {0x805FF104u, AH_M_SET_OTHER, false},
    {0x805EDAA8u, AH_M_SET_FLAGS, false},
    // Global AISAC control update: r4 = control name, fpr1 = value.
    {0x805FF150u, AH_M_SET_AISAC, false},
};

static const AhMethodAddr* ah_find_method(u32 addr)
{
  for (size_t i = 0; i < sizeof(g_method_addrs) / sizeof(g_method_addrs[0]); ++i)
  {
    if (g_method_addrs[i].addr == addr)
      return &g_method_addrs[i];
  }
  return NULL;
}

static void ah_set_guest_error(CPUState* cpu, u32 ptr, s32 value)
{
  if (ptr)
    ah_guest_write32(cpu, ptr, (u32)value);
}

bool colors_audio_hle_handle(CPUState* cpu, u32 address)
{
  if (!cpu)
    return false;

  const AhMethodAddr* m = ah_find_method(address);
  if (!m)
    return false;

  AH_LOCK();
  u32 primary = cpu->gpr[3];
  if (m->thunk && primary >= 0x7FCu)
    primary -= 0x7FCu;
  AhPlayer* p = ah_find_player(primary, true);
  u32 ret = 0;
  switch (m->method)
  {
  case AH_M_GET_STATUS:
  {
    u32 err_ptr = cpu->gpr[4];
    ah_set_guest_error(cpu, err_ptr, 0);
    ret = p ? (u32)(p->status >= 0 ? p->status : 0) : 0;
    break;
  }
  case AH_M_SET_CUE:
  {
    const u32 cue_id = cpu->gpr[4];
    const u32 err_ptr = cpu->gpr[5];
    if (p)
    {
      AhCuePlan plan;
      if (ah_resolve_cue(cue_id, &plan))
      {
        ah_player_stop_voices(p);
        ah_plan_clear(&p->plan);
        p->plan = plan;
        p->status = 0;
        p->paused = false;
        ah_aisac_control_clear((u32)(p - g_players));
        ah_set_guest_error(cpu, err_ptr, 0);
      }
      else
      {
        ah_trace("[ah] cue %u not found\n", cue_id);
        ah_set_guest_error(cpu, err_ptr, -1);
      }
    }
    else
    {
      ah_set_guest_error(cpu, err_ptr, -1);
    }
    break;
  }
  case AH_M_RELEASE:
  {
    const u32 err_ptr = cpu->gpr[4];
    ah_set_guest_error(cpu, err_ptr, 0);
    if (p)
      ah_player_release(p);
    break;
  }
  case AH_M_RESET:
  {
    const u32 err_ptr = cpu->gpr[4];
    ah_set_guest_error(cpu, err_ptr, 0);
    if (p)
    {
      ah_player_release(p);
      p->volume = 1.0f;
      p->pan = 0.0f;
      p->flags = 0;
      p->paused = false;
      p->status = 0;
      ah_aisac_control_clear((u32)(p - g_players));
    }
    break;
  }
  case AH_M_START:
  {
    const u32 err_ptr = cpu->gpr[4];
    if (p && p->plan.valid)
    {
      const bool ok = ah_player_start_cue(p);
      ah_trace("[ah] start cue %u ok=%d voices=%u\n", p->plan.cue_id, ok ? 1 : 0,
               p->voice_count);
      ah_set_guest_error(cpu, err_ptr, ok ? 0 : -1);
    }
    else
    {
      ah_set_guest_error(cpu, err_ptr, -1);
    }
    break;
  }
  case AH_M_UPDATE:
  {
    const u32 err_ptr = cpu->gpr[4];
    ah_set_guest_error(cpu, err_ptr, 0);
    break;
  }
  case AH_M_STOP_FLAG:
  {
    const u32 err_ptr = cpu->gpr[5];
    ah_set_guest_error(cpu, err_ptr, 0);
    if (p)
    {
      const u32 cue_id = p->plan.cue_id;
      u64 loop_order = UINT64_MAX;
      if (cue_id == AH_CUE_SN_BOOST_LOOP)
      {
        for (u32 v = 0; v < AH_MAX_VOICES; ++v)
        {
          if (g_voices[v].active && g_voices[v].player_idx < AH_MAX_PLAYERS &&
              &g_players[g_voices[v].player_idx] == p &&
              g_voices[v].start_order < loop_order)
            loop_order = g_voices[v].start_order;
        }
      }
      ah_player_stop_voices_ex(p, true);
      p->status = 0;
      p->paused = false;
      if (cue_id == AH_CUE_SN_BOOST_LOOP)
        ah_player_stop_older_cue(AH_CUE_SN_BOOST, loop_order, p);
    }
    break;
  }
  case AH_M_PAUSE_SET:
  {
    const u32 flag = cpu->gpr[4];
    const u32 err_ptr = cpu->gpr[5];
    ah_set_guest_error(cpu, err_ptr, 0);
    if (p)
      p->paused = flag != 0;
    break;
  }
  case AH_M_PAUSE_GET:
  {
    const u32 err_ptr = cpu->gpr[4];
    ah_set_guest_error(cpu, err_ptr, 0);
    ret = (p && p->paused) ? 1u : 0u;
    break;
  }
  case AH_M_SET_VOLUME:
  {
    const u32 err_ptr = cpu->gpr[4];
    ah_set_guest_error(cpu, err_ptr, 0);
    if (p)
    {
      float v = (float)cpu->fpr[1];
      if (!isfinite(v) || v < 0.0f)
        v = 0.0f;
      if (v > 4.0f)
        v = 4.0f;
      p->volume = v;
    }
    break;
  }
  case AH_M_SET_OTHER:
  {
    const u32 err_ptr = cpu->gpr[4];
    ah_set_guest_error(cpu, err_ptr, 0);
    if (p)
    {
      float v = (float)cpu->fpr[1];
      if (isfinite(v))
        p->pan = v;
    }
    break;
  }
  case AH_M_SET_FLAGS:
  {
    const u32 flags = cpu->gpr[4];
    const u32 err_ptr = cpu->gpr[5];
    ah_set_guest_error(cpu, err_ptr, 0);
    if (p)
      p->flags = flags;
    break;
  }
  case AH_M_SET_AISAC:
  {
    const u32 name_ptr = cpu->gpr[4];
    const u32 err_ptr = cpu->gpr[5];
    ah_set_guest_error(cpu, err_ptr, 0);
    char name[AH_AISAC_NAME_MAX];
    if (p && ah_guest_read_string(cpu, name_ptr, name, sizeof(name)) && name[0])
    {
      float v = (float)cpu->fpr[1];
      if (!isfinite(v))
        v = 0.0f;
      ah_aisac_control_set((u32)(p - g_players), name, v);
      ah_trace("[ah] aisac p=%08X '%s' = %g\n", primary, name, (double)v);
    }
    break;
  }
  default:
    break;
  }
  cpu->gpr[3] = ret;
  cpu->pc = cpu->lr;
  AH_UNLOCK();
  return true;
}
