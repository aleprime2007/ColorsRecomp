// ColorsRecomp: high-level Rendering HLE.
//
// The recompiled NW4R/G3D model renderer spends a large amount of guest time
// rebuilding the same material/shape GX state every frame:
//
//   DrawResMdlLoop -> Draw1Mat1ShpDirectly (0x805AC270)
//       -> material scope GX state, texture/palette loads, TEV/pixel state
//       -> shape vertex descriptors + primitive display list
//
// This layer intercepts `Draw1Mat1ShpDirectly` at its call sites.  The first
// time an input state is seen the guest renderer runs normally while a memory
// write journal and the GX FIFO staging path record the complete side effects.
// That becomes a compiled draw record.  Later draws with identical inputs are
// replayed natively: the recorded GX FIFO bytes are staged for the host GPU,
// the recorded guest shadow updates are applied, and the original guest cycle
// charge is kept so game timing stays unchanged.  Unmatched or interrupted
// draws transparently fall back to the recompiled routine.

#include "render_hle.h"

#include "hle_parallel.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__x86_64__) && defined(__SSE4_2__)
#include <nmmintrin.h>
#define COLORS_RENDER_CRC32C 1
#endif
#if defined(__x86_64__) && defined(__AVX2__)
#include <immintrin.h>
#define COLORS_RENDER_AVX2 1
#endif

extern void ppc_set_mem_write_journal(PPCMemWriteJournal fn, void* user)
    __attribute__((weak));

#define COLORS_RENDER_ENTRY COLORS_RENDER_HLE_ENTRY

// ---------------------------------------------------------------------------
// Configuration and statistics.
// ---------------------------------------------------------------------------

static int s_enabled = -1;      // -1 = uninitialised, 0 = off, 1 = on
static int s_trace;
static int s_warned_journal;

static void colors_render_hle_trace_start(void)
{
  const char* v = getenv("COLORS_RENDER_HLE_TRACE");
  s_trace = (v && *v && *v != '0') ? 1 : 0;
}

// ---------------------------------------------------------------------------
// Guest memory access.
// ---------------------------------------------------------------------------

static inline u8* colors_render_ptr(CPUState* ctx, u32 addr, u32 len)
{
  if (__builtin_expect((addr & 0x80000000u) != 0u, 1))
  {
    const u32 off = addr & 0x3FFFFFFFu;
    if (__builtin_expect((u64)off + len <= ctx->ram_size, 1))
      return ctx->ram ? ctx->ram + off : NULL;
  }
  if (ctx->exram && (addr & 0x80000000u) != 0u)
  {
    const u32 off = addr & 0x3FFFFFFFu;
    if (off >= 0x10000000u &&
        (u64)(off - 0x10000000u) + len <= ctx->exram_size)
      return ctx->exram + (off - 0x10000000u);
  }
  return NULL;
}

static inline u8* colors_render_phys_ptr(CPUState* ctx, u32 off, u32 len)
{
  return colors_render_ptr(ctx, 0x80000000u | off, len);
}

static inline u32 colors_render_read_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static inline u32 colors_render_guest_read32(CPUState* ctx, u32 addr)
{
  const u8* p = colors_render_ptr(ctx, addr, 4u);
  return p ? colors_render_read_be32(p) : 0u;
}

// ---------------------------------------------------------------------------
// Input hashing.
// ---------------------------------------------------------------------------

static inline u64 colors_render_hash_word(u64 h, u32 value)
{
  h ^= (u64)value;
  h *= 1099511628211ull;
  return h;
}

static inline u64 colors_render_load_u64(const u8* p)
{
  u64 v;
  memcpy(&v, p, 8u);
  return v;
}

static inline u64 colors_render_hash_word64(u64 h, u64 value)
{
  h ^= value;
  h *= 1099511628211ull;
  return h;
}

static inline u64 colors_render_hash_finish(u64 h)
{
  h ^= h >> 33;
  h *= 0xC2B2AE3D27D4EB4Full;
  h ^= h >> 29;
  h *= 0x9E3779B185EBCA87ull;
  return h ^ (h >> 32);
}

static inline u64 colors_render_hash_ptr(const u8* p, u32 len, u64 h)
{
  u32 i = 0;
#ifdef COLORS_RENDER_AVX2
  if (len >= 128u)
  {
    __m256i a0 = _mm256_set1_epi64x(h ^ 0x9E3779B97F4A7C15ull);
    __m256i a1 = _mm256_set1_epi64x(h ^ 0xC2B2AE3D27D4EB4Full);
    __m256i a2 = _mm256_set1_epi64x(h ^ 0x165667B19E3779F9ull);
    __m256i a3 = _mm256_set1_epi64x(h ^ 0x85EBCA77C2B2AE63ull);
    for (; i + 128u <= len; i += 128u)
    {
      const __m256i v0 = _mm256_loadu_si256((const __m256i*)(p + i));
      const __m256i v1 = _mm256_loadu_si256((const __m256i*)(p + i + 32u));
      const __m256i v2 = _mm256_loadu_si256((const __m256i*)(p + i + 64u));
      const __m256i v3 = _mm256_loadu_si256((const __m256i*)(p + i + 96u));
      a0 = _mm256_xor_si256(_mm256_add_epi64(a0, v0), _mm256_srli_epi64(a0, 29));
      a1 = _mm256_xor_si256(_mm256_add_epi64(a1, v1), _mm256_srli_epi64(a1, 29));
      a2 = _mm256_xor_si256(_mm256_add_epi64(a2, v2), _mm256_srli_epi64(a2, 29));
      a3 = _mm256_xor_si256(_mm256_add_epi64(a3, v3), _mm256_srli_epi64(a3, 29));
    }
    for (; i + 32u <= len; i += 32u)
    {
      const __m256i v = _mm256_loadu_si256((const __m256i*)(p + i));
      a0 = _mm256_xor_si256(_mm256_add_epi64(a0, v), _mm256_srli_epi64(a0, 29));
    }
    const __m256i m = _mm256_xor_si256(_mm256_xor_si256(a0, a1),
                                        _mm256_xor_si256(a2, a3));
    u64 lanes[4];
    _mm256_storeu_si256((__m256i*)lanes, m);
    h = colors_render_hash_word64(h, lanes[0]);
    h = colors_render_hash_word64(h, lanes[1]);
    h = colors_render_hash_word64(h, lanes[2]);
    h = colors_render_hash_word64(h, lanes[3]);
    for (; i + 8u <= len; i += 8u)
      h = colors_render_hash_word64(h, colors_render_load_u64(p + i));
    for (; i + 4u <= len; i += 4u)
      h = colors_render_hash_word(h, colors_render_read_be32(p + i));
    if (i < len)
    {
      u32 tail = 0;
      for (u32 j = 0; i + j < len && j < 4u; ++j)
        tail = (tail << 8) | p[i + j];
      h = colors_render_hash_word(h, tail);
    }
    return colors_render_hash_finish(h);
  }
#endif
  u64 h0 = h;
  u64 h1 = h ^ 0x9E3779B97F4A7C15ull;
  u64 h2 = h ^ 0xC2B2AE3D27D4EB4Full;
  u64 h3 = h ^ 0x165667B19E3779F9ull;
  for (; i + 32u <= len; i += 32u)
  {
    h0 = (h0 ^ colors_render_load_u64(p + i + 0u)) * 0x9E3779B185EBCA87ull;
    h1 = (h1 ^ colors_render_load_u64(p + i + 8u)) * 0xC2B2AE3D27D4EB4Full;
    h2 = (h2 ^ colors_render_load_u64(p + i + 16u)) * 0x165667B19E3779F9ull;
    h3 = (h3 ^ colors_render_load_u64(p + i + 24u)) * 0x85EBCA77C2B2AE63ull;
  }
  for (; i + 8u <= len; i += 8u)
    h0 = (h0 ^ colors_render_load_u64(p + i)) * 0x9E3779B185EBCA87ull;
  for (; i + 4u <= len; i += 4u)
    h1 = (h1 ^ colors_render_read_be32(p + i)) * 0xC2B2AE3D27D4EB4Full;
  if (i < len)
  {
    u32 tail = 0;
    for (u32 j = 0; i + j < len && j < 4u; ++j)
      tail = (tail << 8) | p[i + j];
    h2 = (h2 ^ tail) * 0x165667B19E3779F9ull;
  }
  h0 ^= h1;
  h2 ^= h3;
  h0 = (h0 ^ (h0 >> 33)) * 0xC2B2AE3D27D4EB4Full;
  h2 = (h2 ^ (h2 >> 33)) * 0x9E3779B185EBCA87ull;
  h0 ^= h2;
  h0 = (h0 ^ (h0 >> 29)) * 0x165667B19E3779F9ull;
  return h0 ^ (h0 >> 32);
}

#define COLORS_RENDER_HASH_SEGS 16u
#define COLORS_RENDER_HASH_CHUNKS 64u
#define COLORS_RENDER_HASH_CHUNK 8192u
#define COLORS_RENDER_HASH_PAR_MIN (32u * 1024u)

typedef struct
{
  const u8* p;
  u32 len;
} ColorsRenderHashSeg;

typedef struct
{
  const u8* p;
  u32 len;
} ColorsRenderHashChunk;

typedef struct
{
  ColorsRenderHashChunk chunks[COLORS_RENDER_HASH_CHUNKS];
  u64 hashes[COLORS_RENDER_HASH_CHUNKS];
  u32 count;
  u64 seed;
} ColorsRenderHashJob;

static void colors_render_hash_task(void* user, u32 task, u32 worker)
{
  (void)worker;
  ColorsRenderHashJob* job = (ColorsRenderHashJob*)user;
  const ColorsRenderHashChunk* c = &job->chunks[task];
  const u64 seed = job->seed ^
                   ((u64)(task + 1u) * 0x9E3779B97F4A7C15ull);
  job->hashes[task] = colors_render_hash_ptr(c->p, c->len, seed);
}

// The renderer's mutable global state lives in a small number of fixed areas
// plus the GX shadow block pointed to by the small-data slot at r2-888.  The
// resource blocks and the immediate arguments are hashed in full.  Large input
// sets split into chunks across the persistent HLE worker pool.
static bool colors_render_hash_inputs(CPUState* ctx, u64* out)
{
  u64 h = 1469598103934665603ull;
  const u32 args[7] = {
      ctx->gpr[3], ctx->gpr[4], ctx->gpr[5], ctx->gpr[6],
      ctx->gpr[7], ctx->gpr[8], ctx->gpr[9],
  };
  for (u32 i = 0; i < 7u; ++i)
    h = colors_render_hash_word(h, args[i]);
  h = colors_render_hash_word(h, ctx->gpr[10]);
  h = colors_render_hash_word(h, ctx->gpr[1]);
  h = colors_render_hash_word(h, ctx->gpr[2]);
  h = colors_render_hash_word(h, ctx->gpr[13]);

  const u32 mat_ptr = colors_render_guest_read32(ctx, ctx->gpr[3]);
  const u32 shp_ptr = colors_render_guest_read32(ctx, ctx->gpr[4]);
  h = colors_render_hash_word(h, mat_ptr);
  h = colors_render_hash_word(h, shp_ptr);

  ColorsRenderHashSeg segs[COLORS_RENDER_HASH_SEGS];
  u32 nseg = 0;
  u32 total_len = 0;
#define COLORS_RENDER_ADD_SEG(ptr_, len_)                                      \
  do                                                                           \
  {                                                                            \
    if ((len_) != 0u)                                                          \
    {                                                                          \
      segs[nseg].p = (ptr_);                                                   \
      segs[nseg].len = (u32)(len_);                                            \
      ++nseg;                                                                  \
      total_len += (u32)(len_);                                                \
    }                                                                          \
  } while (0)

  if (mat_ptr)
  {
    const u32 size = colors_render_guest_read32(ctx, mat_ptr);
    if (size == 0u || size > 0x4000u)
      return false;
    const u8* mp = colors_render_ptr(ctx, mat_ptr, size);
    if (!mp)
      return false;
    // Scene-dependent texture matrices and indirect normal maps read camera
    // and light state that changes every frame; leave those draws on the
    // guest path instead of keying on the whole renderer state.
    if (size >= 0x414u)
    {
      const u32 tex_srt_flag = colors_render_read_be32(mp + 0x1A4u);
      for (u32 i = 0; i < 8u; ++i)
      {
        if ((tex_srt_flag >> (i * 4u)) & 1u)
        {
          if (mp[0x24Eu + i * 0x34u] != 0u)
            return false;
        }
      }
      for (u32 i = 0; i < 3u; ++i)
      {
        if (mp[0x20u + i] != 0u)
          return false;
      }
    }
    h = colors_render_hash_word(h, size);
    COLORS_RENDER_ADD_SEG(mp, size);
  }
  if (shp_ptr)
  {
    const u32 size = colors_render_guest_read32(ctx, shp_ptr);
    if (size == 0u || size > 0x10000u)
      return false;
    const u8* sp = colors_render_ptr(ctx, shp_ptr, size);
    if (!sp)
      return false;
    h = colors_render_hash_word(h, size);
    COLORS_RENDER_ADD_SEG(sp, size);
  }
  if (args[2])
  {
    const u8* p = colors_render_ptr(ctx, args[2], 48u);
    if (!p)
      return false;
    COLORS_RENDER_ADD_SEG(p, 48u);
  }
  if (args[3])
  {
    const u8* p = colors_render_ptr(ctx, args[3], 36u);
    if (!p)
      return false;
    COLORS_RENDER_ADD_SEG(p, 36u);
  }
  if (args[5])
  {
    const u8* p = colors_render_ptr(ctx, args[5], 56u);
    if (!p)
      return false;
    COLORS_RENDER_ADD_SEG(p, 56u); // Draw1Mat1ShpSwap
  }
  if (args[6])
  {
    const u8* p = colors_render_ptr(ctx, args[6], 0x98u);
    if (!p)
      return false;
    COLORS_RENDER_ADD_SEG(p, 0x98u); // IndMtxOpStd
  }

  const u32 gx = colors_render_guest_read32(ctx, ctx->gpr[2] - 888u);
  h = colors_render_hash_word(h, gx);
  if (gx)
  {
    const u8* p = colors_render_ptr(ctx, gx, 1536u);
    if (!p)
      return false;
    COLORS_RENDER_ADD_SEG(p, 1536u);
  }

  // Mutable G3D/GX renderer state areas observed on the hot draw path.
  static const struct { u32 addr; u32 len; } regions[] = {
      {0x80833A00u, 0x340u},
      {0x80834500u, 0x40u},
      {0x808F43A0u, 0x80u},
  };
  for (size_t i = 0; i < sizeof(regions) / sizeof(regions[0]); ++i)
  {
    const u8* p = colors_render_ptr(ctx, regions[i].addr, regions[i].len);
    if (!p)
      return false;
    COLORS_RENDER_ADD_SEG(p, regions[i].len);
  }
#undef COLORS_RENDER_ADD_SEG

  // Normal-matrix texture coordinate generation reads the per-view matrix
  // arrays (camera/character pose) whose contents change every frame; leave
  // those material/shape draws on the guest renderer.
  const u8* pre_tex = colors_render_ptr(ctx, 0x80833CF0u, 32u);
  if (pre_tex)
  {
    for (u32 i = 0; i < 8u; ++i)
    {
      if (colors_render_read_be32(pre_tex + i * 4u) == 1u)
        return false;
    }
  }

  if (nseg != 0u && total_len >= COLORS_RENDER_HASH_PAR_MIN)
  {
    ColorsRenderHashJob job;
    job.count = 0u;
    job.seed = h;
    for (u32 i = 0; i < nseg; ++i)
    {
      const u8* p = segs[i].p;
      u32 rem = segs[i].len;
      while (rem != 0u)
      {
        if (job.count >= COLORS_RENDER_HASH_CHUNKS)
          break;
        u32 take = rem > COLORS_RENDER_HASH_CHUNK
                       ? COLORS_RENDER_HASH_CHUNK
                       : rem;
        job.chunks[job.count].p = p;
        job.chunks[job.count].len = take;
        ++job.count;
        p += take;
        rem -= take;
      }
    }
    if (job.count >= 4u)
    {
      colors_hle_parallel_tasks(job.count, 4u, colors_render_hash_task, &job);
      for (u32 i = 0; i < job.count; ++i)
      {
        h = colors_render_hash_word(h, job.chunks[i].len);
        h = colors_render_hash_word64(h, job.hashes[i]);
      }
      *out = h;
      return true;
    }
  }

  for (u32 i = 0; i < nseg; ++i)
    h = colors_render_hash_ptr(segs[i].p, segs[i].len, h);
  *out = h;
  return true;
}

// ---------------------------------------------------------------------------
// Compiled draw records.
// ---------------------------------------------------------------------------

typedef struct
{
  u32 off;
  u8 len;
  u8 bytes[8];
} ColorsRenderWrite;

typedef struct ColorsRenderRecord
{
  u64 key;
  u8* gx;
  u32 gx_len;
  ColorsRenderWrite* writes;
  u32 write_count;
  s64 charge;
  u8 poison;
  u64 hits;
  struct ColorsRenderRecord* next;
} ColorsRenderRecord;

#define COLORS_RENDER_INITIAL_BUCKETS 4096u
#define COLORS_RENDER_WRITES_MAX 256u

typedef struct
{
  u64 key;
  ColorsRenderRecord* rec;
} ColorsRenderSlot;

static ColorsRenderSlot* s_slots;
static u32 s_bucket_count;
static u32 s_record_count;
static u32 s_record_limit;
static u64 s_total_gx_bytes;
static u64 s_total_record_bytes;
static u64 s_hits;
static u64 s_misses;
static u64 s_discarded;
static u64 s_replay_fallbacks;
static u32 s_record_byte_cap;
static int s_record_cap_hit;
static u64 s_pending_key;
static u32 s_pending_lr;
static u32 s_pending_sp;
static int s_pending_valid;

static void (*s_emit_gx)(CPUState*, const u8*, u32);
int colors_render_hle_capturing;

static void colors_render_hle_stats_dump(void)
{
  if (!s_trace)
    return;
  fprintf(stderr,
          "[render] records=%u gx=%llu bytes=%llu hits=%llu misses=%llu "
          "discarded=%llu fallback=%llu\n",
          s_record_count, (unsigned long long)s_total_gx_bytes,
          (unsigned long long)s_total_record_bytes,
          (unsigned long long)s_hits, (unsigned long long)s_misses,
          (unsigned long long)s_discarded,
          (unsigned long long)s_replay_fallbacks);
}

static bool colors_render_cache_init(void)
{
  if (s_slots)
    return true;
  s_bucket_count = COLORS_RENDER_INITIAL_BUCKETS;
  s_slots = (ColorsRenderSlot*)calloc(s_bucket_count, sizeof(*s_slots));
  if (!s_slots)
    return false;
  long mb = 128;
  const char* env = getenv("COLORS_RENDER_HLE_MAX_MB");
  if (env && *env)
  {
    long v = strtol(env, NULL, 0);
    if (v >= 8 && v <= 4096)
      mb = v;
  }
  s_record_byte_cap = (u32)mb * 1024u * 1024u;
  return true;
}

static void colors_render_cache_reset(void)
{
  if (s_slots)
  {
    for (u32 i = 0; i < s_bucket_count; ++i)
    {
      ColorsRenderRecord* r = s_slots[i].rec;
      if (r)
      {
        free(r->gx);
        free(r->writes);
        free(r);
      }
    }
    free(s_slots);
  }
  s_slots = NULL;
  s_bucket_count = 0;
  s_record_count = 0;
  s_total_gx_bytes = 0;
  s_total_record_bytes = 0;
  s_record_cap_hit = 0;
}

static bool colors_render_cache_rehash(void)
{
  const u32 new_count = s_bucket_count * 2u;
  ColorsRenderSlot* ns =
      (ColorsRenderSlot*)calloc(new_count, sizeof(*ns));
  if (!ns)
    return false;
  const u32 mask = new_count - 1u;
  for (u32 i = 0; i < s_bucket_count; ++i)
  {
    ColorsRenderRecord* r = s_slots[i].rec;
    if (!r)
      continue;
    u32 b = (u32)r->key & mask;
    while (ns[b].rec)
      b = (b + 1u) & mask;
    ns[b].key = r->key;
    ns[b].rec = r;
  }
  free(s_slots);
  s_slots = ns;
  s_bucket_count = new_count;
  return true;
}

static inline ColorsRenderRecord* colors_render_lookup(u64 key)
{
  if (!s_slots)
    return NULL;
  const u32 mask = s_bucket_count - 1u;
  u32 b = (u32)key & mask;
  for (;;)
  {
    ColorsRenderRecord* r = s_slots[b].rec;
    if (!r)
      return NULL;
    if (s_slots[b].key == key)
      return r;
    b = (b + 1u) & mask;
  }
}

static bool colors_render_insert(ColorsRenderRecord* rec)
{
  if (!s_slots && !colors_render_cache_init())
    return false;
  if ((s_record_count + 1u) * 2u > s_bucket_count)
  {
    if (!colors_render_cache_rehash())
      return false;
  }
  const u32 mask = s_bucket_count - 1u;
  u32 b = (u32)rec->key & mask;
  while (s_slots[b].rec)
  {
    if (s_slots[b].key == rec->key)
      return false;
    b = (b + 1u) & mask;
  }
  s_slots[b].key = rec->key;
  s_slots[b].rec = rec;
  ++s_record_count;
  return true;
}

static void colors_render_poison_key(u64 key)
{
  if (!s_slots && !colors_render_cache_init())
    return;
  if (colors_render_lookup(key))
    return;
  ColorsRenderRecord* rec =
      (ColorsRenderRecord*)calloc(1, sizeof(ColorsRenderRecord));
  if (!rec)
    return;
  rec->key = key;
  rec->poison = 1;
  if (!colors_render_insert(rec))
    free(rec);
}

// ---------------------------------------------------------------------------
// Capture state.
// ---------------------------------------------------------------------------

typedef struct
{
  int active;
  int abort;
  u32 target;
  u64 key;
  s64 dc_before;
  u32 sp;
  ColorsRenderWrite writes[COLORS_RENDER_WRITES_MAX];
  u32 write_count;
  u8* gx;
  u32 gx_len;
  u32 gx_cap;
  int deferred;
  u32 ret;
  s64 charge;
  s64 dc_last;
  u32 resume_pc;
  u32 resume_sp;
  int resume_pending;
} ColorsRenderCapture;

static ColorsRenderCapture s_cap;

static void colors_render_record_write(u32 off, u32 size)
{
  if (!s_cap.active || s_cap.abort)
    return;
  if (size == 0u || size > 8u)
  {
    s_cap.abort = 1;
    return;
  }
  // Ignore stack writes: the callee's stack frame is local scratch and must
  // not be replayed onto a different call.  The game's stack region does not
  // overlap the renderer's global state areas.
  const u32 sp_off = s_cap.sp & 0x3FFFFFFFu;
  if ((u32)(off - (sp_off - 0x4000u)) < 0x8000u)
    return;
  for (u32 i = 0; i < s_cap.write_count; ++i)
  {
    if (s_cap.writes[i].off == off && s_cap.writes[i].len == (u8)size)
      return;
  }
  if (s_cap.write_count >= COLORS_RENDER_WRITES_MAX)
  {
    s_cap.abort = 1;
    return;
  }
  ColorsRenderWrite* w = &s_cap.writes[s_cap.write_count++];
  w->off = off;
  w->len = (u8)size;
  memset(w->bytes, 0, sizeof(w->bytes));
}

static void colors_render_journal(u32 off, u32 size, void* user)
{
  (void)user;
  colors_render_record_write(off, size);
}

static void colors_render_record_range(u32 off, u32 len)
{
  while (len != 0u && s_cap.active && !s_cap.abort)
  {
    const u32 chunk = len >= 4u ? 4u : (len >= 2u ? 2u : 1u);
    colors_render_record_write(off, chunk);
    off += chunk;
    len -= chunk;
  }
}

void colors_render_hle_note_write(CPUState* ctx, u32 addr, u32 len)
{
  if (!s_cap.active || s_cap.abort || len == 0u)
    return;
  if ((addr & 0x80000000u) == 0u && addr < 0xC0000000u)
    return;
  // Only guest RAM/EXRAM writes belong in the compiled side-effect set.
  if (!colors_render_ptr(ctx, addr, len))
    return;
  colors_render_record_range(addr & 0x3FFFFFFFu, len);
}

void colors_render_hle_note_ptr(CPUState* ctx, const u8* p, u32 len)
{
  if (!s_cap.active || s_cap.abort || len == 0u || !ctx || !p)
    return;
  u32 off;
  if (ctx->ram && p >= ctx->ram && (u64)(p - ctx->ram) + len <= ctx->ram_size)
    off = (u32)(p - ctx->ram);
  else if (ctx->exram && p >= ctx->exram &&
           (u64)(p - ctx->exram) + len <= ctx->exram_size)
    off = 0x10000000u + (u32)(p - ctx->exram);
  else
    return;
  colors_render_record_range(off, len);
}

static bool colors_render_gx_reserve(u32 need)
{
  if (need <= s_cap.gx_cap)
    return true;
  u32 cap = s_cap.gx_cap ? s_cap.gx_cap : 1024u;
  while (cap < need)
  {
    if (cap > 4u * 1024u * 1024u)
      return false;
    cap *= 2u;
  }
  u8* p = (u8*)realloc(s_cap.gx, cap);
  if (!p)
    return false;
  s_cap.gx = p;
  s_cap.gx_cap = cap;
  return true;
}

void colors_render_hle_gx_capture_bytes(const u8* data, u32 len)
{
  if (!s_cap.active || s_cap.abort || len == 0u)
    return;
  if (!colors_render_gx_reserve(s_cap.gx_len + len))
  {
    s_cap.abort = 1;
    return;
  }
  memcpy(s_cap.gx + s_cap.gx_len, data, len);
  s_cap.gx_len += len;
}

void colors_render_hle_gx_capture_value(u32 value, u32 size)
{
  if (!s_cap.active || s_cap.abort)
    return;
  u8 b[4];
  if (size == 1u)
    b[0] = (u8)value;
  else if (size == 2u)
  {
    b[0] = (u8)(value >> 8);
    b[1] = (u8)value;
  }
  else
  {
    b[0] = (u8)(value >> 24);
    b[1] = (u8)(value >> 16);
    b[2] = (u8)(value >> 8);
    b[3] = (u8)value;
  }
  colors_render_hle_gx_capture_bytes(b, size);
}

// ---------------------------------------------------------------------------
// Public hooks.
// ---------------------------------------------------------------------------

void colors_render_hle_init(int enabled)
{
  if (s_enabled >= 0)
    return;
  colors_render_hle_trace_start();
  s_enabled = 0;
  if (!enabled)
    return;
  const char* env = getenv("COLORS_RENDER_HLE");
  if (env && *env &&
      (env[0] == '0' || env[0] == 'n' || env[0] == 'N' ||
       env[0] == 'f' || env[0] == 'F'))
    return;
  if (!ppc_set_mem_write_journal && !s_warned_journal)
  {
    s_warned_journal = 1;
    if (s_trace)
      fprintf(stderr, "[render] write journal unavailable; disabled\n");
    return;
  }
  if (!colors_render_cache_init())
    return;
  if (s_trace)
    atexit(colors_render_hle_stats_dump);
  s_enabled = 1;
}

void colors_render_hle_shutdown(void)
{
  colors_render_cache_reset();
  free(s_cap.gx);
  s_cap.gx = NULL;
  s_cap.gx_cap = 0;
  s_cap.active = 0;
  s_cap.abort = 0;
  s_cap.deferred = 0;
  s_cap.gx_len = 0;
  s_cap.write_count = 0;
  colors_render_hle_capturing = 0;
  s_pending_valid = 0;
  s_enabled = -1;
}

void colors_render_hle_set_gx_emitter(void (*emit)(CPUState*, const u8*, u32))
{
  s_emit_gx = emit;
}

static inline bool colors_render_replay_write(CPUState* ctx, const ColorsRenderWrite* w)
{
  u8* dst;
  if (__builtin_expect(w->off <= ctx->ram_size &&
                       (u32)w->len <= ctx->ram_size - w->off, 1))
    dst = ctx->ram + w->off;
  else
  {
    dst = colors_render_phys_ptr(ctx, w->off, w->len);
    if (!dst)
      return false;
  }
  if (__builtin_expect(w->len == 4u, 1))
  {
    u32 v;
    memcpy(&v, w->bytes, 4u);
    memcpy(dst, &v, 4u);
    return true;
  }
  if (w->len == 8u)
  {
    u64 v;
    memcpy(&v, w->bytes, 8u);
    memcpy(dst, &v, 8u);
    return true;
  }
  if (w->len == 2u)
  {
    u16 v;
    memcpy(&v, w->bytes, 2u);
    memcpy(dst, &v, 2u);
    return true;
  }
  if (w->len == 1u)
  {
    *dst = w->bytes[0];
    return true;
  }
  memcpy(dst, w->bytes, w->len);
  return true;
}

int colors_render_hle_try_call(CPUState* ctx, u32 address)
{
  if (__builtin_expect(s_enabled <= 0, 1))
    return 0;
  if (address != COLORS_RENDER_ENTRY || s_cap.active)
    return 0;
  if (!s_emit_gx || colors_render_hle_capturing)
    return 0;
  s_pending_valid = 0;
  u64 key;
  if (!colors_render_hash_inputs(ctx, &key))
    return 0;
  ColorsRenderRecord* rec = colors_render_lookup(key);
  if (!rec || rec->poison)
  {
    ++s_misses;
    if (s_record_cap_hit)
      return 0;
    s_pending_key = key;
    s_pending_lr = ctx->lr;
    s_pending_sp = ctx->gpr[1];
    s_pending_valid = 1;
    return 0;
  }
  // Validate every destination before changing guest memory.  A failed replay
  // must not leave the draw half-applied before falling back to the guest.
  for (u32 i = 0; i < rec->write_count; ++i)
  {
    const ColorsRenderWrite* w = &rec->writes[i];
    const bool in_ram = w->off <= ctx->ram_size &&
                        (u32)w->len <= ctx->ram_size - w->off;
    if (!in_ram && !colors_render_phys_ptr(ctx, w->off, w->len))
    {
      ++s_replay_fallbacks;
      return 0;
    }
  }
  for (u32 i = 0; i < rec->write_count; ++i)
  {
    if (!colors_render_replay_write(ctx, &rec->writes[i]))
    {
      ++s_replay_fallbacks;
      return 0;
    }
  }
  if (rec->gx_len)
    s_emit_gx(ctx, rec->gx, rec->gx_len);
  ctx->downcount -= rec->charge;
  s_pending_valid = 0;
  ++rec->hits;
  ++s_hits;
  return 1;
}

void colors_render_hle_guest_begin(CPUState* ctx, u32 address)
{
  if (s_enabled <= 0 || s_record_cap_hit != 0 ||
      address != COLORS_RENDER_ENTRY || s_cap.active)
    return;
  if (s_cap.gx_len != 0u || s_cap.write_count != 0u)
  {
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
  }
  u64 key;
  if (s_pending_valid && s_pending_lr == ctx->lr && s_pending_sp == ctx->gpr[1])
  {
    key = s_pending_key;
    s_pending_valid = 0;
  }
  else if (!colors_render_hash_inputs(ctx, &key))
  {
    s_cap.abort = 1;
    return;
  }
  {
    ColorsRenderRecord* existing = colors_render_lookup(key);
    if (existing && existing->poison)
    {
      s_pending_valid = 0;
      return;
    }
  }
  s_cap.target = address;
  s_cap.key = key;
  s_cap.dc_before = ctx->downcount;
  s_cap.sp = ctx->gpr[1];
  s_cap.abort = 0;
  s_cap.deferred = 0;
  s_cap.ret = ctx->lr & ~3u;
  s_cap.charge = 0;
  s_cap.dc_last = ctx->downcount;
  s_cap.active = 1;
  colors_render_hle_capturing = 1;
  if (ppc_set_mem_write_journal)
    ppc_set_mem_write_journal(colors_render_journal, NULL);
  else
    s_cap.abort = 1;
}

static void colors_render_finalize(CPUState* ctx)
{
  const bool ok = !s_cap.abort;
  if (!ok)
  {
    ++s_discarded;
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
    return;
  }
  if (!s_slots && !colors_render_cache_init())
  {
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
    return;
  }
  // Snapshot the final value of every global location touched by the call.
  for (u32 i = 0; i < s_cap.write_count; ++i)
  {
    ColorsRenderWrite* w = &s_cap.writes[i];
    const u8* src = colors_render_phys_ptr(ctx, w->off, w->len);
    if (!src)
    {
      ++s_discarded;
      s_cap.gx_len = 0;
      s_cap.write_count = 0;
      return;
    }
    memcpy(w->bytes, src, w->len);
  }

  const u64 record_bytes = (u64)s_cap.gx_len +
                           (u64)s_cap.write_count * sizeof(ColorsRenderWrite);
  if (record_bytes > s_record_byte_cap ||
      s_total_record_bytes + record_bytes > s_record_byte_cap)
  {
    ++s_discarded;
    // The cache is full.  Stop capturing new keys instead of recording and
    // throwing away every subsequent draw: the latter made scene changes
    // progressively slower and allocated/freed a record per draw forever.
    // Existing records stay live for replay hits.
    s_record_cap_hit = 1;
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
    return;
  }

  ColorsRenderRecord* rec =
      (ColorsRenderRecord*)calloc(1, sizeof(ColorsRenderRecord));
  if (!rec)
  {
    ++s_discarded;
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
    return;
  }
  rec->key = s_cap.key;
  rec->gx_len = s_cap.gx_len;
  rec->write_count = s_cap.write_count;
  rec->charge = s_cap.charge;
  if (rec->charge < 0)
    rec->charge = 0;
  if (rec->gx_len)
  {
    rec->gx = (u8*)malloc(rec->gx_len);
    if (!rec->gx)
    {
      free(rec);
      ++s_discarded;
      s_cap.gx_len = 0;
      s_cap.write_count = 0;
      return;
    }
    memcpy(rec->gx, s_cap.gx, rec->gx_len);
  }
  if (rec->write_count)
  {
    rec->writes = (ColorsRenderWrite*)malloc(
        rec->write_count * sizeof(ColorsRenderWrite));
    if (!rec->writes)
    {
      free(rec->gx);
      free(rec);
      ++s_discarded;
      s_cap.gx_len = 0;
      s_cap.write_count = 0;
      return;
    }
    memcpy(rec->writes, s_cap.writes,
           rec->write_count * sizeof(ColorsRenderWrite));
  }
  if (!colors_render_insert(rec))
  {
    free(rec->gx);
    free(rec->writes);
    free(rec);
    ++s_discarded;
  }
  else
  {
    s_total_gx_bytes += rec->gx_len;
    s_total_record_bytes += record_bytes;
  }
  s_cap.gx_len = 0;
  s_cap.write_count = 0;
}

static void colors_render_stop_capture(void)
{
  if (ppc_set_mem_write_journal)
    ppc_set_mem_write_journal(NULL, NULL);
  colors_render_hle_capturing = 0;
  s_cap.active = 0;
  s_cap.deferred = 0;
}

void colors_render_hle_guest_end(CPUState* ctx, u32 address, bool completed)
{
  (void)address;
  if (!s_cap.active)
    return;
  if (s_cap.deferred)
    return;
  if (!completed && !s_cap.abort && ctx->exception == 0u &&
      ctx->pc == (s_cap.ret & ~3u))
    completed = true;
  if (!completed && !s_cap.abort && ctx->exception == 0u &&
      ctx->pc != (s_cap.ret & ~3u))
  {
    // The recompiled routine yielded to the batch dispatcher mid-call (for
    // example an indirect call or HLE fallback returned to dispatch).  Leave
    // the journal/GX capture active; colors_render_hle_poll finalizes it when
    // control returns to the original caller continuation.
    s_cap.charge += s_cap.dc_before - ctx->downcount;
    s_cap.dc_last = ctx->downcount;
    s_cap.deferred = 1;
    return;
  }
  s_cap.charge = s_cap.dc_before - ctx->downcount;
  const bool poison = (!completed || ctx->exception != 0u) && !s_cap.abort;
  colors_render_stop_capture();
  if (!completed)
    s_cap.abort = 1;
  if (poison)
    colors_render_poison_key(s_cap.key);
  colors_render_finalize(ctx);
}

void colors_render_hle_poll(CPUState* ctx)
{
  if (!s_cap.active || !s_cap.deferred)
    return;
  s_cap.charge += s_cap.dc_last - ctx->downcount;
  s_cap.dc_last = ctx->downcount;
  if (ctx->exception)
  {
    colors_render_poison_key(s_cap.key);
    colors_render_stop_capture();
    ++s_discarded;
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
    return;
  }
  if ((ctx->pc & ~3u) == (s_cap.ret & ~3u))
  {
    colors_render_stop_capture();
    colors_render_finalize(ctx);
    return;
  }
  // g_batch_slow only asks the dispatcher to return to the chassis at the
  // end of this block; it does not invalidate the capture.  Keep the journal
  // and GX capture live across the batch split and let batch_end/resume verify
  // that the next slice really continues this draw in the same context.
}

void colors_render_hle_sync(CPUState* ctx)
{
  if (s_cap.active && s_cap.deferred)
    s_cap.dc_last = ctx->downcount;
}

void colors_render_hle_batch_end(CPUState* ctx)
{
  if (!s_cap.active)
    return;
  if (ctx->exception)
  {
    colors_render_poison_key(s_cap.key);
    colors_render_stop_capture();
    ++s_discarded;
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
    return;
  }
  if (!s_cap.deferred)
  {
    colors_render_poison_key(s_cap.key);
    colors_render_stop_capture();
    ++s_discarded;
    s_cap.gx_len = 0;
    s_cap.write_count = 0;
    return;
  }
  // A capture may legitimately span several batch slices (the budget expires
  // while the recompiled draw routine is still running).  Remember the exact
  // guest continuation; if the chassis injects an interrupt, switches threads
  // or otherwise redirects execution before the next slice, the capture is
  // discarded so unrelated writes/GX commands are never baked into a record.
  s_cap.resume_pc = ctx->pc;
  s_cap.resume_sp = ctx->gpr[1];
  s_cap.resume_pending = 1;
}

void colors_render_hle_resume(CPUState* ctx, u32 address)
{
  if (!s_cap.active || !s_cap.resume_pending)
    return;
  s_cap.resume_pending = 0;
  if (address == s_cap.resume_pc && ctx->gpr[1] == s_cap.resume_sp &&
      ctx->exception == 0u)
    return;
  colors_render_poison_key(s_cap.key);
  colors_render_stop_capture();
  ++s_discarded;
  s_cap.gx_len = 0;
  s_cap.write_count = 0;
}

int colors_render_hle_dispatch_enter(CPUState* ctx, u32 address)
{
  if (address != COLORS_RENDER_ENTRY)
    return 0;
  if (s_enabled > 0 && !colors_render_hle_capturing)
  {
    if (colors_render_hle_try_call(ctx, address))
    {
      ctx->pc = ctx->lr & ~3u;
      return 1;
    }
    if (!s_cap.active)
    {
      colors_render_hle_guest_begin(ctx, address);
      if (s_cap.active)
        return 2;
    }
  }
  return 0;
}
