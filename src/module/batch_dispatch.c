// ColorsRecomp: batched static-recomp dispatch.
//
// The ModernGekko chassis calls the module's dispatch entry once per guest
// basic block and performs per-dispatch bookkeeping around every call:
// chunk-verification lookup, dispatch tracing, downcount flush, timebase
// advance, idle-loop check, and exception polling.  Generated code already
// runs whole blocks; letting the module run several blocks per chassis call
// amortises that bookkeeping.  On this game it cuts the dispatch rate about
// 6-7x and raises guest throughput by roughly 20-35% over the per-block path.
//
// Correctness boundaries
// ----------------------
// The chassis normally re-checks after every block:
//   * Dolphin-level synchronous exceptions (MMU DSI/ISI, program, ...) that a
//     hook raised by setting PowerPC::ppc_state.Exceptions;
//   * chunk verification, which an icache invalidation can retire;
//   * HLE host-call dispatch.
// The CPUState ABI exposes no view of ppc.Exceptions or the chassis' verified
// chunk set, so the batch instead ends whenever it crosses code that could
// change either.  Fault-capable hooks are wrapped for the duration of a batch:
// any external (MMU/MMIO) access, instruction fallback, or handled HLE call
// marks the batch "slow" and it stops after the current block.  A guest
// exception (ctx->exception) also ends the batch.  Gather-pipe (GX FIFO)
// writes are the exception: they are ordered, cannot fault, and are the bulk
// of draw output, so batches continue across them (COLORS_BATCH_GX=0 opts
// out).
//
// Known, deliberate scope limits
// ------------------------------
//   * The fallback-range list from Dolphin's config is private to the runtime,
//     so batching cannot observe it.  The environment-configured
//     STATICRECOMP_FALLBACK_RANGES list disables batching, and
//     COLORS_BATCH_DISPATCH=0 restores exact per-block behaviour.
//   * Dispatch tracing and sampling assume one block per dispatch, so
//     batching is disabled while either is active.
//   * Lockstep verification also assumes one block per dispatch, so batching
//     is disabled while STATICRECOMP_LOCKSTEP is enabled.
//   * The chassis lazily verifies a chunk on its first dispatch.  A batch can
//     run an unseen chunk before the chassis sees it.  Verification never
//     fails for this title (fallback stays zero over long runs); code
//     invalidation itself reaches the chassis through the instruction-fallback
//     hook (icbi/dcbi are not decoded natively), which ends the batch before
//     the invalidated chunk is entered again.
//
// Build integration
// -----------------
// The vendored module template still supplies the ABI glue and descriptor.
// The wrapper build renames the template's staticrecomp_get_module to
// colors_template_get_module; this file exports the real entry point with the
// descriptor's dispatch pointer replaced by the batching one.

#include "StaticRecompABI.h"

// The target is compiled with staticrecomp_get_module renamed to
// colors_template_get_module (see src/module/CMakeLists.txt).  Reclaim the
// real name for the override below.
#undef staticrecomp_get_module

#include "audio_hle.h"
#include "cpk_hle.h"
#include "render_hle.h"
#include "hle_support.h"
#include "movie_hle.h"
#include "shader_hle.h"
#include "render2d_hle.h"
#include "player_hle.h"
#include "particle_hle.h"
#include "arc_hle.h"
#include "generated.h"

#include <math.h>
#include <stdio.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define COLORS_BATCH_CYCLES_DEFAULT 20000
#define COLORS_BATCH_BLOCKS_DEFAULT 2048
#define COLORS_BATCH_CYCLES_MIN 1
#define COLORS_BATCH_CYCLES_MAX 16777216
#define COLORS_BATCH_BLOCKS_MIN 1
#define COLORS_BATCH_BLOCKS_MAX 4096

#if defined(_WIN32)
#define COLORS_MODULE_EXPORT __declspec(dllexport)
#else
#define COLORS_MODULE_EXPORT __attribute__((visibility("default")))
#endif

extern const StaticRecompModuleDesc* colors_template_get_module(void);

typedef int (*ColorsDispatch)(CPUState* ctx, u32 address);

static ColorsDispatch g_template_dispatch;
static bool g_batch_enabled;
static s64 g_batch_cycles;
static u32 g_batch_blocks;
static u32 g_idle_pc;
int g_batch_slow;
unsigned dolrecomp_call_depth;
static u64 s_batch_tb_base;
static s64 s_batch_dc_base;
static int s_batch_active;

static inline u64 colors_batch_timebase_now(CPUState* ctx)
{
  if (!s_batch_active)
    return ctx->timebase;
  return s_batch_tb_base + (u64)(s_batch_dc_base - ctx->downcount);
}

u64 colors_batch_current_timebase(CPUState* ctx)
{
  return colors_batch_timebase_now(ctx);
}
static bool g_batch_gx;
static CPUState* g_current_cpu;
static bool g_hooks_installed;
static bool g_sdk_hle = true;
int colors_hle_direct_enabled;
static u8* g_l1_cache;
// Saved hook set, valid only between colors_hooks_install/restore.
typedef struct ColorsSavedHooks
{
  PPCExternalRead external_read;
  PPCExternalWrite external_write;
  PPCExternalRead32 external_read32;
  PPCExternalWrite32 external_write32;
  PPCInstructionFallback instruction_fallback;
} ColorsSavedHooks;

static ColorsSavedHooks g_saved_hooks;

#define COLORS_L1_CACHE_BASE 0xE0000000u
#define COLORS_L1_CACHE_SIZE 0x00040000u

#define COLORS_CHUNK_BASE 0x800113C0u
#define COLORS_CHUNK_SPAN 0x00701240u
#define COLORS_CHUNK_SIZE 0x00004000u
#define COLORS_CHUNK_COUNT ((COLORS_CHUNK_SPAN + COLORS_CHUNK_SIZE - 1u) / COLORS_CHUNK_SIZE)

static inline bool colors_l1_offset(u32 ea, u8 size, u32* off_out)
{
  const u32 off = ea - COLORS_L1_CACHE_BASE;
  if (!g_l1_cache || off >= COLORS_L1_CACHE_SIZE ||
      (u32)size > COLORS_L1_CACHE_SIZE - off)
    return false;
  *off_out = off;
  return true;
}

static inline u64 colors_l1_read(u32 off, u8 size)
{
  const u8* p = g_l1_cache + off;
  switch (size)
  {
  case 1:
    return p[0];
  case 2:
    return ((u64)p[0] << 8) | (u64)p[1];
  case 4:
    return ((u64)p[0] << 24) | ((u64)p[1] << 16) | ((u64)p[2] << 8) | (u64)p[3];
  default:
    return ((u64)p[0] << 56) | ((u64)p[1] << 48) | ((u64)p[2] << 40) |
           ((u64)p[3] << 32) | ((u64)p[4] << 24) | ((u64)p[5] << 16) |
           ((u64)p[6] << 8) | (u64)p[7];
  }
}

static inline void colors_l1_write(u32 off, u64 value, u8 size)
{
  u8* p = g_l1_cache + off;
  switch (size)
  {
  case 1:
    p[0] = (u8)value;
    break;
  case 2:
    p[0] = (u8)(value >> 8);
    p[1] = (u8)value;
    break;
  case 4:
    p[0] = (u8)(value >> 24);
    p[1] = (u8)(value >> 16);
    p[2] = (u8)(value >> 8);
    p[3] = (u8)value;
    break;
  default:
    p[0] = (u8)(value >> 56);
    p[1] = (u8)(value >> 48);
    p[2] = (u8)(value >> 40);
    p[3] = (u8)(value >> 32);
    p[4] = (u8)(value >> 24);
    p[5] = (u8)(value >> 16);
    p[6] = (u8)(value >> 8);
    p[7] = (u8)value;
    break;
  }
}

// --------------------------------------------------------------------------
// Fault-capable hook wrappers.  Each one marks the current batch as ending at
// the next block boundary and forwards to the chassis' hook unchanged.
// --------------------------------------------------------------------------

static inline void colors_hle_gx_flush(CPUState* cpu);
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef unsigned short (*ColorsRuntimeMiRead16Fn)(unsigned int);
typedef void (*ColorsRuntimeMiWrite16Fn)(unsigned int, unsigned short);
typedef unsigned int (*ColorsRuntimeMiTimer7Fn)(void);
typedef void (*ColorsRuntimeGxWriteBytesFn)(CPUState*, const unsigned char*, unsigned int);
typedef int (*ColorsRuntimeScreenSizeFn)(unsigned int*, unsigned int*);
static ColorsRuntimeMiRead16Fn colors_runtime_mi_read16;
static ColorsRuntimeMiWrite16Fn colors_runtime_mi_write16;
static ColorsRuntimeMiTimer7Fn colors_runtime_mi_timer7;
static ColorsRuntimeGxWriteBytesFn colors_runtime_gx_write_bytes;
static ColorsRuntimeScreenSizeFn colors_runtime_screen_size;

static void colors_resolve_runtime_hooks(void)
{
  HMODULE hm = GetModuleHandleA(NULL);
  if (!hm)
    return;
  colors_runtime_mi_read16 =
      (ColorsRuntimeMiRead16Fn)(void*)GetProcAddress(hm, "colors_runtime_mi_read16");
  colors_runtime_mi_write16 =
      (ColorsRuntimeMiWrite16Fn)(void*)GetProcAddress(hm, "colors_runtime_mi_write16");
  colors_runtime_mi_timer7 =
      (ColorsRuntimeMiTimer7Fn)(void*)GetProcAddress(hm, "colors_runtime_mi_timer7");
  colors_runtime_gx_write_bytes =
      (ColorsRuntimeGxWriteBytesFn)(void*)GetProcAddress(hm, "colors_runtime_gx_write_bytes");
  colors_runtime_screen_size =
      (ColorsRuntimeScreenSizeFn)(void*)GetProcAddress(hm, "colors_runtime_screen_size");
}
#else
extern unsigned short colors_runtime_mi_read16(unsigned int offset) __attribute__((weak));
extern void colors_runtime_mi_write16(unsigned int offset, unsigned short value)
    __attribute__((weak));
extern unsigned int colors_runtime_mi_timer7(void) __attribute__((weak));
extern void colors_runtime_gx_write_bytes(CPUState* cpu, const unsigned char* data,
                                         unsigned int len) __attribute__((weak));
extern int colors_runtime_screen_size(unsigned int* width, unsigned int* height)
    __attribute__((weak));
static inline void colors_resolve_runtime_hooks(void) {}
#endif

static inline bool colors_mi_offset(u32 ea, u8 size, u32* out)
{
  if (size != 2u)
    return false;
  const u32 page = ea & 0xFFFFF000u;
  if (page != 0xCC004000u && page != 0x0C004000u && page != 0x8C004000u)
    return false;
  *out = ea & 0xFFFu;
  return true;
}


static inline void colors_hle_gx_stage_bytes(CPUState* cpu, const u8* data, u32 len);
static inline void colors_hle_gx_stage8(CPUState* cpu, u8 value);
static inline void colors_hle_gx_stage16(CPUState* cpu, u16 value);
static inline void colors_hle_gx_stage32(CPUState* cpu, u32 value);

static u64 colors_external_read(CPUState* cpu, u32 ea, u8 size)
{
  u32 l1_off;
  if (colors_l1_offset(ea, size, &l1_off))
  {
    return colors_l1_read(l1_off, size);
  }
  u32 mi_off;
  if (colors_mi_offset(ea, size, &mi_off) && colors_runtime_mi_read16)
  {
    return colors_runtime_mi_read16(mi_off);
  }
  colors_hle_gx_flush(cpu);
  g_batch_slow = 1;
  return g_saved_hooks.external_read(cpu, ea, size);
}

static void colors_external_write(CPUState* cpu, u32 ea, u64 value, u8 size)
{
  // The gather-pipe page (0xCC008000) is ordinary ordered MMIO: GPFifo appends
  // to its buffer synchronously and cannot raise a guest exception, so there
  // is no chassis-visible state to re-check before the next block.  Draw
  // output is the bulk of MMIO on this title, so keep guest writes in a
  // module-side staging buffer and submit them in bulk at safe boundaries.
  if (g_batch_gx && (ea & 0xFFFFF000u) == 0xCC008000u)
  {
    switch (size)
    {
    case 1:
      colors_hle_gx_stage8(cpu, (u8)value);
      return;
    case 2:
      colors_hle_gx_stage16(cpu, (u16)value);
      return;
    case 4:
      colors_hle_gx_stage32(cpu, (u32)value);
      return;
    default:
    {
      u8 bytes[8];
      for (u32 i = 0; i < size && i < 8u; ++i)
        bytes[i] = (u8)(value >> (8u * (size - 1u - i)));
      colors_hle_gx_stage_bytes(cpu, bytes, size < 8u ? size : 8u);
      return;
    }
    }
  }
  u32 l1_off;
  if (colors_l1_offset(ea, size, &l1_off))
  {
    colors_l1_write(l1_off, value, size);
    return;
  }
  u32 mi_off;
  if (colors_mi_offset(ea, size, &mi_off) && colors_runtime_mi_write16)
  {
    colors_runtime_mi_write16(mi_off, (unsigned short)value);
    return;
  }
  colors_hle_gx_flush(cpu);
  g_batch_slow = 1;
  g_saved_hooks.external_write(cpu, ea, value, size);
}

static u32 colors_external_read32(CPUState* cpu, u32 ea, u8 rid)
{
  colors_hle_gx_flush(cpu);
  g_batch_slow = 1;
  return g_saved_hooks.external_read32(cpu, ea, rid);
}

static void colors_external_write32(CPUState* cpu, u32 ea, u32 value, u8 rid)
{
  colors_hle_gx_flush(cpu);
  g_batch_slow = 1;
  g_saved_hooks.external_write32(cpu, ea, value, rid);
}

static void colors_instruction_fallback(CPUState* cpu, u32 raw, u32 cia)
{
  // Cache maintenance instructions execute via the chassis fast path without
  // changing architectural state.  Only icbi can invalidate a verified chunk,
  // so dcbf/dcbst/dcbi (with dcache emulation off, the default) stay inside
  // the batch; otherwise a 32-byte flush loop would end a batch every block.
  bool batch_safe = false;
  if ((raw >> 26) == 31u)
  {
    const u32 xo = (raw >> 1) & 0x3FFu;
    batch_safe = xo == 54u || xo == 86u ||
                 (xo == 470u && (cpu->msr & PPC_MSR_PR) == 0);
  }
  if (!batch_safe)
  {
    colors_hle_gx_flush(cpu);
    g_batch_slow = 1;
  }
  g_saved_hooks.instruction_fallback(cpu, raw, cia);
}

// Native replacements for hot, guest-visible library routines that are pure
// memory/cache operations.  These run on the CPU thread inside a batch and do
// not end it: they only touch guest RAM/registers and cannot raise exceptions.
static __attribute__((noinline)) u8* colors_guest_ptr_slow(CPUState* cpu, u32 addr, u64 len)
{
  const u32 off = addr & 0x3FFFFFFFu;
  if (cpu->exram && off >= 0x10000000u)
  {
    const u32 eoff = off - 0x10000000u;
    if ((u64)eoff + len <= cpu->exram_size)
      return cpu->exram + eoff;
  }
  if (g_l1_cache && addr >= 0xE0000000u)
  {
    const u64 l1 = (u64)(addr - 0xE0000000u);
    if (l1 + len <= 0x00040000u)
      return g_l1_cache + l1;
  }
  return NULL;
}

static inline __attribute__((always_inline)) u8* colors_guest_ptr(CPUState* cpu, u32 addr, u64 len)
{
  if (__builtin_expect((addr & 0x80000000u) != 0u, 1))
  {
    const u32 off = addr & 0x3FFFFFFFu;
    if (__builtin_expect((u64)off + len <= cpu->ram_size, 1))
      return cpu->ram + off;
  }
  return colors_guest_ptr_slow(cpu, addr, len);
}

static inline __attribute__((always_inline)) bool colors_guest_read_u8(CPUState* cpu, u32 addr, u8* out)
{
  u8* p = colors_guest_ptr(cpu, addr, 1u);
  if (!p)
    return false;
  *out = *p;
  return true;
}

static inline __attribute__((always_inline)) bool colors_guest_read_u16(CPUState* cpu, u32 addr, u16* out)
{
  u8* p = colors_guest_ptr(cpu, addr, 2u);
  if (!p)
    return false;
  *out = (u16)(((u16)p[0] << 8) | (u16)p[1]);
  return true;
}

static inline __attribute__((always_inline)) bool colors_guest_read_u32(CPUState* cpu, u32 addr, u32* out)
{
  u8* p = colors_guest_ptr(cpu, addr, 4u);
  if (!p)
    return false;
  *out = ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
  return true;
}

static inline __attribute__((always_inline)) bool colors_guest_write_u32(CPUState* cpu, u32 addr, u32 value)
{
  u8* p = colors_guest_ptr(cpu, addr, 4u);
  if (!p)
    return false;
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(cpu, p, 4u);
  p[0] = (u8)(value >> 24);
  p[1] = (u8)(value >> 16);
  p[2] = (u8)(value >> 8);
  p[3] = (u8)value;
  return true;
}

static inline __attribute__((always_inline)) bool colors_guest_write_u8(CPUState* cpu, u32 addr, u8 value)
{
  u8* p = colors_guest_ptr(cpu, addr, 1u);
  if (!p)
    return false;
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(cpu, p, 1u);
  *p = value;
  return true;
}

static inline __attribute__((always_inline)) bool colors_guest_write_u16(CPUState* cpu, u32 addr, u16 value)
{
  u8* p = colors_guest_ptr(cpu, addr, 2u);
  if (!p)
    return false;
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(cpu, p, 2u);
  p[0] = (u8)(value >> 8);
  p[1] = (u8)value;
  return true;
}

static inline u32 colors_load_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static inline void colors_store_be32_raw(u8* p, u32 value)
{
  p[0] = (u8)(value >> 24);
  p[1] = (u8)(value >> 16);
  p[2] = (u8)(value >> 8);
  p[3] = (u8)value;
}

static inline void colors_store_be32(u8* p, u32 value)
{
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(g_current_cpu, p, 4u);
  colors_store_be32_raw(p, value);
}

static inline bool colors_sdk_copy(CPUState* ctx, u32 dst, u32 src, u32 len, s64 charge)
{
  u8* d = colors_guest_ptr(ctx, dst, len);
  u8* s = colors_guest_ptr(ctx, src, len);
  if (!d || !s)
    return false;
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(ctx, d, len);
  memmove(d, s, len);
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// Common element/bit helpers in the 0x80595xxx engine utility cluster.
static inline bool colors_sdk_bit_test(CPUState* ctx)
{
  u32 base = 0, word = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3], &base))
    return false;
  u32 result = 0;
  if (base != 0 && ctx->gpr[4] < 8u)
  {
    if (!colors_guest_read_u32(ctx, base, &word))
      return false;
    result = (word >> ctx->gpr[4]) & 1u;
  }
  ctx->gpr[3] = result;
  ctx->downcount -= 8;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_elem_ptr(CPUState* ctx, u32 stride)
{
  u32 base = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3], &base))
    return false;
  if (base == 0 || ctx->gpr[4] >= 8u)
    ctx->gpr[3] = 0;
  else
    ctx->gpr[3] = base + ctx->gpr[4] * stride + 4u;
  ctx->downcount -= 8;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_table_lookup(CPUState* ctx, u32 table_off)
{
  u32 p = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3], &p))
    return false;
  u32 off = 0;
  if (!colors_guest_read_u32(ctx, p + table_off, &off))
    return false;
  const u32 base = off ? p + off : 0;
  u32 result = 0;
  if (base != 0)
  {
    const u32 slot = base + ((ctx->gpr[4] + 1u) << 4);
    u32 rel = 0;
    if (!colors_guest_read_u32(ctx, slot + 20u, &rel))
      return false;
    if (rel)
      result = base + rel;
  }
  ctx->gpr[3] = result;
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_getter(CPUState* ctx)
{
  u32 result = 0;
  if (ctx->gpr[4] == 0)
  {
    if (!colors_guest_read_u32(ctx, ctx->gpr[3], &result))
      return false;
  }
  else
  {
    u16 off = 0;
    if (!colors_guest_read_u16(ctx, ctx->gpr[3] + 10u, &off))
      return false;
    if (!colors_guest_read_u32(ctx, ctx->gpr[4] + off + 4u, &result))
      return false;
  }
  ctx->gpr[3] = result;
  ctx->downcount -= 6;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_slot_getter(CPUState* ctx)
{
  u32 base = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3], &base))
    return false;
  if (base == 0 || ctx->gpr[4] - 1u > 2u)
  {
    ctx->downcount -= 6;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  const u32 addr = base + ctx->gpr[4];
  const u32 r5 = ctx->gpr[5], r6 = ctx->gpr[6];
  if (r5)
  {
    u8 v = 0;
    if (!colors_guest_read_u8(ctx, addr + 3u, &v) ||
        !colors_guest_write_u32(ctx, r5, v))
      return false;
  }
  if (r6)
  {
    u8 v = 0;
    if (!colors_guest_read_u8(ctx, addr + 7u, &v) ||
        !colors_guest_write_u8(ctx, r6, v))
      return false;
  }
  ctx->gpr[3] = addr;
  ctx->downcount -= 10;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x800043C4: MSL memmove(dst=r3, src=r4, len=r5).
static inline bool colors_sdk_memmove(CPUState* ctx)
{
  const u32 dst = ctx->gpr[3];
  const u32 src = ctx->gpr[4];
  const u32 len = ctx->gpr[5];
  if (len != 0)
  {
    u8* d = colors_guest_ptr(ctx, dst, len);
    u8* s = colors_guest_ptr(ctx, src, len);
    if (!d || !s)
      return false;
    if (__builtin_expect(colors_render_hle_capturing, 0))
      colors_render_hle_note_ptr(ctx, d, len);
    memmove(d, s, len);
    // Approximate the cycle cost of the emulated copy loops so emulated
    // timing stays in the same range as the recompiled function.
    const u64 cost = len < 20u ? 6ull + (u64)len * 3ull
                               : 8ull + (((u64)len + 15ull) >> 4) * 11ull;
    ctx->downcount -= (s64)cost;
  }
  else
  {
    ctx->downcount -= 3;
  }
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8033B0A0..0x8033B1F0: SDK cache maintenance range helpers.  With dcache
// emulation off these are architectural no-ops in GXRuntime; the recompiled
// dcbf/dcbi/dcbst/icbi loops otherwise pay a host fallback round trip per
// 32-byte line.
static inline bool colors_sdk_cache_range(CPUState* ctx)
{
  const u32 addr = ctx->gpr[3];
  const u32 len = ctx->gpr[4];
  u64 lines = 0;
  if (len != 0)
  {
    lines = ((u64)(addr & 31u) + (u64)len + 31ull) >> 5;
    ctx->downcount -= (s64)(lines * 8ull + 6ull);
    ctx->gpr[3] = addr + (u32)(lines * 32ull);
  }
  else
  {
    ctx->downcount -= 3;
  }
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8033B190: SDK range zero built on dcbz (32-byte aligned clear).
static inline bool colors_sdk_dcbz_zero(CPUState* ctx)
{
  const u32 addr = ctx->gpr[3];
  const u32 len = ctx->gpr[4];
  if (len == 0)
  {
    ctx->downcount -= 3;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  const u32 first = addr & ~31u;
  const u64 lines = ((u64)(addr & 31u) + (u64)len + 31ull) >> 5;
  const u64 total = lines * 32ull;
  u8* p = colors_guest_ptr(ctx, first, total);
  if (!p)
    return false;
  memset(p, 0, (size_t)total);
  ctx->downcount -= (s64)(lines * 8ull + 4ull);
  ctx->gpr[3] = addr + (u32)total;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// Matches the PSQ single-precision load/store round trip (the store side
// flushes denormal results to signed zero).
static inline u32 colors_psq_roundtrip_bits(u32 bits)
{
  // Round-tripping a guest single through its exact double representation
  // preserves every non-zero exponent pattern; subnormals flush to signed
  // zero on the PSQ store path.
  if (__builtin_expect((bits & 0x7F800000u) != 0u, 1))
    return bits;
  return bits & 0x80000000u;
}

static inline bool colors_sdk_psq_copy(CPUState* ctx, u32 dst, u32 src, u32 count, s64 charge)
{
  const u32 len = count * 4u;
  const u8* s = colors_guest_ptr(ctx, src, len);
  u8* d = colors_guest_ptr(ctx, dst, len);
  if (!s || !d)
    return false;
  for (u32 i = 0; i < count; ++i)
  {
    const u32 bits = colors_load_be32(s + i * 4u);
    colors_store_be32(d + i * 4u, colors_psq_roundtrip_bits(bits));
  }
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline f32 colors_load_f32_guest(const u8* p)
{
  const u32 bits = colors_load_be32(p);
  f32 value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

static inline void colors_store_f32_guest(u8* p, f32 value)
{
  u32 bits;
  memcpy(&bits, &value, sizeof(bits));
  colors_store_be32(p, bits);
}

static __attribute__((noinline)) f64 colors_f32_to_f64_slow(u32 bits)
{
  return dolrecomp_f32_from_bits(bits);
}

static inline f64 colors_f32_to_f64_guest(u32 bits)
{
  const u32 exp = bits & 0x7F800000u;
  if (__builtin_expect(exp != 0u && exp != 0x7F800000u, 1))
  {
    f32 value;
    memcpy(&value, &bits, sizeof(value));
    return (f64)value;
  }
  return colors_f32_to_f64_slow(bits);
}

static __attribute__((noinline)) u32 colors_f32_to_bits_slow(f64 value)
{
  return dolrecomp_f32_to_bits(value);
}

static inline u32 colors_f32_to_bits_guest(f64 value)
{
  u64 bits;
  memcpy(&bits, &value, sizeof(bits));
  const u32 exp = (u32)((bits >> 52) & 0x7FFu);
  if (__builtin_expect(exp > 896u || (bits & 0x7FFFFFFFFFFFFFFFull) == 0u, 1))
    return (u32)(((bits >> 32) & 0xC0000000u) | ((bits >> 29) & 0x3FFFFFFFu));
  return colors_f32_to_bits_slow(value);
}

// 0x80348C70: float dot3(const float* a /*r3*/, const float* b /*r4*/) -> f1.
static inline bool colors_sdk_dot3(CPUState* ctx)
{
  u8* a = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  u8* b = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  if (!a || !b)
    return false;
  const f32 a0 = colors_load_f32_guest(a + 0);
  const f32 a1 = colors_load_f32_guest(a + 4);
  const f32 a2 = colors_load_f32_guest(a + 8);
  const f32 b0 = colors_load_f32_guest(b + 0);
  const f32 b1 = colors_load_f32_guest(b + 4);
  const f32 b2 = colors_load_f32_guest(b + 8);
  const f32 p0 = a1 * b1;
  const f32 p1 = a2 * b2;
  const f32 madd = fmaf(a0, b0, p0);
  const f32 result = (f32)(madd + p1);
  ctx->fpr[1] = (f64)result;
  ctx->ps1[1] = (f64)p1;
  ctx->downcount -= 10;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x80348C00: float length_sq3(const float* v /*r3*/) -> f1.
static inline bool colors_sdk_length_sq3(CPUState* ctx)
{
  u8* v = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!v)
    return false;
  const f32 x = colors_load_f32_guest(v + 0);
  const f32 y = colors_load_f32_guest(v + 4);
  const f32 z = colors_load_f32_guest(v + 8);
  const f32 x2 = x * x;
  const f32 y2 = y * y;
  const f32 madd = fmaf(z, z, x2);
  const f32 result = (f32)(madd + y2);
  ctx->fpr[1] = (f64)result;
  ctx->ps1[1] = (f64)y2;
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x80348840: transform a 3D point by a 4x4 affine matrix:
//   r3 -> matrix rows (stride 16), r4 -> vec3 (implicit w=1), r5 -> vec3 out.
static inline bool colors_sdk_mtx_mul_point(CPUState* ctx)
{
  u8* m = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  u8* v = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[5], 12u);
  if (!m || !v || !out)
    return false;
  const f32 x = colors_load_f32_guest(v + 0);
  const f32 y = colors_load_f32_guest(v + 4);
  const f32 z = colors_load_f32_guest(v + 8);
  for (u32 row = 0; row < 3; ++row)
  {
    const u8* r = m + row * 16u;
    const f32 m0 = colors_load_f32_guest(r + 0);
    const f32 m1 = colors_load_f32_guest(r + 4);
    const f32 m2 = colors_load_f32_guest(r + 8);
    const f32 m3 = colors_load_f32_guest(r + 12);
    const f32 p0 = m0 * x;
    const f32 p1 = m1 * y;
    const f32 l0 = fmaf(m2, z, p0);
    const f32 l1 = (f32)(m3 + p1);
    colors_store_f32_guest(out + row * 4u, (f32)(l0 + l1));
  }
  ctx->downcount -= 40;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// Compiler register save/restore helpers: 0x80370528/_savegpr_14 through
// 0x8037056c/_savegpr_31 and the matching restore entries at
// 0x80370574/_restgpr_14 .. 0x803705b8/_restgpr_31.  Each entry saves or
// restores registers n..31 as big-endian words at r11 - 4*(32-n) .. r11-4.
static inline bool colors_sdk_gpr_helpers(CPUState* ctx, u32 address)
{
  if (address >= 0x80370528u && address < 0x80370574u)
  {
    const u32 n = 14u + ((address - 0x80370528u) >> 2);
    const u32 words = 32u - n;
    if ((address - 0x80370528u) & 3u)
      return false;
    u8* p = colors_guest_ptr(ctx, ctx->gpr[11] - words * 4u, (u64)words * 4u);
    if (!p)
      return false;
    if (__builtin_expect(colors_render_hle_capturing, 0))
      colors_render_hle_note_ptr(ctx, p, words * 4u);
    if (__builtin_expect(n == 27u, 1))
    {
      colors_store_be32_raw(p + 0u, ctx->gpr[27]);
      colors_store_be32_raw(p + 4u, ctx->gpr[28]);
      colors_store_be32_raw(p + 8u, ctx->gpr[29]);
      colors_store_be32_raw(p + 12u, ctx->gpr[30]);
      colors_store_be32_raw(p + 16u, ctx->gpr[31]);
    }
    else
    {
      for (u32 r = n; r < 32u; ++r, p += 4)
        colors_store_be32_raw(p, ctx->gpr[r]);
    }
    ctx->downcount -= (s64)(words * 2u + 2u);
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  if (address >= 0x80370574u && address < 0x803705c0u)
  {
    const u32 n = 14u + ((address - 0x80370574u) >> 2);
    const u32 words = 32u - n;
    if ((address - 0x80370574u) & 3u)
      return false;
    const u8* p = colors_guest_ptr(ctx, ctx->gpr[11] - words * 4u, (u64)words * 4u);
    if (!p)
      return false;
    if (__builtin_expect(n == 27u, 1))
    {
      ctx->gpr[27] = colors_load_be32(p + 0u);
      ctx->gpr[28] = colors_load_be32(p + 4u);
      ctx->gpr[29] = colors_load_be32(p + 8u);
      ctx->gpr[30] = colors_load_be32(p + 12u);
      ctx->gpr[31] = colors_load_be32(p + 16u);
    }
    else
    {
      for (u32 r = n; r < 32u; ++r, p += 4)
        ctx->gpr[r] = colors_load_be32(p);
    }
    ctx->downcount -= (s64)(words * 2u + 2u);
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  return false;
}

static inline bool colors_sdk_vec_scale(CPUState* ctx)
{
  u8* in = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  if (!in || !out)
    return false;
  const f32 s = (f32)ctx->fpr[1];
  const f32 x = colors_load_f32_guest(in + 0) * s;
  const f32 y = colors_load_f32_guest(in + 4) * s;
  const f32 z = colors_load_f32_guest(in + 8) * s;
  colors_store_f32_guest(out + 0, x);
  colors_store_f32_guest(out + 4, y);
  colors_store_f32_guest(out + 8, z);
  ctx->fpr[0] = (f64)x;
  ctx->ps1[0] = (f64)y;
  ctx->fpr[1] = (f64)z;
  ctx->ps1[1] = (f64)s;
  ctx->downcount -= 8;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_cross3(CPUState* ctx)
{
  u8* a = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  u8* b = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[5], 12u);
  if (!a || !b || !out)
    return false;
  const f32 ax = colors_load_f32_guest(a + 0);
  const f32 ay = colors_load_f32_guest(a + 4);
  const f32 az = colors_load_f32_guest(a + 8);
  const f32 bx = colors_load_f32_guest(b + 0);
  const f32 by = colors_load_f32_guest(b + 4);
  const f32 bz = colors_load_f32_guest(b + 8);
  const f32 bxaz = bx * az;
  const f32 byaz = by * az;
  const f32 bxax = bx * ax;
  const f32 byax = by * ax;
  const f32 f5_0 = fmaf(ax, bz, -bxaz);
  const f32 f5_1 = fmaf(ay, bz, -byaz);
  const f32 f8_1 = fmaf(ay, bx, -byax);
  colors_store_f32_guest(out + 0, f5_1);
  colors_store_f32_guest(out + 4, -f5_0);
  colors_store_f32_guest(out + 8, -f8_1);
  ctx->downcount -= 14;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_os_disable_int(CPUState* ctx)
{
  const u32 old = ctx->msr;
  ctx->msr = old & ~0x8000u;
  ctx->gpr[3] = (old >> 15) & 1u;
  ctx->downcount -= 10;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_os_enable_int(CPUState* ctx)
{
  const u32 old = ctx->msr;
  ctx->msr = old | 0x8000u;
  ctx->gpr[3] = (old >> 15) & 1u;
  ctx->downcount -= 10;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_os_restore_int(CPUState* ctx)
{
  const u32 old = ctx->msr;
  const bool enable = ctx->gpr[3] != 0;
  ctx->msr = enable ? (old | 0x8000u) : (old & ~0x8000u);
  ctx->gpr[3] = (old >> 15) & 1u;
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_timebase(CPUState* ctx)
{
  const u64 tb = colors_batch_timebase_now(ctx);
  ctx->gpr[3] = (u32)(tb >> 32);
  ctx->gpr[4] = (u32)tb;
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_fixed_flag_getter(CPUState* ctx)
{
  static const u8* s_flag_ptr;
  const u8* p = s_flag_ptr;
  if (__builtin_expect(p == 0, 0))
  {
    p = colors_guest_ptr(ctx, 0x8080EE68u, 1u);
    if (!p)
      return false;
    s_flag_ptr = p;
  }
  const u8 v = *p;
  ctx->gpr[3] = (u32)(s32)(s8)v;
  ctx->downcount -= 18;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_any_nonzero3(CPUState* ctx)
{
  u32 a = 0, b = 0, c = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3], &a) ||
      !colors_guest_read_u32(ctx, ctx->gpr[3] + 4u, &b) ||
      !colors_guest_read_u32(ctx, ctx->gpr[3] + 8u, &c))
    return false;
  ctx->gpr[3] = (a | b | c) != 0 ? 1u : 0u;
  ctx->downcount -= 14;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline f32 colors_load_f32_bits_canon(CPUState* ctx, u32 addr, bool* ok)
{
  u8* p = colors_guest_ptr(ctx, addr, 4u);
  if (!p)
  {
    *ok = false;
    return 0.0f;
  }
  return colors_load_f32_guest(p);
}

static inline bool colors_sdk_vec_addsub3(CPUState* ctx, bool subtract, s64 charge)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  bool ok = true;
  const f32 sx = colors_load_f32_bits_canon(ctx, ctx->gpr[4] + 0u, &ok);
  const f32 sy = colors_load_f32_bits_canon(ctx, ctx->gpr[4] + 4u, &ok);
  const f32 sz = colors_load_f32_bits_canon(ctx, ctx->gpr[4] + 8u, &ok);
  const f32 tx = colors_load_f32_bits_canon(ctx, ctx->gpr[5] + 0u, &ok);
  const f32 ty = colors_load_f32_bits_canon(ctx, ctx->gpr[5] + 4u, &ok);
  const f32 tz = colors_load_f32_bits_canon(ctx, ctx->gpr[5] + 8u, &ok);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!ok || !out)
    return false;
  const f32 rx = subtract ? (f32)(sx - tx) : (f32)(sx + tx);
  const f32 ry = subtract ? (f32)(sy - ty) : (f32)(sy + ty);
  const f32 rz = subtract ? (f32)(sz - tz) : (f32)(sz + tz);
  colors_store_f32_guest(out + 0u, rx);
  colors_store_f32_guest(out + 4u, ry);
  colors_store_f32_guest(out + 8u, rz);
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_store3_fpr(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  const u32 dst = ctx->gpr[3];
  if (!colors_guest_ptr(ctx, dst, 12u))
    return false;
  colors_guest_write_u32(ctx, dst + 0u, colors_f32_to_bits_guest(ctx->fpr[1]));
  colors_guest_write_u32(ctx, dst + 4u, colors_f32_to_bits_guest(ctx->fpr[2]));
  colors_guest_write_u32(ctx, dst + 8u, colors_f32_to_bits_guest(ctx->fpr[3]));
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_vec_scale_swapped(CPUState* ctx)
{
  const u32 a = ctx->gpr[3];
  const u32 b = ctx->gpr[4];
  ctx->gpr[0] = a;
  ctx->gpr[3] = b;
  ctx->gpr[4] = a;
  return colors_sdk_vec_scale(ctx);
}

static inline void colors_store_f32_psq_guest(u8* p, f32 value)
{
  u32 bits;
  memcpy(&bits, &value, sizeof(bits));
  colors_store_be32(p, colors_psq_roundtrip_bits(bits));
}

static inline bool colors_sdk_byte_getter(CPUState* ctx, u32 off, bool sign_ext, u32 null_value)
{
  u32 obj = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3], &obj))
    return false;
  if (obj == 0)
  {
    ctx->gpr[3] = null_value;
  }
  else
  {
    u8 v = 0;
    if (!colors_guest_read_u8(ctx, obj + off, &v))
      return false;
    ctx->gpr[3] = sign_ext ? (u32)(s32)(s8)v : (u32)v;
  }
  ctx->downcount -= 8;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_table_ptr_getter(CPUState* ctx, u32 off)
{
  u32 p = 0, rel = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3], &p))
    return false;
  if (!colors_guest_read_u32(ctx, p + off, &rel))
    return false;
  ctx->gpr[3] = rel ? p + rel : 0u;
  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_fixed_u32_getter(CPUState* ctx, u32 addr)
{
  const u8* p = colors_guest_ptr(ctx, addr, 4u);
  if (!p)
    return false;
  ctx->gpr[3] = colors_load_be32(p);
  ctx->downcount -= 6;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_indexed_table_getter(CPUState* ctx, u32 table_addr)
{
  u32 value = 0;
  if (!colors_guest_read_u32(ctx, table_addr + (ctx->gpr[3] << 2), &value))
    return false;
  ctx->gpr[3] = value;
  ctx->downcount -= 8;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_cfg_count_getter(CPUState* ctx, bool shifted)
{
  u32 v = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + 8u, &v))
    return false;
  const u32 field = shifted ? ((v >> 10) & 0x3FFu) : (v & 0x3FFu);
  ctx->gpr[3] = (field + 1u) & 0xFFFFu;
  ctx->downcount -= 10;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_field_u32_getter(CPUState* ctx, u32 off)
{
  u32 v = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + off, &v))
    return false;
  ctx->gpr[3] = v;
  ctx->downcount -= 5;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_bit31_getter(CPUState* ctx)
{
  u8 v = 0;
  if (!colors_guest_read_u8(ctx, ctx->gpr[3] + 31u, &v))
    return false;
  ctx->gpr[3] = v & 1u;
  ctx->downcount -= 7;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_ptr32_getter(CPUState* ctx)
{
  u32 p = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + 4u, &p))
    return false;
  u32 v = 0;
  if (p != 0 && !colors_guest_read_u32(ctx, p, &v))
    return false;
  ctx->gpr[3] = v;
  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_float_getter_ptr8(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u32 p = 0, bits = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + 8u, &p) ||
      !colors_guest_read_u32(ctx, p + 12u, &bits))
    return false;
  const f64 value = colors_f32_to_f64_guest(bits);
  ctx->fpr[1] = ctx->ps1[1] = value;
  ctx->gpr[3] = p;
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_zero_two_words(CPUState* ctx)
{
  if (!colors_guest_ptr(ctx, ctx->gpr[3], 8u))
    return false;
  colors_guest_write_u32(ctx, ctx->gpr[3], 0u);
  colors_guest_write_u32(ctx, ctx->gpr[3] + 4u, 0u);
  ctx->downcount -= 9;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_store_word_arg(CPUState* ctx)
{
  if (!colors_guest_write_u32(ctx, ctx->gpr[3], ctx->gpr[4]))
    return false;
  ctx->downcount -= 4;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_range_contains(CPUState* ctx)
{
  u32 start = 0, end = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + 16u, &start) ||
      !colors_guest_read_u32(ctx, ctx->gpr[3] + 20u, &end))
    return false;
  const u32 v = ctx->gpr[4];
  ctx->gpr[3] = (start <= v && v < end) ? 1u : 0u;
  ctx->downcount -= 11;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_compare_scaled10(CPUState* ctx)
{
  u32 a0 = 0, a1 = 0, b0 = 0, b1 = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + 0u, &a0) ||
      !colors_guest_read_u32(ctx, ctx->gpr[3] + 4u, &a1) ||
      !colors_guest_read_u32(ctx, ctx->gpr[4] + 0u, &b0) ||
      !colors_guest_read_u32(ctx, ctx->gpr[4] + 4u, &b1))
    return false;
  const u32 lhs = a1 + a0 * 10u;
  const u32 rhs = b1 + b0 * 10u;
  ctx->gpr[3] = lhs < rhs ? 1u : 0u;
  ctx->downcount -= 16;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_copy3_f32_scatter(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u8* s = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* d = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  if (!s || !d)
    return false;
  for (u32 i = 0; i < 3; ++i)
  {
    const f64 v = colors_f32_to_f64_guest(colors_load_be32(s + i * 4u));
    colors_store_be32(d + 12u + i * 16u, colors_f32_to_bits_guest(v));
  }
  ctx->downcount -= 14;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_gather3_f32(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  const u32 off = ctx->gpr[5] << 2;
  const u32 row = ctx->gpr[4] + off;
  u8* src = colors_guest_ptr(ctx, row, 36u);
  u8* dst = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!src || !dst)
    return false;
  for (u32 i = 0; i < 3; ++i)
  {
    const u32 bits = colors_load_be32(src + i * 16u);
    colors_store_be32(dst + i * 4u, colors_f32_to_bits_guest(colors_f32_to_f64_guest(bits)));
  }
  ctx->downcount -= 16;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_scatter3_f32(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  const u32 off = ctx->gpr[4] << 2;
  const u32 base = ctx->gpr[3] + off;
  u8* src = colors_guest_ptr(ctx, ctx->gpr[5], 12u);
  u8* dst = colors_guest_ptr(ctx, base, 36u);
  if (!src || !dst)
    return false;
  for (u32 i = 0; i < 3; ++i)
  {
    const u32 bits = colors_load_be32(src + i * 4u);
    colors_store_be32(dst + i * 16u, colors_f32_to_bits_guest(colors_f32_to_f64_guest(bits)));
  }
  ctx->gpr[3] = base;
  ctx->downcount -= 14;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_lerp3_f32(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u8* a = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* b = colors_guest_ptr(ctx, ctx->gpr[5], 12u);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!a || !b || !out)
    return false;
  const f32 alpha = (f32)ctx->fpr[1];
  for (u32 i = 0; i < 3; ++i)
  {
    const f32 av = colors_load_f32_guest(a + i * 4u);
    const f32 bv = colors_load_f32_guest(b + i * 4u);
    const f32 diff = (f32)(bv - av);
    const f32 r = fmaf(alpha, diff, av);
    colors_store_be32(out + i * 4u, colors_f32_to_bits_guest((f64)r));
  }
  ctx->downcount -= 20;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_aabb_overlap(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u8* a = colors_guest_ptr(ctx, ctx->gpr[3], 24u);
  u8* b = colors_guest_ptr(ctx, ctx->gpr[4], 24u);
  if (!a || !b)
    return false;
  f32 av[6], bv[6];
  for (u32 i = 0; i < 6; ++i)
  {
    av[i] = colors_load_f32_guest(a + i * 4u);
    bv[i] = colors_load_f32_guest(b + i * 4u);
  }
  // Layout: [0..2] = mins, [3..5] = maxs (max at offsets 12,16,20).
  bool ok = true;
  ok = ok && !(av[0] > bv[3]);
  ok = ok && !(bv[0] > av[3]);
  ok = ok && !(av[1] > bv[4]);
  ok = ok && !(bv[1] > av[4]);
  ok = ok && !(av[2] > bv[5]);
  ok = ok && !(bv[2] > av[5]);
  ctx->gpr[3] = ok ? 1u : 0u;
  ctx->downcount -= 32;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_vec_addsub_psq(CPUState* ctx, bool subtract, s64 charge)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* a = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* b = colors_guest_ptr(ctx, ctx->gpr[5], 12u);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!a || !b || !out)
    return false;
  for (u32 i = 0; i < 3; ++i)
  {
    const f32 av = colors_load_f32_guest(a + i * 4u);
    const f32 bv = colors_load_f32_guest(b + i * 4u);
    const f32 r = subtract ? (f32)(av - bv) : (f32)(av + bv);
    colors_store_f32_psq_guest(out + i * 4u, r);
  }
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_vec_scale_psq(CPUState* ctx)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* in = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!in || !out)
    return false;
  const f32 scale = (f32)ctx->fpr[1];
  for (u32 i = 0; i < 3; ++i)
  {
    const f32 av = colors_load_f32_guest(in + i * 4u);
    colors_store_f32_psq_guest(out + i * 4u, (f32)(av * scale));
  }
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline f64 colors_force25_double(f64 value)
{
  u64 bits;
  memcpy(&bits, &value, sizeof(bits));
  const u64 exponent = bits & 0x7FF0000000000000ull;
  const u64 fraction = bits & 0x000FFFFFFFFFFFFFull;
  if (exponent == 0 && fraction != 0)
  {
    u64 keep = 0xFFFFFFFFF8000000ull >> (0u);
    return value; // subnormal edge case not used by these hot math paths
  }
  bits = (bits & 0xFFFFFFFFF8000000ull) + (bits & 0x8000000ull);
  return dolrecomp_f64_from_bits(bits);
}


static inline bool colors_sdk_vec_dist_sq3(CPUState* ctx)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* a = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  u8* b = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  if (!a || !b)
    return false;
  const f32 ax = colors_load_f32_guest(a + 0u);
  const f32 ay = colors_load_f32_guest(a + 4u);
  const f32 az = colors_load_f32_guest(a + 8u);
  const f32 bx = colors_load_f32_guest(b + 0u);
  const f32 by = colors_load_f32_guest(b + 4u);
  const f32 bz = colors_load_f32_guest(b + 8u);
  const f32 dx = (f32)(ax - bx);
  const f32 dy = (f32)(ay - by);
  const f32 dz = (f32)(az - bz);
  const f32 dy2 = (f32)(dy * dy);
  const f32 dz2 = (f32)(dz * dz);
  const f32 m = fmaf(dx, dx, dy2);
  const f32 result = (f32)(m + dz2);
  ctx->fpr[1] = (f64)result;
  ctx->ps1[1] = (f64)dz2;
  ctx->downcount -= 16;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_sqrt3_approx(CPUState* ctx)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* v = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!v)
    return false;
  const f32 x = colors_load_f32_guest(v + 0u);
  const f32 y = colors_load_f32_guest(v + 4u);
  const f32 z = colors_load_f32_guest(v + 8u);
  const f32 x2 = (f32)(x * x);
  const f32 y2 = (f32)(y * y);
  const f32 m = fmaf(z, z, x2);
  const f32 len2 = (f32)(m + y2);
  if (len2 == 0.0f)
  {
    ctx->fpr[1] = (f64)len2;
    ctx->ps1[1] = (f64)y2;
  }
  else
  {
    const f64 yf = ppc_approx_rsqrt((f64)len2);
    const f64 yf25 = colors_force25_double(yf);
    const f32 f2 = (f32)(yf * yf25);
    const f32 f0 = (f32)(yf * 0.5);
    const f32 t = (f32)fma((f64)f2, (f64)len2, -3.0);
    const f32 f2b = -t;
    const f32 f0b = (f32)(f2b * f0);
    const f32 result = (f32)(len2 * f0b);
    ctx->fpr[1] = (f64)result;
    ctx->ps1[1] = (f64)result;
  }
  ctx->downcount -= 26;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_normalize3(CPUState* ctx, bool return_length, s64 charge)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* in = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* out = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  if (!in || !out)
    return false;
  const f32 x = colors_load_f32_guest(in + 0u);
  const f32 y = colors_load_f32_guest(in + 4u);
  const f32 z = colors_load_f32_guest(in + 8u);
  const f32 x2 = (f32)(x * x);
  const f32 y2 = (f32)(y * y);
  const f32 m = fmaf(z, z, x2);
  const f32 len2 = (f32)(m + y2);
  if (len2 == 0.0f && !return_length)
  {
    colors_store_f32_psq_guest(out + 0u, x);
    colors_store_f32_psq_guest(out + 4u, y);
    colors_store_f32_psq_guest(out + 8u, z);
    ctx->gpr[3] = 0u;
    ctx->downcount -= charge;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  const f64 yf = ppc_approx_rsqrt((f64)len2);
  const f64 yf25 = colors_force25_double(yf);
  const f32 f6 = (f32)(yf * yf25);
  const f32 f0 = (f32)(yf * 0.5);
  const f32 t = (f32)fma((f64)f6, (f64)len2, -3.0);
  const f32 f6b = -t;
  const f32 scale = (f32)(f6b * f0);
  colors_store_f32_psq_guest(out + 0u, (f32)(x * scale));
  colors_store_f32_psq_guest(out + 4u, (f32)(y * scale));
  colors_store_f32_psq_guest(out + 8u, (f32)(z * scale));
  if (return_length)
  {
    const f32 len = (f32)sqrt((f64)len2);
    ctx->fpr[1] = (f64)len;
    ctx->ps1[1] = (f64)len;
  }
  else
  {
    ctx->gpr[3] = 1u;
  }
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline f32 colors_rsqrt_refine_value(f64 x)
{
  const f64 y = ppc_approx_rsqrt(x);
  const f64 y25 = colors_force25_double(y);
  const f32 y2 = (f32)(y * y25);
  const f32 half_y = (f32)(y * 0.5);
  const f32 t = (f32)fma((f64)y2, colors_force25_double(x), -3.0);
  const f32 f4 = -t;
  return (f32)(f4 * half_y);
}

static inline bool colors_sdk_rsqrt_refine(CPUState* ctx)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  const f64 x = ctx->fpr[1];
  const f32 result = colors_rsqrt_refine_value(x);
  ctx->fpr[0] = (f64)result;
  ctx->ps1[0] = (f64)result;
  ctx->fpr[1] = (f64)result;
  ctx->downcount -= 30;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_identity_mat3x4(CPUState* ctx)
{
  u8* dst = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  if (!dst)
    return false;
  static const u8 matrix[48] = {
    0x3F,0x80,0x00,0x00, 0,0,0,0, 0,0,0,0, 0,0,0,0,
    0,0,0,0, 0x3F,0x80,0x00,0x00, 0,0,0,0, 0,0,0,0,
    0,0,0,0, 0,0,0,0, 0x3F,0x80,0x00,0x00, 0,0,0,0,
  };
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(ctx, dst, 48u);
  memcpy(dst, matrix, 48u);
  ctx->downcount -= 18;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_psq_pack_copy(CPUState* ctx)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* s = colors_guest_ptr(ctx, ctx->gpr[4], 44u);
  u8* d = colors_guest_ptr(ctx, ctx->gpr[3], 36u);
  if (!s || !d)
    return false;
  static const struct { u8 s_off, d_off, count; } map[6] = {
    {0, 0, 2}, {8, 8, 1}, {16, 12, 2}, {24, 20, 1}, {32, 24, 2}, {40, 32, 1}
  };
  u32 tmp[9];
  u32 n = 0;
  for (u32 i = 0; i < 6; ++i)
    for (u32 j = 0; j < map[i].count; ++j)
      tmp[n++] = colors_psq_roundtrip_bits(colors_load_be32(s + map[i].s_off + j * 4u));
  n = 0;
  for (u32 i = 0; i < 6; ++i)
    for (u32 j = 0; j < map[i].count; ++j)
      colors_store_be32(d + map[i].d_off + j * 4u, tmp[n++]);
  ctx->downcount -= 20;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_psq_copy64(CPUState* ctx)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* s = colors_guest_ptr(ctx, ctx->gpr[4], 64u);
  u8* d = colors_guest_ptr(ctx, ctx->gpr[3], 64u);
  if (!s || !d)
    return false;
  u32 tmp[16];
  for (u32 i = 0; i < 16; ++i)
    tmp[i] = colors_psq_roundtrip_bits(colors_load_be32(s + i * 4u));
  for (u32 i = 0; i < 16; ++i)
    colors_store_be32(d + i * 4u, tmp[i]);
  ctx->downcount -= 24;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_index3_ptrs(CPUState* ctx)
{
  u32 arr = 0, data = 0;
  const u32 idx = ctx->gpr[5];
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + 16u, &arr) ||
      !colors_guest_read_u32(ctx, ctx->gpr[3] + 20u, &data))
    return false;
  u32 ids[3];
  for (u32 i = 0; i < 3; ++i)
    if (!colors_guest_read_u32(ctx, arr + idx * 12u + i * 4u, &ids[i]))
      return false;
  for (u32 i = 0; i < 3; ++i)
    if (!colors_guest_write_u32(ctx, ctx->gpr[4] + i * 4u, data + ids[i] * 12u))
      return false;
  ctx->downcount -= 22;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_mtx_mul_pairwise(CPUState* ctx)
{
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* a8 = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  u8* b8 = colors_guest_ptr(ctx, ctx->gpr[4], 48u);
  u8* o8 = colors_guest_ptr(ctx, ctx->gpr[5], 48u);
  if (!a8 || !b8 || !o8)
    return false;
  f32 a[12], b[12];
  for (u32 i = 0; i < 12; ++i)
  {
    a[i] = colors_load_f32_guest(a8 + i * 4u);
    b[i] = colors_load_f32_guest(b8 + i * 4u);
  }
  const f32 a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], a4 = a[4], a5 = a[5];
  const f32 a6 = a[6], a7 = a[7], a8v = a[8], a9 = a[9], a10 = a[10], a11 = a[11];
  const f32 b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4], b5 = b[5];
  const f32 b6 = b[6], b7 = b[7], b8v = b[8], b9 = b[9], b10 = b[10], b11 = b[11];
  f32 f12_0 = fmaf(b4, a1, (f32)(b0 * a0));
  f32 f12_1 = fmaf(b5, a1, (f32)(b1 * a0));
  f32 f13_0 = fmaf(b6, a1, (f32)(b2 * a0));
  f32 f13_1 = fmaf(b7, a1, (f32)(b3 * a0));
  f12_0 = fmaf(b8v, a2, f12_0);
  f12_1 = fmaf(b9, a2, f12_1);
  f13_0 = fmaf(b10, a2, f13_0);
  f13_1 = fmaf(b11, a2, f13_1);
  f13_1 = (f32)(a3 + f13_1);
  f32 f14_0 = fmaf(b4, a5, (f32)(b0 * a4));
  f32 f14_1 = fmaf(b5, a5, (f32)(b1 * a4));
  f32 f15_0 = fmaf(b6, a5, (f32)(b2 * a4));
  f32 f15_1 = fmaf(b7, a5, (f32)(b3 * a4));
  f14_0 = fmaf(b8v, a6, f14_0);
  f14_1 = fmaf(b9, a6, f14_1);
  f15_0 = fmaf(b10, a6, f15_0);
  f15_1 = fmaf(b11, a6, f15_1);
  f15_1 = (f32)(a7 + f15_1);
  f32 f2_0 = fmaf(b4, a9, (f32)(b0 * a8v));
  f32 f2_1 = fmaf(b5, a9, (f32)(b1 * a8v));
  f2_0 = fmaf(b8v, a10, f2_0);
  f2_1 = fmaf(b9, a10, f2_1);
  f32 f0_0 = fmaf(b6, a9, (f32)(b2 * a8v));
  f32 f0_1 = fmaf(b7, a9, (f32)(b3 * a8v));
  f0_0 = fmaf(b10, a10, f0_0);
  f0_1 = fmaf(b11, a10, f0_1);
  f0_1 = (f32)(a11 + f0_1);
  const f32 outv[12] = {f12_0, f12_1, f13_0, f13_1, f14_0, f14_1,
                        f15_0, f15_1, f2_0, f2_1, f0_0, f0_1};
  for (u32 i = 0; i < 12; ++i)
    colors_store_f32_psq_guest(o8 + i * 4u, outv[i]);
  ctx->downcount -= 40;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_load_int(CPUState* ctx, u8 src_reg, u8 dst_reg, s32 off,
                                             u8 size, bool sign_ext, s64 charge)
{
  const u32 ea = ctx->gpr[src_reg] + (u32)off;
  u32 value = 0;
  bool ok = false;
  if (size == 4u)
    ok = colors_guest_read_u32(ctx, ea, &value);
  else if (size == 2u)
  {
    u16 v = 0;
    ok = colors_guest_read_u16(ctx, ea, &v);
    value = sign_ext ? (u32)(s32)(s16)v : (u32)v;
  }
  else
  {
    u8 v = 0;
    ok = colors_guest_read_u8(ctx, ea, &v);
    value = sign_ext ? (u32)(s32)(s8)v : (u32)v;
  }
  if (!ok)
    return false;
  ctx->gpr[dst_reg] = value;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_load_u16(CPUState* ctx, u8 src_reg, u8 dst_reg, s32 off,
                                           bool sign_ext, s64 charge)
{
  return colors_sdk_pat_load_int(ctx, src_reg, dst_reg, off, 2u, sign_ext, charge);
}

static inline bool colors_sdk_pat_load_u8(CPUState* ctx, u8 src_reg, u8 dst_reg, s32 off,
                                          bool sign_ext, s64 charge)
{
  return colors_sdk_pat_load_int(ctx, src_reg, dst_reg, off, 1u, sign_ext, charge);
}

static inline bool colors_sdk_pat_load_u32(CPUState* ctx, u8 src_reg, u8 dst_reg, s32 off,
                                           s64 charge)
{
  return colors_sdk_pat_load_int(ctx, src_reg, dst_reg, off, 4u, false, charge);
}

static inline bool colors_sdk_pat_load_f32(CPUState* ctx, u8 src_reg, u8 dst_fpr, s32 off,
                                           s64 charge)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u32 bits = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[src_reg] + (u32)off, &bits))
    return false;
  const f64 value = colors_f32_to_f64_guest(bits);
  ctx->fpr[dst_fpr] = value;
  ctx->ps1[dst_fpr] = value;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_store_u32(CPUState* ctx, u8 base_reg, u8 val_reg, s32 off,
                                            s64 charge)
{
  if (!colors_guest_write_u32(ctx, ctx->gpr[base_reg] + (u32)off, ctx->gpr[val_reg]))
    return false;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_store_u8(CPUState* ctx, u8 base_reg, u8 val_reg, s32 off,
                                           s64 charge)
{
  u8* p = colors_guest_ptr(ctx, ctx->gpr[base_reg] + (u32)off, 1u);
  if (!p)
    return false;
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(ctx, p, 1u);
  *p = (u8)ctx->gpr[val_reg];
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_store_u16(CPUState* ctx, u8 base_reg, u8 val_reg, s32 off,
                                            s64 charge)
{
  u8* p = colors_guest_ptr(ctx, ctx->gpr[base_reg] + (u32)off, 2u);
  if (!p)
    return false;
  const u16 v = (u16)ctx->gpr[val_reg];
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_note_ptr(ctx, p, 2u);
  p[0] = (u8)(v >> 8);
  p[1] = (u8)v;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_store_f32(CPUState* ctx, u8 base_reg, u8 src_fpr, s32 off,
                                            s64 charge)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u32 bits = colors_f32_to_bits_guest(ctx->fpr[src_fpr]);
  if (!colors_guest_write_u32(ctx, ctx->gpr[base_reg] + (u32)off, bits))
    return false;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_store3_f32(CPUState* ctx, u8 base_reg, s32 o0, s32 o1, s32 o2)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  if (!colors_guest_ptr(ctx, ctx->gpr[base_reg] + (u32)o0, 4u) ||
      !colors_guest_ptr(ctx, ctx->gpr[base_reg] + (u32)o1, 4u) ||
      !colors_guest_ptr(ctx, ctx->gpr[base_reg] + (u32)o2, 4u))
    return false;
  colors_guest_write_u32(ctx, ctx->gpr[base_reg] + (u32)o0, colors_f32_to_bits_guest(ctx->fpr[1]));
  colors_guest_write_u32(ctx, ctx->gpr[base_reg] + (u32)o1, colors_f32_to_bits_guest(ctx->fpr[2]));
  colors_guest_write_u32(ctx, ctx->gpr[base_reg] + (u32)o2, colors_f32_to_bits_guest(ctx->fpr[3]));
  ctx->downcount -= 12;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_copy3_f32(CPUState* ctx, u8 dst_reg, u8 src_reg,
                                             s32 so0, s32 so1, s32 so2,
                                             s32 do0, s32 do1, s32 do2)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  const s32 src_off[3] = {so0, so1, so2};
  const s32 dst_off[3] = {do0, do1, do2};
  u32 vals[3];
  for (u32 i = 0; i < 3; ++i)
  {
    if (!colors_guest_read_u32(ctx, ctx->gpr[src_reg] + (u32)src_off[i], &vals[i]))
      return false;
    const f64 v = colors_f32_to_f64_guest(vals[i]);
    vals[i] = colors_f32_to_bits_guest(v);
  }
  for (u32 i = 0; i < 3; ++i)
    if (!colors_guest_write_u32(ctx, ctx->gpr[dst_reg] + (u32)dst_off[i], vals[i]))
      return false;
  ctx->downcount -= 16;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_copy3_f64(CPUState* ctx, u8 dst_reg, u8 src_reg,
                                            s32 so0, s32 so1, s32 so2,
                                            s32 do0, s32 do1, s32 do2)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  const s32 src_off[3] = {so0, so1, so2};
  const s32 dst_off[3] = {do0, do1, do2};
  u64 vals[3];
  for (u32 i = 0; i < 3; ++i)
  {
    u8* s = colors_guest_ptr(ctx, ctx->gpr[src_reg] + (u32)src_off[i], 8u);
    if (!s)
      return false;
    u64 v = 0;
    for (u32 j = 0; j < 8; ++j)
      v = (v << 8) | s[j];
    vals[i] = v;
  }
  for (u32 i = 0; i < 3; ++i)
  {
    u8* d = colors_guest_ptr(ctx, ctx->gpr[dst_reg] + (u32)dst_off[i], 8u);
    if (!d)
      return false;
    if (__builtin_expect(colors_render_hle_capturing, 0))
      colors_render_hle_note_ptr(ctx, d, 8u);
    for (u32 j = 0; j < 8; ++j)
      d[j] = (u8)(vals[i] >> (56u - j * 8u));
  }
  ctx->downcount -= 18;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline u32 colors_ppc_rlwinm_mask(u32 mb, u32 me)
{
  if (mb == 0u && me == 31u)
    return 0xFFFFFFFFu;
  const u32 width = me - mb + 1u;
  return (width >= 32u ? 0xFFFFFFFFu : ((1u << width) - 1u)) << (31u - me);
}

static inline bool colors_sdk_pat_load_extract(CPUState* ctx, u8 src_reg, u8 dst_reg,
                                               s32 off, u8 sh, u8 mb, u8 me, s64 charge)
{
  u32 value = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[src_reg] + (u32)off, &value))
    return false;
  const u32 rot = (sh & 31u) ? ((value << (sh & 31u)) | (value >> (32u - (sh & 31u)))) : value;
  ctx->gpr[dst_reg] = rot & colors_ppc_rlwinm_mask(mb, me);
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_set_u32(CPUState* ctx, u8 dst_reg, u32 value, s64 charge)
{
  ctx->gpr[dst_reg] = value;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_add_imm(CPUState* ctx, u8 dst_reg, u8 src_reg, s32 imm,
                                          s64 charge)
{
  ctx->gpr[dst_reg] = ctx->gpr[src_reg] + (u32)imm;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_load_fixed_u32(CPUState* ctx, u8 dst_reg, u32 addr, s64 charge)
{
  u32 value = 0;
  if (!colors_guest_read_u32(ctx, addr, &value))
    return false;
  ctx->gpr[dst_reg] = value;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_load_fixed_f32(CPUState* ctx, u8 dst_fpr, u8 addr_reg,
                                                  u32 addr_hi, s32 off, s64 charge)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u32 bits = 0;
  if (!colors_guest_read_u32(ctx, addr_hi + (u32)off, &bits))
    return false;
  const f64 value = colors_f32_to_f64_guest(bits);
  ctx->fpr[dst_fpr] = value;
  ctx->ps1[dst_fpr] = value;
  if (addr_reg < 32u)
    ctx->gpr[addr_reg] = addr_hi;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_chain_u32(CPUState* ctx, u8 src_reg, u8 dst_reg,
                                            s32 off1, s32 off2, s64 charge)
{
  u32 p = 0, v = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[src_reg] + (u32)off1, &p) ||
      !colors_guest_read_u32(ctx, p + (u32)off2, &v))
    return false;
  ctx->gpr[dst_reg] = v;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_pat_ptr_load_f32(CPUState* ctx, u8 src_reg, s32 off1,
                                               u8 dst_fpr, s32 off2, s64 charge)
{
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  u32 p = 0, bits = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[src_reg] + (u32)off1, &p) ||
      !colors_guest_read_u32(ctx, p + (u32)off2, &bits))
    return false;
  const f64 value = colors_f32_to_f64_guest(bits);
  ctx->fpr[dst_fpr] = value;
  ctx->ps1[dst_fpr] = value;
  ctx->gpr[3] = p;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

typedef bool (*ColorsSdkHleHandler)(CPUState*);
static ColorsSdkHleHandler s_sdk_hle_handlers[65536];
static u16 s_sdk_hle_next_id;
static u16 s_sdk_hle_ids[COLORS_CHUNK_COUNT][COLORS_CHUNK_SIZE / 4u];
static bool s_sdk_hle_ready;

__attribute__((visibility("hidden"))) bool colors_hle_at_80348b90(CPUState* cpu)
{
    return colors_sdk_vec_scale(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80348c90(CPUState* cpu)
{
    return colors_sdk_cross3(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_800043c4(CPUState* cpu)
{
    return colors_sdk_memmove(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8033fe10(CPUState* cpu)
{
    return colors_sdk_os_disable_int(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8033fe30(CPUState* cpu)
{
    return colors_sdk_os_enable_int(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8033fe50(CPUState* cpu)
{
    return colors_sdk_os_restore_int(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803442b0(CPUState* cpu)
{
    return colors_sdk_timebase(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803b21c0(CPUState* cpu)
{
    return colors_sdk_fixed_flag_getter(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370354(CPUState* cpu)
{
    return colors_sdk_any_nonzero3(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80441120(CPUState* cpu)
{
    return colors_sdk_vec_scale_swapped(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80441130(CPUState* cpu)
{
    return colors_sdk_vec_addsub3(cpu, false, 10);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80439770(CPUState* cpu)
{
    return colors_sdk_vec_addsub3(cpu, true, 13);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_804209e8(CPUState* cpu)
{
    return colors_sdk_store3_fpr(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80599070(CPUState* cpu)
{
    return colors_sdk_byte_getter(cpu, 0u, false, 0u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805990c0(CPUState* cpu)
{
    return colors_sdk_byte_getter(cpu, 1u, true, 0xFFFFFFFFu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805990e0(CPUState* cpu)
{
    return colors_sdk_byte_getter(cpu, 2u, true, 0xFFFFFFFFu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8059a3f0(CPUState* cpu)
{
    return colors_sdk_table_ptr_getter(cpu, 40u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8059a410(CPUState* cpu)
{
    return colors_sdk_table_ptr_getter(cpu, 52u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8059a430(CPUState* cpu)
{
    return colors_sdk_table_ptr_getter(cpu, 56u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e9ce8(CPUState* cpu)
{
    return colors_sdk_ptr32_getter(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e3c08(CPUState* cpu)
{
    return colors_sdk_fixed_u32_getter(cpu, 0x808512D0u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80342dd0(CPUState* cpu)
{
    return colors_sdk_fixed_u32_getter(cpu, 0x800000E4u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803586e0(CPUState* cpu)
{
    return colors_sdk_indexed_table_getter(cpu, 0x807E0C60u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8036c460(CPUState* cpu)
{
    return colors_sdk_cfg_count_getter(cpu, false);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8036c480(CPUState* cpu)
{
    return colors_sdk_cfg_count_getter(cpu, true);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8036c4a0(CPUState* cpu)
{
    return colors_sdk_field_u32_getter(cpu, 20u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8036c4d0(CPUState* cpu)
{
    return colors_sdk_bit31_getter(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803dd758(CPUState* cpu)
{
    return colors_sdk_range_contains(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80178a28(CPUState* cpu)
{
    return colors_sdk_compare_scaled10(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80163e74(CPUState* cpu)
{
    return colors_sdk_copy3_f32_scatter(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803c056c(CPUState* cpu)
{
    return colors_sdk_gather3_f32(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803c05b4(CPUState* cpu)
{
    return colors_sdk_scatter3_f32(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803bf698(CPUState* cpu)
{
    return colors_sdk_lerp3_f32(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803c1140(CPUState* cpu)
{
    return colors_sdk_aabb_overlap(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8044ceb0(CPUState* cpu)
{
    return colors_sdk_vec_addsub3(cpu, false, 20);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80030948(CPUState* cpu)
{
    return colors_sdk_vec_addsub_psq(cpu, false, 12);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8002b85c(CPUState* cpu)
{
    return colors_sdk_vec_addsub_psq(cpu, true, 12);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80088bc4(CPUState* cpu)
{
    return colors_sdk_vec_scale_psq(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80348db0(CPUState* cpu)
{
    return colors_sdk_vec_dist_sq3(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80348c20(CPUState* cpu)
{
    return colors_sdk_sqrt3_approx(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8057fae0(CPUState* cpu)
{
    return colors_sdk_normalize3(cpu, false, 28);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803c0508(CPUState* cpu)
{
    return colors_sdk_normalize3(cpu, true, 40);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805c0020(CPUState* cpu)
{
    return colors_sdk_rsqrt_refine(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80347b60(CPUState* cpu)
{
    return colors_sdk_identity_mat3x4(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805c01e0(CPUState* cpu)
{
    return colors_sdk_psq_pack_copy(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805c0590(CPUState* cpu)
{
    return colors_sdk_psq_copy64(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80454274(CPUState* cpu)
{
    return colors_sdk_index3_ptrs(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_800819c4(CPUState* cpu)
{
    return colors_sdk_zero_two_words(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805b1910(CPUState* cpu)
{
    return colors_sdk_store_word_arg(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8008998c(CPUState* cpu)
{
    return colors_sdk_float_getter_ptr8(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80347bd0(CPUState* cpu)
{
    return colors_sdk_mtx_mul_pairwise(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80017118(CPUState* cpu)
{
    if (!(cpu->hid2 & PPC_HID2_LSQE) || !(cpu->msr & PPC_MSR_FP))
      return false;
    return colors_sdk_psq_copy(cpu, cpu->gpr[3], cpu->gpr[4], 3u, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_800165bc(CPUState* cpu)
{
    if (!(cpu->hid2 & PPC_HID2_LSQE) || !(cpu->msr & PPC_MSR_FP))
      return false;
    return colors_sdk_psq_copy(cpu, cpu->gpr[3], cpu->gpr[4], 3u, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_800165b4(CPUState* cpu)
{
  {
    if (!(cpu->hid2 & PPC_HID2_LSQE) || !(cpu->msr & PPC_MSR_FP))
      return false;
    const u32 dst = cpu->gpr[3] + 68u;
    if (!colors_sdk_psq_copy(cpu, dst, cpu->gpr[4], 3u, 8))
      return false;
    cpu->gpr[3] = dst;
    return true;
  }
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8041391c(CPUState* cpu)
{
  {
    if (!(cpu->hid2 & PPC_HID2_LSQE) || !(cpu->msr & PPC_MSR_FP))
      return false;
    u8* d = colors_guest_ptr(cpu, cpu->gpr[3], 12u);
    u8* s = colors_guest_ptr(cpu, cpu->gpr[4], 12u);
    if (!d || !s)
      return false;
    // Copy through the same float bit roundtrip as lfs/stfs so denormal/NaN
    // handling stays consistent with the recompiled code.
    const f64 f2 = colors_f32_to_f64_guest(colors_load_be32(s + 0));
    const f64 f1 = colors_f32_to_f64_guest(colors_load_be32(s + 4));
    const f64 f0 = colors_f32_to_f64_guest(colors_load_be32(s + 8));
    colors_store_be32(d + 0, colors_f32_to_bits_guest(f2));
    colors_store_be32(d + 4, colors_f32_to_bits_guest(f1));
    colors_store_be32(d + 8, colors_f32_to_bits_guest(f0));
    cpu->fpr[2] = cpu->ps1[2] = f2;
    cpu->fpr[1] = cpu->ps1[1] = f1;
    cpu->fpr[0] = cpu->ps1[0] = f0;
    cpu->downcount -= 14;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80347b90(CPUState* cpu)
{
  {
    if (!(cpu->hid2 & PPC_HID2_LSQE) || !(cpu->msr & PPC_MSR_FP))
      return false;
    return colors_sdk_psq_copy(cpu, cpu->gpr[4], cpu->gpr[3], 12u, 16);
  }
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80025e5c(CPUState* cpu)
{
  {
    if (!(cpu->msr & PPC_MSR_FP))
      return false;
    const u32 dst = cpu->gpr[3];
    if (!colors_guest_ptr(cpu, dst, 12u))
      return false;
    colors_guest_write_u32(cpu, dst + 0u, colors_f32_to_bits_guest(cpu->fpr[1]));
    colors_guest_write_u32(cpu, dst + 4u, colors_f32_to_bits_guest(cpu->fpr[2]));
    colors_guest_write_u32(cpu, dst + 8u, colors_f32_to_bits_guest(cpu->fpr[3]));
    cpu->downcount -= 12;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80598c70(CPUState* cpu)
{
    return colors_sdk_bit_test(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80598da0(CPUState* cpu)
{
    return colors_sdk_elem_ptr(cpu, 12u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80598c10(CPUState* cpu)
{
    return colors_sdk_elem_ptr(cpu, 32u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80596b90(CPUState* cpu)
{
    return colors_sdk_table_lookup(cpu, 20u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80597190(CPUState* cpu)
{
    return colors_sdk_table_lookup(cpu, 48u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80597290(CPUState* cpu)
{
    return colors_sdk_table_lookup(cpu, 56u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805c1540(CPUState* cpu)
{
    return colors_sdk_getter(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80599100(CPUState* cpu)
{
    return colors_sdk_slot_getter(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8033b0a0(CPUState* cpu)
{
    return colors_sdk_cache_range(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8033b190(CPUState* cpu)
{
    return colors_sdk_dcbz_zero(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80348840(CPUState* cpu)
{
    return colors_sdk_mtx_mul_point(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80348c00(CPUState* cpu)
{
    return colors_sdk_length_sq3(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80348c70(CPUState* cpu)
{
    return colors_sdk_dot3(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80387488(CPUState* cpu)
{
    cpu->fpr[1] = acos(cpu->fpr[1]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8038748c(CPUState* cpu)
{
    cpu->fpr[1] = asin(cpu->fpr[1]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80387490(CPUState* cpu)
{
    cpu->fpr[1] = atan2(cpu->fpr[1], cpu->fpr[2]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80387494(CPUState* cpu)
{
    cpu->fpr[1] = exp(cpu->fpr[1]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80387498(CPUState* cpu)
{
    cpu->fpr[1] = fmod(cpu->fpr[1], cpu->fpr[2]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803874a0(CPUState* cpu)
{
    cpu->fpr[1] = log(cpu->fpr[1]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803874a4(CPUState* cpu)
{
    cpu->fpr[1] = log10(cpu->fpr[1]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803874a8(CPUState* cpu)
{
    cpu->fpr[1] = pow(cpu->fpr[1], cpu->fpr[2]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803874ac(CPUState* cpu)
{
    cpu->fpr[1] = sqrt(cpu->fpr[1]);
    cpu->downcount -= 128;
    cpu->pc = cpu->lr & ~3u;
    return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370528(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370528u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037052c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037052cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370530(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370530u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370534(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370534u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370538(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370538u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037053c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037053cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370540(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370540u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370544(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370544u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370548(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370548u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037054c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037054cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370550(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370550u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370554(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370554u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370558(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370558u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037055c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037055cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370560(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370560u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370564(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370564u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370568(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370568u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037056c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037056cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370570(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370570u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370574(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370574u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370578(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370578u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037057c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037057cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370580(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370580u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370584(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370584u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370588(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370588u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037058c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037058cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370590(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370590u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370594(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370594u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80370598(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x80370598u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8037059c(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x8037059cu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705a0(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705a0u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705a4(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705a4u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705a8(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705a8u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705ac(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705acu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705b0(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705b0u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705b4(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705b4u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705b8(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705b8u);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803705bc(CPUState* cpu)
{
  return colors_sdk_gpr_helpers(cpu, 0x803705bcu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80063f58(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f64(cpu, 3u, 4u, 0, 8, 16, 0, 8, 16);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80570370(CPUState* cpu)
{
  return colors_sdk_pat_set_u32(cpu, 3u, 0x8082736Cu, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8033b9b0(CPUState* cpu)
{
  return colors_sdk_pat_load_fixed_u32(cpu, 3u, 0x800000D4u, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80027d50(CPUState* cpu)
{
  return colors_sdk_vec_scale_psq(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8036b8f0(CPUState* cpu)
{
  return colors_sdk_pat_store3_f32(cpu, 3u, 40, 44, 48);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8043bc30(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f32(cpu, 3u, 4u, 0, 4, 8, 0, 4, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_806e5530(CPUState* cpu)
{
  return colors_sdk_pat_set_u32(cpu, 3u, 0x00000002u, 4);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e3b70(CPUState* cpu)
{
  return colors_sdk_pat_load_fixed_f32(cpu, 1u, 3u, 0x807B0000u, -18144, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e3b7c(CPUState* cpu)
{
  return colors_sdk_pat_load_fixed_f32(cpu, 1u, 3u, 0x807B0000u, -18140, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e3788(CPUState* cpu)
{
  return colors_sdk_pat_load_extract(cpu, 3u, 3u, 56, 24u, 30u, 31u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e3794(CPUState* cpu)
{
  return colors_sdk_pat_load_extract(cpu, 3u, 3u, 56, 20u, 30u, 31u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e37b8(CPUState* cpu)
{
  return colors_sdk_pat_load_extract(cpu, 3u, 3u, 56, 16u, 30u, 31u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_800216b8(CPUState* cpu)
{
  return colors_sdk_pat_store3_f32(cpu, 3u, 0, 4, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e37c4(CPUState* cpu)
{
  return colors_sdk_pat_load_extract(cpu, 3u, 3u, 56, 14u, 30u, 31u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805e377c(CPUState* cpu)
{
  return colors_sdk_pat_load_extract(cpu, 3u, 3u, 56, 0u, 24u, 31u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8008da8c(CPUState* cpu)
{
  return colors_sdk_pat_load_extract(cpu, 3u, 3u, 16, 0u, 16u, 31u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80108910(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f32(cpu, 3u, 4u, 0, 4, 8, 0, 4, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8057e4c0(CPUState* cpu)
{
  return colors_sdk_pat_set_u32(cpu, 3u, 0x80833408u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80033a44(CPUState* cpu)
{
  return colors_sdk_pat_chain_u32(cpu, 3u, 3u, 40, 140, 10);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8008d914(CPUState* cpu)
{
  return colors_sdk_pat_load_u32(cpu, 3u, 3u, 28, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_803f2418(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f32(cpu, 3u, 4u, 0, 4, 8, 0, 4, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8036c450(CPUState* cpu)
{
  return colors_sdk_pat_load_extract(cpu, 3u, 3u, 12, 5u, 3u, 26u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80344170(CPUState* cpu)
{
  return colors_sdk_pat_load_u32(cpu, 3u, 3u, 724, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_801f4c78(CPUState* cpu)
{
  return colors_sdk_pat_load_f32(cpu, 3u, 1u, 0, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_800216c8(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f32(cpu, 3u, 4u, 0, 4, 8, 0, 4, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8033a6d0(CPUState* cpu)
{
  return colors_sdk_pat_load_u32(cpu, 3u, 3u, 40, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80188fec(CPUState* cpu)
{
  return colors_sdk_pat_set_u32(cpu, 3u, 0x00000000u, 4);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8002148c(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f32(cpu, 3u, 4u, 0, 4, 8, 0, 4, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_80060180(CPUState* cpu)
{
  return colors_sdk_pat_set_u32(cpu, 3u, 0x807D5978u, 6);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_8002e2e4(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f32(cpu, 3u, 4u, 0, 4, 8, 0, 4, 8);
}

__attribute__((visibility("hidden"))) bool colors_hle_at_805d45b8(CPUState* cpu)
{
  return colors_sdk_pat_copy3_f64(cpu, 3u, 4u, 0, 8, 16, 0, 8, 16);
}

static u8 s_gx_stage[8192];
static u32 s_gx_stage_len;

static __attribute__((noinline)) void colors_hle_gx_flush_slow(CPUState* cpu)
{
  const u32 len = s_gx_stage_len;
  s_gx_stage_len = 0;
  if (colors_runtime_gx_write_bytes)
  {
    colors_runtime_gx_write_bytes(cpu, s_gx_stage, len);
  }
  else
  {
    for (u32 i = 0; i < len; ++i)
      g_saved_hooks.external_write(cpu, 0xCC008000u, s_gx_stage[i], 1u);
  }
}

static inline __attribute__((always_inline)) void colors_hle_gx_flush(CPUState* cpu)
{
  if (__builtin_expect(s_gx_stage_len != 0u, 0))
    colors_hle_gx_flush_slow(cpu);
}

static __attribute__((noinline)) void colors_hle_gx_stage_slow(CPUState* cpu, const u8* data, u32 len)
{
  while (len != 0)
  {
    if (s_gx_stage_len >= sizeof(s_gx_stage))
      colors_hle_gx_flush_slow(cpu);
    u32 space = (u32)(sizeof(s_gx_stage) - s_gx_stage_len);
    u32 take = len < space ? len : space;
    memcpy(s_gx_stage + s_gx_stage_len, data, take);
    s_gx_stage_len += take;
    data += take;
    len -= take;
  }
}

static inline __attribute__((always_inline)) void colors_hle_gx_stage_bytes(
    CPUState* cpu, const u8* data, u32 len)
{
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_gx_capture_bytes(data, len);
  if (__builtin_expect(s_gx_stage_len + len <= sizeof(s_gx_stage), 1))
  {
    memcpy(s_gx_stage + s_gx_stage_len, data, len);
    s_gx_stage_len += len;
    return;
  }
  colors_hle_gx_stage_slow(cpu, data, len);
}

static inline __attribute__((always_inline)) void colors_hle_gx_stage8(CPUState* cpu, u8 value)
{
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_gx_capture_value((u32)value, 1u);
  if (__builtin_expect(s_gx_stage_len >= sizeof(s_gx_stage), 0))
    colors_hle_gx_flush_slow(cpu);
  s_gx_stage[s_gx_stage_len++] = value;
}

static inline __attribute__((always_inline)) void colors_hle_gx_stage16(CPUState* cpu, u16 value)
{
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_gx_capture_value((u32)value, 2u);
  if (__builtin_expect(s_gx_stage_len + 2u > sizeof(s_gx_stage), 0))
  {
    u8 b[2] = {(u8)(value >> 8), (u8)value};
    colors_hle_gx_stage_slow(cpu, b, 2u);
    return;
  }
  const u32 n = s_gx_stage_len;
  write_be16(s_gx_stage + n, value);
  s_gx_stage_len = n + 2u;
}

static inline __attribute__((always_inline)) void colors_hle_gx_stage32(CPUState* cpu, u32 value)
{
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_gx_capture_value(value, 4u);
  if (__builtin_expect(s_gx_stage_len + 4u > sizeof(s_gx_stage), 0))
  {
    u8 b[4] = {(u8)(value >> 24), (u8)(value >> 16), (u8)(value >> 8), (u8)value};
    colors_hle_gx_stage_slow(cpu, b, 4u);
    return;
  }
  const u32 n = s_gx_stage_len;
  write_be32(s_gx_stage + n, value);
  s_gx_stage_len = n + 4u;
}

void colors_render_hle_emit_gx(CPUState* cpu, const u8* data, u32 len)
{
  colors_hle_gx_stage_bytes(cpu, data, len);
}

static inline void colors_hle_lin_write8(CPUState* ctx, u32 ea, u8 value)
{
  if (g_batch_gx && (ea & 0xFFFFF000u) == 0xCC008000u)
  {
    colors_hle_gx_stage8(ctx, value);
    return;
  }
  mem_write8(ctx, ea, value);
}

static inline void colors_hle_lin_write16(CPUState* ctx, u32 ea, u16 value)
{
  if (g_batch_gx && (ea & 0xFFFFF000u) == 0xCC008000u)
  {
    colors_hle_gx_stage16(ctx, value);
    return;
  }
  mem_write16(ctx, ea, value);
}

static inline void colors_hle_lin_write32(CPUState* ctx, u32 ea, u32 value)
{
  if (g_batch_gx && (ea & 0xFFFFF000u) == 0xCC008000u)
  {
    colors_hle_gx_stage32(ctx, value);
    return;
  }
  mem_write32(ctx, ea, value);
}

static inline void colors_hle_lin_write64(CPUState* ctx, u32 ea, u64 value)
{
  if (g_batch_gx && (ea & 0xFFFFF000u) == 0xCC008000u)
  {
    colors_hle_gx_stage32(ctx, (u32)(value >> 32));
    colors_hle_gx_stage32(ctx, (u32)value);
    return;
  }
  mem_write64(ctx, ea, value);
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_mtx_vec2(CPUState* csvr)
{
  CPUState* ctx = csvr;
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* m8 = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  u8* v8 = colors_guest_ptr(ctx, ctx->gpr[4], 12u);
  u8* o8 = colors_guest_ptr(ctx, ctx->gpr[5], 12u);
  if (!m8 || !v8 || !o8)
    return false;
  const f32 x = colors_load_f32_guest(v8 + 0u);
  const f32 y = colors_load_f32_guest(v8 + 4u);
  const f32 z = colors_load_f32_guest(v8 + 8u);
  for (u32 row = 0; row < 3u; ++row)
  {
    const u8* r = m8 + row * 16u;
    const f32 m0 = colors_load_f32_guest(r + 0u);
    const f32 m1 = colors_load_f32_guest(r + 4u);
    const f32 m2 = colors_load_f32_guest(r + 8u);
    const f32 p0 = (f32)(m0 * x);
    const f32 p1 = (f32)(m1 * y);
    const f32 sum = (f32)(p0 + p1);
    const f32 out = fmaf(m2, z, sum);
    colors_store_f32_psq_guest(o8 + row * 4u, out);
  }
  ctx->downcount -= 32;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_mtx_scale_cols(CPUState* csvr)
{
  CPUState* ctx = csvr;
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  u8* m8 = colors_guest_ptr(ctx, ctx->gpr[4], 48u);
  u8* s8 = colors_guest_ptr(ctx, ctx->gpr[5], 12u);
  u8* o8 = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  if (!m8 || !s8 || !o8)
    return false;
  const f32 sx = colors_load_f32_guest(s8 + 0u);
  const f32 sy = colors_load_f32_guest(s8 + 4u);
  const f32 sz = colors_load_f32_guest(s8 + 8u);
  for (u32 row = 0; row < 3u; ++row)
  {
    const u8* r = m8 + row * 16u;
    u8* d = o8 + row * 16u;
    const f32 m0 = colors_load_f32_guest(r + 0u);
    const f32 m1 = colors_load_f32_guest(r + 4u);
    const f32 m2 = colors_load_f32_guest(r + 8u);
    const f32 m3 = colors_load_f32_guest(r + 12u);
    colors_store_f32_psq_guest(d + 0u, (f32)(m0 * sx));
    colors_store_f32_psq_guest(d + 4u, (f32)(m1 * sy));
    colors_store_f32_psq_guest(d + 8u, (f32)(m2 * sz));
    colors_store_f32_psq_guest(d + 12u, m3);
  }
  ctx->downcount -= 34;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_lookup_marker(CPUState* ctx)
{
  u16 idx = 0;
  if (!colors_guest_read_u16(ctx, ctx->gpr[3] + 66u, &idx))
    return false;
  u8* head = colors_guest_ptr(ctx, ctx->gpr[4] + idx, 4u);
  if (!head)
    return false;
  u32 p = colors_load_be32(head);
  for (u32 guard = 0; guard < 256u; ++guard)
  {
    if (p == 0)
      break;
    u8* node = colors_guest_ptr(ctx, p, (u32)idx + 16u <= 4096u ? (u32)idx + 16u : 16u);
    if (!node)
      return false;
    if (colors_load_be32(node + 12u) == 1u)
      break;
    u8* next = colors_guest_ptr(ctx, p + idx, 4u);
    if (!next)
      return false;
    p = colors_load_be32(next);
  }
  ctx->gpr[3] = p;
  ctx->downcount -= 16;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_sdk_gx_fast_stream_ok(CPUState* ctx, u32* gx_out)
{
  if (!g_batch_gx || !(ctx->msr & PPC_MSR_FP) || !(ctx->hid2 & PPC_HID2_LSQE))
    return false;
  const u8* slot = colors_guest_ptr(ctx, ctx->gpr[2] - 888u, 4u);
  if (__builtin_expect(!slot, 0))
    return false;
  const u32 gx = colors_load_be32(slot);
  if (__builtin_expect(gx == 0u, 0))
    return false;
  const u8* base = colors_guest_ptr(ctx, gx, 1536u);
  if (__builtin_expect(base != NULL, 1))
  {
    if (colors_load_be32(base + 1532u) != 0u || colors_load_be32(base) == 0u)
      return false;
  }
  else
  {
    u32 dirty = 0, flag0 = 0;
    if (!colors_guest_read_u32(ctx, gx + 1532u, &dirty) ||
        !colors_guest_read_u32(ctx, gx, &flag0) ||
        dirty != 0u || flag0 == 0u)
      return false;
  }
  *gx_out = gx;
  return true;
}

__attribute__((visibility("hidden"))) u8* colors_hle_guest_ptr(
    CPUState* cpu, u32 addr, u32 len)
{
  return colors_guest_ptr(cpu, addr, len);
}

__attribute__((visibility("hidden"))) bool colors_hle_gx_stream_ok(
    CPUState* cpu, u32* gx_out)
{
  return colors_sdk_gx_fast_stream_ok(cpu, gx_out);
}

__attribute__((visibility("hidden"))) void colors_hle_stage_gx_bytes(
    CPUState* cpu, const u8* data, u32 len)
{
  colors_hle_gx_stage_bytes(cpu, data, len);
}

__attribute__((visibility("hidden"))) u32 colors_hle_fpr_f32_bits(
    CPUState* cpu, u8 reg)
{
  return colors_f32_to_bits_guest(cpu->fpr[reg]);
}

__attribute__((visibility("hidden"))) bool colors_hle_screen_size(
    u32* width, u32* height)
{
  if (!width || !height)
    return false;
  if (!colors_runtime_screen_size)
    return false;
  unsigned int w = 0, h = 0;
  if (!colors_runtime_screen_size(&w, &h) || w == 0u || h == 0u)
    return false;
  *width = (u32)w;
  *height = (u32)h;
  return true;
}

static inline void colors_hle_mtx_point_local(const u8* m, const u8* v, f32 out[3])
{
  const f32 x = colors_load_f32_guest(v + 0u);
  const f32 y = colors_load_f32_guest(v + 4u);
  const f32 z = colors_load_f32_guest(v + 8u);
  for (u32 row = 0; row < 3u; ++row)
  {
    const u8* r = m + row * 16u;
    const f32 m0 = colors_load_f32_guest(r + 0u);
    const f32 m1 = colors_load_f32_guest(r + 4u);
    const f32 m2 = colors_load_f32_guest(r + 8u);
    const f32 m3 = colors_load_f32_guest(r + 12u);
    const f32 p0 = (f32)(m0 * x);
    const f32 p1 = (f32)(m1 * y);
    const f32 l0 = fmaf(m2, z, p0);
    const f32 l1 = (f32)(m3 + p1);
    out[row] = (f32)(l0 + l1);
  }
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_gx_setup_stream(CPUState* csvr)
{
  CPUState* ctx = csvr;
  u32 gx = 0;
  if (!colors_sdk_gx_fast_stream_ok(ctx, &gx))
    return false;
  colors_hle_gx_stage8(ctx, (u8)(ctx->gpr[3] | ctx->gpr[4]));
  colors_hle_gx_stage16(ctx, (u16)ctx->gpr[5]);
  ctx->downcount -= 10;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_transform4_gx(CPUState* csvr)
{
  CPUState* ctx = csvr;
  u32 gx = 0;
  if (!colors_sdk_gx_fast_stream_ok(ctx, &gx))
    return false;
  const u8* m = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  const u8* pts = colors_guest_ptr(ctx, ctx->gpr[4], 48u);
  if (!m || !pts)
    return false;
  // Emulate the vertex-stream setup call GX setup(r3=128,r4=0,r5=4) plus
  // the four transformed positions in one contiguous FIFO staging copy.
  u8 stream[55];
  stream[0] = 0x80u;
  stream[1] = 0u;
  stream[2] = 4u;
  u32 pos = 3u;
  const bool write_indices = (ctx->gpr[5] & 1u) != 0u;
  for (u32 i = 0; i < 4u; ++i)
  {
    f32 p[3];
    colors_hle_mtx_point_local(m, pts + i * 12u, p);
    u32 bx, by, bz;
    memcpy(&bx, &p[0], sizeof(bx));
    memcpy(&by, &p[1], sizeof(by));
    memcpy(&bz, &p[2], sizeof(bz));
    colors_store_be32(stream + pos, bx);
    colors_store_be32(stream + pos + 4u, by);
    colors_store_be32(stream + pos + 8u, bz);
    pos += 12u;
    if (write_indices)
      stream[pos++] = (u8)i;
  }
  colors_hle_gx_stage_bytes(ctx, stream, pos);
  ctx->downcount -= 96;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// --------------------------------------------------------------------------
// Additional hot engine/SDK HLE helpers.
// --------------------------------------------------------------------------

typedef struct { f32 lo, hi; } ColorsPS;

static inline ColorsPS colors_ps_load(const u8* p, bool single)
{
  if (single)
  {
    const f32 v = colors_load_f32_guest(p);
    return (ColorsPS){v, 1.0f};
  }
  return (ColorsPS){colors_load_f32_guest(p), colors_load_f32_guest(p + 4u)};
}

static inline void colors_ps_store(u8* p, ColorsPS v, bool single)
{
  colors_store_f32_psq_guest(p, v.lo);
  if (!single)
    colors_store_f32_psq_guest(p + 4u, v.hi);
}

static inline ColorsPS colors_ps_mul(ColorsPS a, ColorsPS b)
{
  return (ColorsPS){(f32)(a.lo * b.lo), (f32)(a.hi * b.hi)};
}

static inline ColorsPS colors_ps_add(ColorsPS a, ColorsPS b)
{
  return (ColorsPS){(f32)(a.lo + b.lo), (f32)(a.hi + b.hi)};
}

static inline ColorsPS colors_ps_madd(ColorsPS a, ColorsPS c, ColorsPS b)
{
  return (ColorsPS){fmaf(a.lo, c.lo, b.lo), fmaf(a.hi, c.hi, b.hi)};
}

static inline ColorsPS colors_ps_msub(ColorsPS a, ColorsPS c, ColorsPS b)
{
  return (ColorsPS){fmaf(a.lo, c.lo, -b.lo), fmaf(a.hi, c.hi, -b.hi)};
}

static inline ColorsPS colors_ps_nmsub(ColorsPS a, ColorsPS c, ColorsPS b)
{
  return (ColorsPS){-fmaf(a.lo, c.lo, -b.lo), -fmaf(a.hi, c.hi, -b.hi)};
}

static inline ColorsPS colors_ps_nmadd(ColorsPS a, ColorsPS c, ColorsPS b)
{
  return (ColorsPS){-fmaf(a.lo, c.lo, b.lo), -fmaf(a.hi, c.hi, b.hi)};
}

static inline ColorsPS colors_ps_muls0(ColorsPS a, ColorsPS c)
{
  return (ColorsPS){(f32)(a.lo * c.lo), (f32)(a.hi * c.lo)};
}

static inline ColorsPS colors_ps_madds0(ColorsPS a, ColorsPS b, ColorsPS c)
{
  return (ColorsPS){fmaf(a.lo, b.lo, c.lo), fmaf(a.hi, b.lo, c.hi)};
}

static inline ColorsPS colors_ps_madds1(ColorsPS a, ColorsPS b, ColorsPS c)
{
  return (ColorsPS){fmaf(a.lo, b.hi, c.lo), fmaf(a.hi, b.hi, c.hi)};
}

static inline ColorsPS colors_ps_merge00(ColorsPS a, ColorsPS b)
{
  return (ColorsPS){a.lo, b.lo};
}

static inline ColorsPS colors_ps_merge11(ColorsPS a, ColorsPS b)
{
  return (ColorsPS){a.hi, b.hi};
}

static inline ColorsPS colors_ps_merge10(ColorsPS a, ColorsPS b)
{
  return (ColorsPS){a.hi, b.lo};
}

// 0x80366C30: steady-state timer/hardware-counter poll helper.  The cold path
// (r3 != 0 or uninitialised) falls back to the recompiled body.
__attribute__((visibility("hidden"))) bool colors_hle_manual_80366c30(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (ctx->gpr[3] != 0u)
    return false;
  if (!colors_runtime_mi_timer7)
    return false;
  u8* g = colors_guest_ptr(ctx, ctx->gpr[13] - 22348u, 24u);
  if (!g)
    return false;
  if (colors_load_be32(g + 20u) == 0u)
    return false;
  if (colors_load_be32(g + 0u) != 0xCC004000u)
    return false;
  const u32 saved_hi = colors_load_be32(g + 12u);
  const u32 saved_lo = colors_load_be32(g + 16u);
  const u32 saved_cnt = colors_load_be32(g + 4u);
  const u64 tb = colors_batch_timebase_now(ctx);
  const u32 new_hi = (u32)(tb >> 32);
  const u32 new_lo = (u32)tb;
  const u32 counter = colors_runtime_mi_timer7();
  const u64 new_tb = ((u64)new_hi << 32) | (u64)new_lo;
  const u64 old_tb = ((u64)saved_hi << 32) | (u64)saved_lo;
  if ((u64)(new_tb - old_tb) < 10ull)
  {
    ctx->gpr[3] = 0u;
    ctx->downcount -= 75;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  if (counter == saved_cnt)
  {
    ctx->gpr[3] = 1u;
    ctx->downcount -= 75;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  colors_store_be32(g + 12u, new_hi);
  colors_store_be32(g + 4u, counter);
  colors_store_be32(g + 16u, new_lo);
  ctx->gpr[3] = 0u;
  ctx->downcount -= 75;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8036EF50: emit a GX vertex-data attribute block and stream one vertex.
__attribute__((visibility("hidden"))) bool colors_hle_manual_8036ef50(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!g_batch_gx || !(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  if (((ctx->gqr[0] >> 16) & 7u) != 0u || (ctx->gqr[0] & 7u) != 0u)
    return false;
  const u32 attr = ctx->gpr[4];
  const u32 fmt = ctx->gpr[5];
  const u32 words = fmt == 0u ? 12u : 8u;
  const u8* data = colors_guest_ptr(ctx, ctx->gpr[3], (u64)words * 4u);
  if (!data)
    return false;
  u32 r7 = attr << 2;
  if (attr >= 64u)
    r7 += 1024u;
  u32 r6 = (fmt == 1u ? 8u : 12u) - 1u;
  const u32 word = ((r6 & 0xFFFFu) << 16) | (r7 & 0xFFFFu);
  colors_hle_gx_stage8(ctx, 0x10u);
  colors_hle_gx_stage32(ctx, word);
  for (u32 i = 0; i < words; ++i)
  {
    const u32 bits = colors_load_be32(data + i * 4u);
    colors_hle_gx_stage32(ctx, colors_psq_roundtrip_bits(bits));
  }
  ctx->downcount -= 45;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_8036a380(CPUState* cpu)
{
  u32 gx = 0, dirty = 0;
  if (!colors_guest_read_u32(cpu, cpu->gpr[2] - 888u, &gx) || gx == 0u)
    return false;
  if (!colors_guest_read_u32(cpu, gx + 1532u, &dirty))
    return false;
  if (dirty != 0u)
    return false;
  cpu->downcount -= 18;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

static bool colors_hle_805c1580_impl(CPUState* cpu)
{
  CPUState* ctx = cpu;
  u32 r3 = ctx->gpr[3];
  const u32 want = ctx->gpr[4];
  u32 node = 0;
  for (u32 index = 0; index < 65536u; ++index)
  {
    if (node != 0u)
    {
      u16 off = 0;
      u32 next = 0;
      if (!colors_guest_read_u16(ctx, r3 + 10u, &off) ||
          !colors_guest_read_u32(ctx, node + (u32)off + 4u, &next))
        return false;
      node = next;
    }
    else
    {
      if (!colors_guest_read_u32(ctx, r3, &node))
        return false;
    }
    if (node == 0u)
    {
      ctx->gpr[3] = 0u;
      ctx->downcount -= (s64)(10u + index * 8u);
      ctx->pc = ctx->lr & ~3u;
      return true;
    }
    if ((s32)want == (s32)index)
    {
      ctx->gpr[3] = node;
      ctx->downcount -= (s64)(10u + index * 8u);
      ctx->pc = ctx->lr & ~3u;
      return true;
    }
  }
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_805c1580(CPUState* cpu)
{
  return colors_hle_805c1580_impl(cpu);
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_80572df0(CPUState* cpu)
{
  cpu->gpr[3] += 192u;
  return colors_hle_805c1580_impl(cpu);
}

// 0x805888D0: delta-vector normalization helper using the 0x805C0020
// reciprocal-sqrt refinement (with a small-vector fallback copy).
__attribute__((visibility("hidden"))) bool colors_hle_manual_805888d0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  if (((ctx->gqr[0] >> 16) & 7u) != 0u || (ctx->gqr[0] & 7u) != 0u)
    return false;
  u8* out = colors_guest_ptr(ctx, ctx->gpr[3], 12u);
  const u8* epsp = colors_guest_ptr(ctx, ctx->gpr[2] + 3556u, 4u);
  const u8* a = colors_guest_ptr(ctx, ctx->gpr[5] + 172u, 24u);
  if (!out || !epsp || !a)
    return false;
  const f32 bx0 = colors_load_f32_guest(a + 0u);
  const f32 bx1 = colors_load_f32_guest(a + 4u);
  const f32 bx2 = colors_load_f32_guest(a + 8u);
  const f32 cx0 = colors_load_f32_guest(a + 12u);
  const f32 cx1 = colors_load_f32_guest(a + 16u);
  const f32 cx2 = colors_load_f32_guest(a + 20u);
  const f32 dx = (f32)(bx0 - cx0);
  const f32 dy_bit = (f32)(bx1 - cx1);
  const f32 dz = (f32)(bx2 - cx2);
  // Store delta vector exactly as the original stfs instructions do.
  colors_store_f32_guest(out + 0u, dx);
  colors_store_f32_guest(out + 4u, dy_bit);
  colors_store_f32_guest(out + 8u, dz);
  // Reload via PSQ single/pair and compute the squared length.
  const f32 x = dx;
  const f32 dy = dy_bit;
  const f32 dz2 = dz;
  const f32 dy2 = (f32)(dy * dy);
  const f32 dzsq = (f32)(dz2 * dz2);
  const f32 x2pdy2 = (f32)fmaf(x, x, dy2);
  const f32 len2 = (f32)(x2pdy2 + dzsq);
  const f32 eps = colors_load_f32_guest(epsp);
  if (!(len2 < eps))
  {
    const f32 scale = colors_rsqrt_refine_value((f64)len2);
    const f32 ox = (f32)(x * scale);
    const f32 oy = (f32)(dy * scale);
    const f32 oz = (f32)(dz2 * scale);
    colors_store_f32_psq_guest(out + 0u, ox);
    colors_store_f32_psq_guest(out + 4u, oy);
    colors_store_f32_psq_guest(out + 8u, oz);
  }
  else
  {
    const u8* f = colors_guest_ptr(ctx, ctx->gpr[4] + 152u, 12u);
    if (!f)
      return false;
    colors_store_f32_guest(out + 0u, colors_load_f32_guest(f + 0u));
    colors_store_f32_guest(out + 4u, colors_load_f32_guest(f + 4u));
    colors_store_f32_guest(out + 8u, colors_load_f32_guest(f + 8u));
  }
  ctx->downcount -= 55;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

static inline bool colors_emit_display_list(CPUState* ctx, u32 addr, u32 size)
{
  if (!g_batch_gx)
    return false;
  u32 gx = 0, dirty = 0, flag0 = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[2] - 888u, &gx) || gx == 0u)
    return false;
  if (!colors_guest_read_u32(ctx, gx + 1532u, &dirty) ||
      !colors_guest_read_u32(ctx, gx, &flag0))
    return false;
  if (dirty != 0u || flag0 == 0u)
    return false;
  colors_hle_gx_stage8(ctx, 0x40u);
  colors_hle_gx_stage32(ctx, addr);
  colors_hle_gx_stage32(ctx, size);
  return true;
}

// 0x8036EC40: GX call-display-list command.
__attribute__((visibility("hidden"))) bool colors_hle_manual_8036ec40(CPUState* cpu)
{
  if (!colors_emit_display_list(cpu, cpu->gpr[3], cpu->gpr[4]))
    return false;
  cpu->downcount -= 14;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x805984D0 and 0x805985B0: sub-resource display-list submit wrappers.
struct ColorsSubResourceList
{
  u32 base;
  u32 size;
};

static inline bool colors_subresource_list(CPUState* ctx, u32 obj, u32 field_off,
                                           bool strip_header, struct ColorsSubResourceList* out)
{
  u32 p = 0;
  if (!colors_guest_read_u32(ctx, obj, &p) || p == 0u)
    return false;
  const u32 hdr = p + field_off;
  u32 off = 0, sz = 0;
  if (!colors_guest_read_u32(ctx, hdr + 8u, &off) ||
      !colors_guest_read_u32(ctx, hdr + 4u, &sz))
    return false;
  u32 base = off != 0u ? hdr + off : 0u;
  if (strip_header)
  {
    base += 32u;
    sz -= 32u;
  }
  out->base = base;
  out->size = sz;
  return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_805984d0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  const bool flag5 = ctx->gpr[5] != 0u;
  struct ColorsSubResourceList list;
  if (!colors_subresource_list(ctx, ctx->gpr[3], 24u, flag5, &list))
    return false;
  if (!colors_emit_display_list(ctx, list.base, list.size))
    return false;
  ctx->downcount -= 22;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_805985b0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  const bool flag4 = ctx->gpr[4] != 0u;
  struct ColorsSubResourceList list;
  if (!colors_subresource_list(ctx, ctx->gpr[3], 36u, false, &list))
    return false;
  (void)flag4;
  if (!colors_emit_display_list(ctx, list.base, list.size))
    return false;
  ctx->downcount -= 18;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x803697F0: set XF memory? (GX FIFO command pair).
__attribute__((visibility("hidden"))) bool colors_hle_manual_803697f0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!g_batch_gx)
    return false;
  u32 r3 = ctx->gpr[3];
  if (r3 == 25u)
    r3 = 10u;
  const u32 r8 = r3 - 9u;
  const u32 r3m = ctx->gpr[4] & 0x3FFFFFFFu;
  colors_hle_gx_stage8(ctx, 8u);
  colors_hle_gx_stage8(ctx, (u8)(r8 | 0xA0u));
  colors_hle_gx_stage32(ctx, r3m);
  colors_hle_gx_stage8(ctx, 8u);
  colors_hle_gx_stage8(ctx, (u8)(r8 | 0xB0u));
  colors_hle_gx_stage32(ctx, ctx->gpr[5]);
  ctx->downcount -= 14;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8036F290: GX indirect texture/scale state update (index 0..4 or >=5).
__attribute__((visibility("hidden"))) bool colors_hle_manual_8036f290(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!g_batch_gx)
    return false;
  u32 gx = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[2] - 888u, &gx) || gx == 0u)
    return false;
  u32 val = 0;
  u32 cmd, off;
  if ((s32)ctx->gpr[3] < 5)
  {
    cmd = 0x30u;
    off = 128u;
    if (!colors_guest_read_u32(ctx, gx + off, &val))
      return false;
    colors_hle_gx_stage8(ctx, 8u);
    colors_hle_gx_stage8(ctx, (u8)cmd);
    colors_hle_gx_stage32(ctx, val);
    colors_hle_gx_stage8(ctx, 16u);
    colors_hle_gx_stage32(ctx, 4120u);
    colors_hle_gx_stage32(ctx, val);
  }
  else
  {
    cmd = 0x40u;
    off = 132u;
    if (!colors_guest_read_u32(ctx, gx + off, &val))
      return false;
    colors_hle_gx_stage8(ctx, 8u);
    colors_hle_gx_stage8(ctx, (u8)cmd);
    colors_hle_gx_stage32(ctx, val);
    colors_hle_gx_stage8(ctx, 16u);
    colors_hle_gx_stage32(ctx, 4121u);
    colors_hle_gx_stage32(ctx, val);
  }
  if (!colors_guest_write_u16(ctx, gx + 2u, 1u))
    return false;
  ctx->downcount -= 24;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x80368CB0: GX blend/TEV stage register state update.
__attribute__((visibility("hidden"))) bool colors_hle_manual_80368cb0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!g_batch_gx)
    return false;
  u32 gx = 0, v20 = 0, v24 = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[2] - 888u, &gx) || gx == 0u)
    return false;
  if (!colors_guest_read_u32(ctx, gx + 20u, &v20) ||
      !colors_guest_read_u32(ctx, gx + 24u, &v24))
    return false;
  u8 b1316 = 0, b1317 = 0;
  if (!colors_guest_read_u8(ctx, gx + 1316u, &b1316) ||
      !colors_guest_read_u8(ctx, gx + 1317u, &b1317))
    return false;
  const u32 r8 = b1317 != 0u ? 2u : (b1316 != 0u ? 1u : 0u);
  colors_hle_gx_stage8(ctx, 8u);
  colors_hle_gx_stage8(ctx, 80u);
  colors_hle_gx_stage32(ctx, v20);
  colors_hle_gx_stage8(ctx, 8u);
  colors_hle_gx_stage8(ctx, 96u);
  colors_hle_gx_stage32(ctx, v24);
  const u32 t0 = dolrecomp_rotl32(v20, 19u) & 0xFu;
  const u32 t1 = v24 & 0xFFFFu;
  const u32 r7 = (33u - (t0 ? (u32)__builtin_clz(t0) : 32u)) >> 1;
  const u32 r5 = ((33u - (t1 ? (u32)__builtin_clz(t1) : 32u)) << 3) & 0xFFFFFFF0u;
  const u32 packed = (r5 | r7) | (r8 << 2);
  colors_hle_gx_stage8(ctx, 16u);
  colors_hle_gx_stage32(ctx, 4104u);
  colors_hle_gx_stage32(ctx, packed);
  if (!colors_guest_write_u16(ctx, gx + 2u, 1u))
    return false;
  ctx->downcount -= 30;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8059F240: PSMTXInvXpose-style affine inverse-transpose with a
// near-singular copy-rotation fallback.
__attribute__((visibility("hidden"))) bool colors_hle_manual_8059f240(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  if (((ctx->gqr[0] >> 16) & 7u) != 0u || (ctx->gqr[0] & 7u) != 0u)
    return false;
  const u8* src = colors_guest_ptr(ctx, ctx->gpr[4], 48u);
  u8* dst = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  const u8* thp = colors_guest_ptr(ctx, 0x808FD588u, 4u);
  if (!src || !dst || !thp)
    return false;
  ColorsPS f0 = colors_ps_load(src + 0u, true);
  ColorsPS f1 = colors_ps_load(src + 4u, false);
  ColorsPS f2 = colors_ps_load(src + 16u, true);
  ColorsPS f3 = colors_ps_load(src + 20u, false);
  ColorsPS f4 = colors_ps_load(src + 32u, true);
  ColorsPS f5 = colors_ps_load(src + 36u, false);
  ColorsPS f6 = colors_ps_merge10(f1, f0);
  ColorsPS f7 = colors_ps_merge10(f3, f2);
  ColorsPS f8 = colors_ps_merge10(f5, f4);
  ColorsPS f11 = colors_ps_mul(f3, f6);
  ColorsPS f13 = colors_ps_mul(f5, f7);
  f11 = colors_ps_msub(f1, f7, f11);
  ColorsPS f12 = colors_ps_mul(f1, f8);
  f13 = colors_ps_msub(f3, f8, f13);
  f12 = colors_ps_msub(f5, f6, f12);
  f7 = colors_ps_mul(f0, f13);
  ColorsPS f10 = colors_ps_mul(f3, f4);
  f7 = colors_ps_madd(f2, f12, f7);
  f7 = colors_ps_madd(f4, f11, f7);
  ColorsPS f9 = colors_ps_mul(f0, f5);
  f10 = colors_ps_msub(f2, f5, f10);
  f9 = colors_ps_msub(f1, f4, f9);
  f8 = colors_ps_mul(f1, f2);
  f8 = colors_ps_msub(f0, f3, f8);
  const f32 threshold = colors_load_f32_guest(thp);
  const f32 det = f7.lo;
  if (fabsf(det) < threshold)
  {
    if (ctx->gpr[3] != ctx->gpr[4])
    {
      colors_ps_store(dst + 0u, f0, true);
      colors_ps_store(dst + 16u, f2, true);
      colors_ps_store(dst + 32u, f4, true);
      colors_ps_store(dst + 4u, f1, false);
      colors_ps_store(dst + 20u, f3, false);
      colors_ps_store(dst + 36u, f5, false);
      ColorsPS zero = {0.0f, 0.0f};
      colors_ps_store(dst + 12u, zero, true);
      colors_ps_store(dst + 28u, zero, true);
      colors_ps_store(dst + 44u, zero, true);
    }
    ctx->gpr[3] = 0u;
    ctx->downcount -= 65;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  const f32 rec = (f32)ppc_approx_reciprocal((f64)f7.lo);
  ColorsPS f5r = {rec, rec};
  f8 = colors_ps_mul(f1, f2);
  f6.lo = 0.0f; f6.hi = 0.0f;
  f1 = colors_ps_add(f5r, f5r);
  f8 = colors_ps_msub(f0, f3, f8);
  ColorsPS zero = {0.0f, 0.0f};
  colors_ps_store(dst + 12u, zero, true);
  colors_ps_store(dst + 28u, zero, true);
  colors_ps_store(dst + 44u, zero, true);
  f2 = colors_ps_mul(f7, f5r);
  f0 = colors_ps_nmsub(f5r, f2, f1);
  f13 = colors_ps_muls0(f13, f0);
  f12 = colors_ps_muls0(f12, f0);
  colors_ps_store(dst + 0u, f13, false);
  f11 = colors_ps_muls0(f11, f0);
  colors_ps_store(dst + 16u, f12, false);
  f10 = colors_ps_muls0(f10, f0);
  colors_ps_store(dst + 32u, f11, false);
  f9 = colors_ps_muls0(f9, f0);
  colors_ps_store(dst + 8u, f10, true);
  f8 = colors_ps_muls0(f8, f0);
  colors_ps_store(dst + 24u, f9, true);
  colors_ps_store(dst + 40u, f8, true);
  ctx->gpr[3] = 1u;
  ctx->downcount -= 65;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x80366B10: select a GX register shadow slot pointer.
__attribute__((visibility("hidden"))) bool colors_hle_manual_80366b10(CPUState* cpu)
{
  CPUState* ctx = cpu;
  u32 p20 = 0, gx = 0;
  u8 b31 = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[3] + 20u, &p20) ||
      !colors_guest_read_u8(ctx, ctx->gpr[3] + 31u, &b31) ||
      !colors_guest_read_u32(ctx, ctx->gpr[2] - 888u, &gx) || gx == 0u)
    return false;
  const u32 bit = (u32)(b31 & 1u);
  const u32 idx = ctx->gpr[4];
  const u32 r5 = dolrecomp_rotl32(idx, 1u) & 1u;
  const u32 r4 = (dolrecomp_rotl32(idx, 29u) & 0xE0000000u) - r5;
  const u32 slot = dolrecomp_rotl32(r4, 3u) + r5;
  u32 base;
  if ((u32)(p20 - 8u) <= 2u)
    base = 600u;
  else if (p20 == 6u)
    base = bit == 0u ? 728u : 856u;
  else
    base = bit == 0u ? 600u : 728u;
  ctx->gpr[3] = gx + ((slot << 4) & 0xFFFFFFF0u) + base;
  ctx->downcount -= 20;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8036D850: pair of packed BP-register writes from a GX shadow table.
__attribute__((visibility("hidden"))) bool colors_hle_manual_8036d850(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!g_batch_gx)
    return false;
  u32 gx = 0;
  if (!colors_guest_read_u32(ctx, ctx->gpr[2] - 888u, &gx) || gx == 0u)
    return false;
  const u32 idx = ctx->gpr[3];
  const u32 off1 = (idx * 8u) & 0xFFFFFFF8u;
  const u32 off2 = off1 + 4u;
  u32 w1 = 0, w2 = 0;
  if (!colors_guest_read_u32(ctx, gx + 512u + off1, &w1) ||
      !colors_guest_read_u32(ctx, gx + 512u + off2, &w2))
    return false;
  w1 = (w1 & ~0xFu) | (ctx->gpr[4] & 3u) |
       ((dolrecomp_rotl32(ctx->gpr[5], 2u)) & 0xCu);
  w2 = (w2 & ~0xFu) | (ctx->gpr[6] & 3u) |
       ((dolrecomp_rotl32(ctx->gpr[7], 2u)) & 0xCu);
  if (!colors_guest_write_u32(ctx, gx + 512u + off1, w1) ||
      !colors_guest_write_u32(ctx, gx + 512u + off2, w2))
    return false;
  colors_hle_gx_stage8(ctx, 0x61u);
  colors_hle_gx_stage32(ctx, w1);
  colors_hle_gx_stage8(ctx, 0x61u);
  colors_hle_gx_stage32(ctx, w2);
  if (!colors_guest_write_u16(ctx, gx + 2u, 0u))
    return false;
  ctx->downcount -= 28;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8033B3A0: locked-cache <-> physical-memory DMA register setup and copy.
__attribute__((visibility("hidden"))) bool colors_hle_manual_8033b3a0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!g_l1_cache)
    return false;
  const u32 r3 = ctx->gpr[3];
  const u32 r4 = ctx->gpr[4];
  const u32 r5 = ctx->gpr[5];
  const u32 dmau = (r3 & 0x1FFFFFFFu) | (dolrecomp_rotl32(r5, 30u) & 0x1Fu);
  const u32 dmall = (dolrecomp_rotl32(r5, 2u) & 0xCu) | r4 | 2u;
  const u32 mem_addr = dmau & ~0x1Fu;
  const u32 cache_addr = dmall & ~0x1Fu;
  u32 blocks = ((dmau & 0x1Fu) << 2) | ((dmall >> 2) & 3u);
  if (blocks == 0u)
    blocks = 128u;
  const u64 bytes = (u64)blocks * 32ull;
  const bool to_cache = ((dmall >> 4) & 1u) != 0u;
  const u32 cache_off = cache_addr & 0x3FFFFu;
  if ((u64)cache_off + bytes > 0x40000ull)
    return false;
  u8* mem = NULL;
  if ((u64)mem_addr + bytes <= ctx->ram_size)
    mem = ctx->ram + mem_addr;
  else if (ctx->exram && mem_addr >= 0x10000000u &&
           (u64)(mem_addr - 0x10000000u) + bytes <= ctx->exram_size)
    mem = (ctx->exram == ctx->ram + 0x10000000u)
              ? ctx->ram + mem_addr
              : ctx->exram + (mem_addr - 0x10000000u);
  if (!mem)
    return false;
  if (to_cache)
    memcpy(g_l1_cache + cache_off, mem, (size_t)bytes);
  else
  {
    if (__builtin_expect(colors_render_hle_capturing, 0))
      colors_render_hle_note_ptr(ctx, mem, (u32)bytes);
    memcpy(mem, g_l1_cache + cache_off, (size_t)bytes);
  }
  ctx->gpr[3] = r3 & 0x1FFFFFFFu;
  ctx->gpr[6] = dmall;
  ctx->downcount -= 40;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x8057FBD0: quantized table sin/cos helper (GQR3 s16/u16 quantization with
// linear interpolation).  Only the configured GQR3 type-5 scale-0 path is
// handled natively; anything else falls back to the recompiled body.
__attribute__((visibility("hidden"))) bool colors_hle_manual_8057fbd0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  if ((ctx->fpscr & 0x4u) != 0u)
    return false;
  const u32 gqr3 = ctx->gqr[3];
  if ((gqr3 & 7u) != 5u || ((gqr3 >> 16) & 7u) != 5u ||
      ((gqr3 >> 8) & 0x3Fu) != 0u || ((gqr3 >> 24) & 0x3Fu) != 0u)
    return false;
  if ((((ctx->gqr[0] >> 16) & 7u) != 0u) || ((ctx->gqr[0] & 7u) != 0u))
    return false;
  const u8* p3 = colors_guest_ptr(ctx, ctx->gpr[3], 4u);
  u8* p4 = colors_guest_ptr(ctx, ctx->gpr[4], 4u);
  const u8* c0p = colors_guest_ptr(ctx, ctx->gpr[2] + 2952u, 4u);
  const u8* c2p = colors_guest_ptr(ctx, ctx->gpr[2] + 2992u, 4u);
  if (!p3 || !p4 || !c0p || !c2p)
    return false;
  const f32 c0 = colors_load_f32_guest(c0p);
  const f32 c2 = colors_load_f32_guest(c2p);
  const f32 f0 = (f32)(ctx->fpr[1] * (f64)c0);
  f32 f1 = (f32)fabsf((f64)f0);
  if (!isfinite(f1) || f1 > 1.0e7f)
    return false;
  if (f1 > c2)
  {
    do
    {
      f1 = (f32)((f64)f1 - (f64)c2);
    } while (f1 >= c2);
  }
  u32 q;
  {
    const f32 conv = (f32)(f1 * 1.0f);
    if (!(conv > 0.0f))
      q = 0u;
    else if (conv >= 65535.0f)
      q = 65535u;
    else
      q = (u32)conv;
  }
  const f32 loaded = (f32)q;
  const f32 delta = (f32)((f64)f1 - (f64)loaded);
  const u32 off = (q & 0xFFu) << 4;
  const u8* entry = colors_guest_ptr(ctx, 0x80747828u + off, 16u);
  if (!entry)
    return false;
  const f32 tlo0 = colors_load_f32_guest(entry + 0u);
  const f32 thi0 = colors_load_f32_guest(entry + 4u);
  const f32 tlo1 = colors_load_f32_guest(entry + 8u);
  const f32 thi1 = colors_load_f32_guest(entry + 12u);
  const f32 rlo = fmaf(tlo1, delta, tlo0);
  const f32 rhi = fmaf(thi1, delta, thi0);
  colors_store_f32_psq_guest(p4, rhi);
  f32 out = rlo;
  if (signbit(f0))
  {
    u32 bits;
    memcpy(&bits, &out, sizeof(bits));
    bits ^= 0x80000000u;
    memcpy(&out, &bits, sizeof(out));
  }
  colors_store_f32_psq_guest((u8*)p3, out);
  ctx->downcount -= 42;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x803C1B40: six-plane/box separation check.
__attribute__((visibility("hidden"))) bool colors_hle_manual_803c1b40(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!(ctx->msr & PPC_MSR_FP))
    return false;
  const u8* r27 = colors_guest_ptr(ctx, ctx->gpr[4], 24u);
  const u8* r26 = colors_guest_ptr(ctx, ctx->gpr[3], 120u);
  const u8* zerop = colors_guest_ptr(ctx, ctx->gpr[2] + 1732u, 4u);
  if (!r27 || !r26 || !zerop)
    return false;
  // AABB overlap test (0x803C1140) with r3=r27, r4=r26.
  f32 av[6], bv[6];
  for (u32 i = 0; i < 6u; ++i)
  {
    av[i] = colors_load_f32_guest(r27 + i * 4u);
    bv[i] = colors_load_f32_guest(r26 + i * 4u);
  }
  bool overlap = true;
  overlap = overlap && !(av[0] > bv[3]);
  overlap = overlap && !(bv[0] > av[3]);
  overlap = overlap && !(av[1] > bv[4]);
  overlap = overlap && !(bv[1] > av[4]);
  overlap = overlap && !(av[2] > bv[5]);
  overlap = overlap && !(bv[2] > av[5]);
  if (!overlap)
  {
    ctx->gpr[3] = 4u;
    ctx->downcount -= 20;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  const f32 zero = colors_load_f32_guest(zerop);
  const f32 p0 = colors_load_f32_guest(r27 + 0u);
  const f32 p1 = colors_load_f32_guest(r27 + 4u);
  const f32 p2 = colors_load_f32_guest(r27 + 8u);
  const f32 p3 = colors_load_f32_guest(r27 + 12u);
  const f32 p4 = colors_load_f32_guest(r27 + 16u);
  const f32 p5 = colors_load_f32_guest(r27 + 20u);
  for (u32 i = 0; i < 6u; ++i)
  {
    const u8* e = r26 + 24u + i * 16u;
    const f32 n0 = colors_load_f32_guest(e + 0u);
    const f32 n1 = colors_load_f32_guest(e + 4u);
    const f32 n2 = colors_load_f32_guest(e + 8u);
    const f32 d = colors_load_f32_guest(e + 12u);
    const bool s0 = n0 >= zero;
    const bool s1 = n1 >= zero;
    const bool s2 = n2 >= zero;
    const f32 v1x = s0 ? p0 : p3;
    const f32 v1y = s1 ? p1 : p4;
    const f32 v1z = s2 ? p2 : p5;
    const f32 v2x = s0 ? p3 : p0;
    const f32 v2y = s1 ? p4 : p1;
    const f32 v2z = s2 ? p5 : p2;
    f32 dot = (f32)(fmaf(n0, v1x, (f32)(n1 * v1y)) + (f32)(n2 * v1z));
    const f32 total1 = (f32)(d + dot);
    if (total1 > zero)
    {
      ctx->gpr[3] = 4u;
      ctx->downcount -= (s64)(30u + i * 8u);
      ctx->pc = ctx->lr & ~3u;
      return true;
    }
    dot = (f32)(fmaf(n0, v2x, (f32)(n1 * v2y)) + (f32)(n2 * v2z));
    const f32 total2 = (f32)(d + dot);
    if (total2 > zero)
    {
      ctx->gpr[3] = 2u;
      ctx->downcount -= (s64)(30u + i * 8u);
      ctx->pc = ctx->lr & ~3u;
      return true;
    }
  }
  ctx->gpr[3] = 3u;
  ctx->downcount -= 78;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// Fast early-out paths for high-frequency engine/OS wrappers.  If the
// precondition for the fast return does not hold we fall back to the
// recompiled body without changing any architectural state.
__attribute__((visibility("hidden"))) bool colors_hle_manual_803520a0(CPUState* cpu)
{
  if (cpu->gpr[3] != 0u)
  {
    cpu->gpr[3] = 1u;
    cpu->downcount -= 8;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_8039dbe0(CPUState* cpu)
{
  if (cpu->gpr[3] != 0u)
  {
    cpu->gpr[3] = 1u;
    cpu->downcount -= 10;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }
  u8 flag = 0;
  if (!colors_guest_read_u8(cpu, 0x8080EE68u, &flag))
    return false;
  if (flag == 0u)
  {
    cpu->gpr[3] = 1u;
    cpu->downcount -= 12;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_80340910(CPUState* cpu)
{
  if (cpu->gpr[3] == 0u)
  {
    cpu->gpr[3] = 1u;
    cpu->downcount -= 8;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_manual_80681844(CPUState* cpu)
{
  if (cpu->gpr[3] != 0u)
  {
    cpu->gpr[3] = 1u;
    cpu->downcount -= 8;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }
  return false;
}

// 0x80347E80: PSMTXInverse (animated/paired-single matrix inverse).
__attribute__((visibility("hidden"))) bool colors_hle_manual_80347e80(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  if (((ctx->gqr[0] >> 16) & 7u) != 0u || (ctx->gqr[0] & 7u) != 0u)
    return false;
  const u8* src = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  u8* dst = colors_guest_ptr(ctx, ctx->gpr[4], 48u);
  if (!src || !dst)
    return false;
  ColorsPS f0 = colors_ps_load(src + 0u, true);
  ColorsPS f1 = colors_ps_load(src + 4u, false);
  ColorsPS f2 = colors_ps_load(src + 16u, true);
  ColorsPS f3 = colors_ps_load(src + 20u, false);
  ColorsPS f4 = colors_ps_load(src + 32u, true);
  ColorsPS f5 = colors_ps_load(src + 36u, false);
  ColorsPS f6 = colors_ps_merge10(f1, f0);
  ColorsPS f7 = colors_ps_merge10(f3, f2);
  ColorsPS f8 = colors_ps_merge10(f5, f4);
  ColorsPS f11 = colors_ps_mul(f3, f6);
  ColorsPS f13 = colors_ps_mul(f5, f7);
  f11 = colors_ps_msub(f1, f7, f11);
  ColorsPS f12 = colors_ps_mul(f1, f8);
  f13 = colors_ps_msub(f3, f8, f13);
  ColorsPS f10 = colors_ps_mul(f3, f4);
  f12 = colors_ps_msub(f5, f6, f12);
  f7 = colors_ps_mul(f0, f13);
  ColorsPS f9 = colors_ps_mul(f0, f5);
  f8 = colors_ps_mul(f1, f2);
  f7 = colors_ps_madd(f2, f12, f7);
  f6.lo = 0.0f;
  f6.hi = 0.0f;
  f10 = colors_ps_msub(f2, f5, f10);
  f7 = colors_ps_madd(f4, f11, f7);
  f9 = colors_ps_msub(f1, f4, f9);
  f8 = colors_ps_msub(f0, f3, f8);
  if (f7.lo == 0.0f)
  {
    ctx->gpr[3] = 0u;
    ctx->downcount -= 90;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  const f32 rec = (f32)ppc_approx_reciprocal((f64)f7.lo);
  f0 = (ColorsPS){rec, rec};
  f6 = colors_ps_add(f0, f0);
  f5 = colors_ps_mul(f7, f0);
  f0 = colors_ps_nmsub(f0, f5, f6);
  const f32 t0 = colors_load_f32_guest(src + 12u);
  const f32 t1 = colors_load_f32_guest(src + 28u);
  const f32 t2 = colors_load_f32_guest(src + 44u);
  f1 = (ColorsPS){t0, t0};
  f13 = colors_ps_muls0(f13, f0);
  f2 = (ColorsPS){t1, t1};
  f12 = colors_ps_muls0(f12, f0);
  f3 = (ColorsPS){t2, t2};
  f11 = colors_ps_muls0(f11, f0);
  ColorsPS o5 = colors_ps_merge00(f13, f12);
  ColorsPS o4 = colors_ps_merge11(f13, f12);
  ColorsPS f6o = colors_ps_mul(f13, f1);
  colors_ps_store(dst + 0u, o5, false);
  colors_ps_store(dst + 16u, o4, false);
  f10 = colors_ps_muls0(f10, f0);
  f9 = colors_ps_muls0(f9, f0);
  f6o = colors_ps_madd(f12, f2, f6o);
  colors_ps_store(dst + 32u, f10, true);
  f8 = colors_ps_muls0(f8, f0);
  f6o = colors_ps_nmadd(f11, f3, f6o);
  colors_ps_store(dst + 36u, f9, true);
  ColorsPS f7o = colors_ps_mul(f10, f1);
  o5 = colors_ps_merge00(f11, f6o);
  colors_ps_store(dst + 40u, f8, true);
  f7o = colors_ps_madd(f9, f2, f7o);
  o4 = colors_ps_merge11(f11, f6o);
  colors_ps_store(dst + 8u, o5, false);
  f7o = colors_ps_nmadd(f8, f3, f7o);
  colors_ps_store(dst + 24u, o4, false);
  colors_ps_store(dst + 44u, f7o, true);
  ctx->gpr[3] = 1u;
  ctx->downcount -= 90;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x80347CA0: PSMTXConcatArray (concatenate one matrix over an array).
__attribute__((visibility("hidden"))) bool colors_hle_manual_80347ca0(CPUState* cpu)
{
  CPUState* ctx = cpu;
  if (!(ctx->hid2 & PPC_HID2_LSQE) || !(ctx->msr & PPC_MSR_FP))
    return false;
  if (((ctx->gqr[0] >> 16) & 7u) != 0u || (ctx->gqr[0] & 7u) != 0u)
    return false;
  const u32 count = ctx->gpr[6];
  if (count == 0u)
  {
    ctx->downcount -= 20;
    ctx->pc = ctx->lr & ~3u;
    return true;
  }
  const u8* a = colors_guest_ptr(ctx, ctx->gpr[3], 48u);
  const u8* src = colors_guest_ptr(ctx, ctx->gpr[4], (u64)count * 48u);
  u8* dst = colors_guest_ptr(ctx, ctx->gpr[5], (u64)count * 48u);
  if (!a || !src || !dst)
    return false;
  f32 am[12];
  for (u32 i = 0; i < 12u; ++i)
    am[i] = colors_load_f32_guest(a + i * 4u);
  for (u32 idx = 0; idx < count; ++idx)
  {
    const u8* b8 = src + idx * 48u;
    u8* c8 = dst + idx * 48u;
    f32 bm[12];
    for (u32 i = 0; i < 12u; ++i)
      bm[i] = colors_load_f32_guest(b8 + i * 4u);
    f32 cm[12];
    for (u32 r = 0; r < 3u; ++r)
    {
      const f32 a0 = am[r * 4u + 0u];
      const f32 a1 = am[r * 4u + 1u];
      const f32 a2 = am[r * 4u + 2u];
      const f32 a3 = am[r * 4u + 3u];
      for (u32 c = 0; c < 4u; ++c)
      {
        const f32 b0 = bm[0u * 4u + c];
        const f32 b1 = bm[1u * 4u + c];
        const f32 b2 = bm[2u * 4u + c];
        f32 v = fmaf(b1, a1, (f32)(b0 * a0));
        v = fmaf(b2, a2, v);
        if (c == 3u)
          v = fmaf(1.0f, a3, v);
        cm[r * 4u + c] = v;
      }
    }
    for (u32 i = 0; i < 12u; ++i)
      colors_store_f32_psq_guest(c8 + i * 4u, cm[i]);
  }
  ctx->downcount -= (s64)(30u + count * 55u);
  ctx->pc = ctx->lr & ~3u;
  return true;
}

#include "sdk_hle_linear.inc"

static const struct { u32 address; ColorsSdkHleHandler fn; } s_sdk_hle_registry[] = {
  { 0x800043c4u, colors_hle_at_800043c4 },
  { 0x800165b4u, colors_hle_at_800165b4 },
  { 0x800165bcu, colors_hle_at_800165bc },
  { 0x80017118u, colors_hle_at_80017118 },
  { 0x80025e5cu, colors_hle_at_80025e5c },
  { 0x8002b85cu, colors_hle_at_8002b85c },
  { 0x80030948u, colors_hle_at_80030948 },
  { 0x80031070u, colors_hle_at_80088bc4 },
  { 0x800819c4u, colors_hle_at_800819c4 },
  { 0x80088bc4u, colors_hle_at_80088bc4 },
  { 0x8008998cu, colors_hle_at_8008998c },
  { 0x803488A0u, colors_hle_manual_mtx_vec2 },
  { 0x805C0240u, colors_hle_manual_mtx_scale_cols },
  { 0x80586990u, colors_hle_manual_lookup_marker },
  { 0x8033B3A0u, colors_hle_manual_8033b3a0 },
  { 0x80366B10u, colors_hle_manual_80366b10 },
  { 0x8036D850u, colors_hle_manual_8036d850 },
  { 0x803697F0u, colors_hle_manual_803697f0 },
  { 0x8036F290u, colors_hle_manual_8036f290 },
  { 0x80368CB0u, colors_hle_manual_80368cb0 },
  { 0x8059F240u, colors_hle_manual_8059f240 },
  { 0x803C1B40u, colors_hle_manual_803c1b40 },
  { 0x8036EC40u, colors_hle_manual_8036ec40 },
  { 0x805984D0u, colors_hle_manual_805984d0 },
  { 0x805985B0u, colors_hle_manual_805985b0 },
  { 0x8057FBD0u, colors_hle_manual_8057fbd0 },
  { 0x805888D0u, colors_hle_manual_805888d0 },
  { 0x805C1580u, colors_hle_manual_805c1580 },
  { 0x80572DF0u, colors_hle_manual_80572df0 },
  { 0x8036A380u, colors_hle_manual_8036a380 },
  { 0x803520A0u, colors_hle_manual_803520a0 },
  { 0x8039DBE0u, colors_hle_manual_8039dbe0 },
  { 0x80340910u, colors_hle_manual_80340910 },
  { 0x80681844u, colors_hle_manual_80681844 },
  { 0x80366C30u, colors_hle_manual_80366c30 },
  { 0x8036EF50u, colors_hle_manual_8036ef50 },
  { 0x80347E80u, colors_hle_manual_80347e80 },
  { 0x80347CA0u, colors_hle_manual_80347ca0 },
  { 0x8036A600u, colors_hle_manual_gx_setup_stream },
  { 0x80588EB0u, colors_hle_manual_transform4_gx },
  { 0x8058D400u, colors_hle_shader_8058d400 },
  { 0x8011CEA8u, colors_hle_render2d_8011cea8 },
  { 0x80138280u, colors_hle_render2d_80138280 },
  { 0x802DEFB4u, colors_hle_render2d_802defb4 },
  { 0x80163e74u, colors_hle_at_80163e74 },
  { 0x80178a28u, colors_hle_at_80178a28 },
  { 0x8033b0a0u, colors_hle_at_8033b0a0 },
  { 0x8033b0d0u, colors_hle_at_8033b0a0 },
  { 0x8033b100u, colors_hle_at_8033b0a0 },
  { 0x8033b130u, colors_hle_at_8033b0a0 },
  { 0x8033b160u, colors_hle_at_8033b0a0 },
  { 0x8033b190u, colors_hle_at_8033b190 },
  { 0x8033b1c0u, colors_hle_at_8033b0a0 },
  { 0x8033fe10u, colors_hle_at_8033fe10 },
  { 0x8033fe30u, colors_hle_at_8033fe30 },
  { 0x8033fe50u, colors_hle_at_8033fe50 },
  { 0x80342dd0u, colors_hle_at_80342dd0 },
  { 0x803442b0u, colors_hle_at_803442b0 },
  { 0x80347b60u, colors_hle_at_80347b60 },
  { 0x80347b90u, colors_hle_at_80347b90 },
  { 0x80347bd0u, colors_hle_at_80347bd0 },
  { 0x80348840u, colors_hle_at_80348840 },
  { 0x80348b90u, colors_hle_at_80348b90 },
  { 0x80348c00u, colors_hle_at_80348c00 },
  { 0x80348c20u, colors_hle_at_80348c20 },
  { 0x80348c70u, colors_hle_at_80348c70 },
  { 0x80348c90u, colors_hle_at_80348c90 },
  { 0x80348db0u, colors_hle_at_80348db0 },
  { 0x803586e0u, colors_hle_at_803586e0 },
  { 0x8036c460u, colors_hle_at_8036c460 },
  { 0x8036c480u, colors_hle_at_8036c480 },
  { 0x8036c4a0u, colors_hle_at_8036c4a0 },
  { 0x8036c4d0u, colors_hle_at_8036c4d0 },
  { 0x80370354u, colors_hle_at_80370354 },
  { 0x80370528u, colors_hle_at_80370528 },
  { 0x8037052cu, colors_hle_at_8037052c },
  { 0x80370530u, colors_hle_at_80370530 },
  { 0x80370534u, colors_hle_at_80370534 },
  { 0x80370538u, colors_hle_at_80370538 },
  { 0x8037053cu, colors_hle_at_8037053c },
  { 0x80370540u, colors_hle_at_80370540 },
  { 0x80370544u, colors_hle_at_80370544 },
  { 0x80370548u, colors_hle_at_80370548 },
  { 0x8037054cu, colors_hle_at_8037054c },
  { 0x80370550u, colors_hle_at_80370550 },
  { 0x80370554u, colors_hle_at_80370554 },
  { 0x80370558u, colors_hle_at_80370558 },
  { 0x8037055cu, colors_hle_at_8037055c },
  { 0x80370560u, colors_hle_at_80370560 },
  { 0x80370564u, colors_hle_at_80370564 },
  { 0x80370568u, colors_hle_at_80370568 },
  { 0x8037056cu, colors_hle_at_8037056c },
  { 0x80370570u, colors_hle_at_80370570 },
  { 0x80370574u, colors_hle_at_80370574 },
  { 0x80370578u, colors_hle_at_80370578 },
  { 0x8037057cu, colors_hle_at_8037057c },
  { 0x80370580u, colors_hle_at_80370580 },
  { 0x80370584u, colors_hle_at_80370584 },
  { 0x80370588u, colors_hle_at_80370588 },
  { 0x8037058cu, colors_hle_at_8037058c },
  { 0x80370590u, colors_hle_at_80370590 },
  { 0x80370594u, colors_hle_at_80370594 },
  { 0x80370598u, colors_hle_at_80370598 },
  { 0x8037059cu, colors_hle_at_8037059c },
  { 0x803705a0u, colors_hle_at_803705a0 },
  { 0x803705a4u, colors_hle_at_803705a4 },
  { 0x803705a8u, colors_hle_at_803705a8 },
  { 0x803705acu, colors_hle_at_803705ac },
  { 0x803705b0u, colors_hle_at_803705b0 },
  { 0x803705b4u, colors_hle_at_803705b4 },
  { 0x803705b8u, colors_hle_at_803705b8 },
  { 0x803705bcu, colors_hle_at_803705bc },
  { 0x80387488u, colors_hle_at_80387488 },
  { 0x8038748cu, colors_hle_at_8038748c },
  { 0x80387490u, colors_hle_at_80387490 },
  { 0x80387494u, colors_hle_at_80387494 },
  { 0x80387498u, colors_hle_at_80387498 },
  { 0x803874a0u, colors_hle_at_803874a0 },
  { 0x803874a4u, colors_hle_at_803874a4 },
  { 0x803874a8u, colors_hle_at_803874a8 },
  { 0x803874acu, colors_hle_at_803874ac },
  { 0x803876f8u, colors_hle_at_803874ac },
  { 0x803b21c0u, colors_hle_at_803b21c0 },
  { 0x803bf698u, colors_hle_at_803bf698 },
  { 0x803c0508u, colors_hle_at_803c0508 },
  { 0x803c056cu, colors_hle_at_803c056c },
  { 0x803c05b4u, colors_hle_at_803c05b4 },
  { 0x803c1140u, colors_hle_at_803c1140 },
  { 0x803dd758u, colors_hle_at_803dd758 },
  { 0x8041391cu, colors_hle_at_8041391c },
  { 0x804209e8u, colors_hle_at_804209e8 },
  { 0x80439770u, colors_hle_at_80439770 },
  { 0x80441120u, colors_hle_at_80441120 },
  { 0x80441130u, colors_hle_at_80441130 },
  { 0x8044ceb0u, colors_hle_at_8044ceb0 },
  { 0x80454274u, colors_hle_at_80454274 },
  { 0x8057fae0u, colors_hle_at_8057fae0 },
  { 0x80596b90u, colors_hle_at_80596b90 },
  { 0x80596bf0u, colors_hle_at_80596b90 },
  { 0x80597190u, colors_hle_at_80597190 },
  { 0x80597290u, colors_hle_at_80597290 },
  { 0x80598c10u, colors_hle_at_80598c10 },
  { 0x80598c70u, colors_hle_at_80598c70 },
  { 0x80598da0u, colors_hle_at_80598da0 },
  { 0x80598e00u, colors_hle_at_80598c70 },
  { 0x80599070u, colors_hle_at_80599070 },
  { 0x805990c0u, colors_hle_at_805990c0 },
  { 0x805990e0u, colors_hle_at_805990e0 },
  { 0x80599100u, colors_hle_at_80599100 },
  { 0x8059a3f0u, colors_hle_at_8059a3f0 },
  { 0x8059a410u, colors_hle_at_8059a410 },
  { 0x8059a430u, colors_hle_at_8059a430 },
  { 0x805b1910u, colors_hle_at_805b1910 },
  { 0x805be600u, colors_hle_at_805b1910 },
  { 0x805c0020u, colors_hle_at_805c0020 },
  { 0x805c01e0u, colors_hle_at_805c01e0 },
  { 0x805c0590u, colors_hle_at_805c0590 },
  { 0x805c1540u, colors_hle_at_805c1540 },
  { 0x805e3c08u, colors_hle_at_805e3c08 },
  { 0x805e9ce8u, colors_hle_at_805e9ce8 },
  { 0x80063f58u, colors_hle_at_80063f58 },
  { 0x80570370u, colors_hle_at_80570370 },
  { 0x8033b9b0u, colors_hle_at_8033b9b0 },
  { 0x80027d50u, colors_hle_at_80027d50 },
  { 0x8036b8f0u, colors_hle_at_8036b8f0 },
  { 0x8043bc30u, colors_hle_at_8043bc30 },
  { 0x806e5530u, colors_hle_at_806e5530 },
  { 0x805e3b70u, colors_hle_at_805e3b70 },
  { 0x805e3b7cu, colors_hle_at_805e3b7c },
  { 0x805e3788u, colors_hle_at_805e3788 },
  { 0x805e3794u, colors_hle_at_805e3794 },
  { 0x805e37b8u, colors_hle_at_805e37b8 },
  { 0x800216b8u, colors_hle_at_800216b8 },
  { 0x805e37c4u, colors_hle_at_805e37c4 },
  { 0x805e377cu, colors_hle_at_805e377c },
  { 0x8008da8cu, colors_hle_at_8008da8c },
  { 0x80108910u, colors_hle_at_80108910 },
  { 0x8057e4c0u, colors_hle_at_8057e4c0 },
  { 0x80033a44u, colors_hle_at_80033a44 },
  { 0x8008d914u, colors_hle_at_8008d914 },
  { 0x803f2418u, colors_hle_at_803f2418 },
  { 0x8036c450u, colors_hle_at_8036c450 },
  { 0x80344170u, colors_hle_at_80344170 },
  { 0x801f4c78u, colors_hle_at_801f4c78 },
  { 0x800216c8u, colors_hle_at_800216c8 },
  { 0x8033a6d0u, colors_hle_at_8033a6d0 },
  { 0x80188fecu, colors_hle_at_80188fec },
  { 0x8002148cu, colors_hle_at_8002148c },
  { 0x80060180u, colors_hle_at_80060180 },
  { 0x8002e2e4u, colors_hle_at_8002e2e4 },
  { 0x805d45b8u, colors_hle_at_805d45b8 },
  // CRI MWSFD/SFD movie player surface used by CMoviePlayer.
  { 0x806400b8u, colors_hle_movie_calc_work },
  { 0x8064127cu, colors_hle_movie_create },
  { 0x80641d64u, colors_hle_movie_destroy },
  { 0x806437e4u, colors_hle_movie_set_sync_mode },
  { 0x80643528u, colors_hle_movie_set_audio_ch },
  { 0x80643a78u, colors_hle_movie_set_out_vol },
  { 0x80642c0cu, colors_hle_movie_start_fname },
  { 0x80643108u, colors_hle_movie_pause },
  { 0x80642f80u, colors_hle_movie_stop },
  { 0x80643634u, colors_hle_movie_get_stat },
  { 0x806428c0u, colors_hle_movie_get_pa_stat },
  { 0x806439a8u, colors_hle_movie_get_time },
  { 0x8063ce10u, colors_hle_movie_get_frame },
  { 0x8063f3a8u, colors_hle_movie_set_out_size },
  { 0x80645230u, colors_hle_movie_convert_frame },
  { 0x8063d620u, colors_hle_movie_rel_frame },
  { 0x80642030u, colors_hle_movie_init_fx },
  { 0x8064236cu, colors_hle_movie_finish_fx },
};

static void colors_sdk_hle_add(u32 address, ColorsSdkHleHandler fn)
{
  const u32 local = address - COLORS_CHUNK_BASE;
  if (local >= COLORS_CHUNK_SPAN || (local & 3u) != 0u)
    return;
  if (s_sdk_hle_next_id == 65535u)
    return;
  const u16 id = ++s_sdk_hle_next_id;
  s_sdk_hle_handlers[id] = fn;
  const u32 index = local >> 14;
  s_sdk_hle_ids[index][(local & (COLORS_CHUNK_SIZE - 1u)) >> 2] = id;
}

static void colors_sdk_hle_init(void)
{
  if (s_sdk_hle_ready)
    return;
  s_sdk_hle_ready = true;
  for (size_t i = 0; i < sizeof(s_sdk_hle_registry) / sizeof(s_sdk_hle_registry[0]); ++i)
    colors_sdk_hle_add(s_sdk_hle_registry[i].address, s_sdk_hle_registry[i].fn);
  for (size_t i = 0; i < sizeof(s_sdk_hle_linear_registry) / sizeof(s_sdk_hle_linear_registry[0]); ++i)
    colors_sdk_hle_add(s_sdk_hle_linear_registry[i].address, s_sdk_hle_linear_registry[i].fn);
  const char* player_hle = getenv("COLORS_PLAYER_HLE");
  if (!player_hle || !*player_hle ||
      !(player_hle[0] == '0' || player_hle[0] == 'n' || player_hle[0] == 'N' ||
        player_hle[0] == 'f' || player_hle[0] == 'F'))
  {
    for (unsigned i = 0; i < colors_player_hle_entry_count; ++i)
      colors_sdk_hle_add(colors_player_hle_entries[i].address,
                         colors_player_hle_entries[i].fn);
  }
  const char* particle_hle = getenv("COLORS_PARTICLE_HLE");
  if (!particle_hle || !*particle_hle ||
      !(particle_hle[0] == '0' || particle_hle[0] == 'n' || particle_hle[0] == 'N' ||
        particle_hle[0] == 'f' || particle_hle[0] == 'F'))
  {
    for (unsigned i = 0; i < colors_particle_hle_entry_count; ++i)
      colors_sdk_hle_add(colors_particle_hle_entries[i].address,
                         colors_particle_hle_entries[i].fn);
  }
  const char* arc_hle = getenv("COLORS_ARC_HLE");
  if (!arc_hle || !*arc_hle ||
      !(arc_hle[0] == '0' || arc_hle[0] == 'n' || arc_hle[0] == 'N' ||
        arc_hle[0] == 'f' || arc_hle[0] == 'F'))
  {
    for (unsigned i = 0; i < colors_arc_hle_entry_count; ++i)
      colors_sdk_hle_add(colors_arc_hle_entries[i].address,
                         colors_arc_hle_entries[i].fn);
  }
  if (colors_hle_render2d_widescreen_enabled())
  {
    colors_sdk_hle_add(0x805EC60Cu, colors_hle_render2d_805ec60c);
    colors_sdk_hle_add(0x805EC854u, colors_hle_render2d_805ec854);
    colors_sdk_hle_add(0x805EC784u, colors_hle_render2d_805ec784);
    colors_sdk_hle_add(0x805EC964u, colors_hle_render2d_805ec964);
    colors_sdk_hle_add(0x805C4540u, colors_hle_render2d_805c4540);
    colors_sdk_hle_add(0x805C4514u, colors_hle_render2d_805c4514);
    colors_sdk_hle_add(0x8036ED10u, colors_hle_render2d_8036ed10);
  }
}


// Guest function addresses covered by the module's CRI CPK/audio HLE.  Call
// targets are checked here directly so the hot dispatch path does not need a
// per-block host_call hook (chunks otherwise probe it for every block).
// 64 KiB pages from 0x80545000 that can contain HLE entry points:
// page 0/1 = CPK range, page 10 = audio thunks/methods, page 11 = player methods.
static const u8 s_hle_page_mask[12] = {1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2};


static uintptr_t s_chunk_entries[COLORS_CHUNK_COUNT]; // low bits: bit0 SDK HLE, bit1 CPK/audio HLE
static bool s_chunk_fns_ready;

static inline bool colors_ext_hle_call(CPUState* cpu, u32 address)
{
  const u32 off = address - 0x80545000u;
  const u32 page = off >> 16;
  if (page < 12u && s_hle_page_mask[page] != 0u)
  {
    if (off < 0x00011000u)
    {
      cpu->pc = address;
      if (colors_cpk_hle_handle(cpu, address))
      {
        g_batch_slow = 1;
        return true;
      }
    }
    else if (address - 0x805ed000u < 0x00001000u ||
             address - 0x805fd000u < 0x00004000u)
    {
      cpu->pc = address;
      if (colors_audio_hle_handle(cpu, address))
      {
        g_batch_slow = 1;
        return true;
      }
    }
  }
  return false;
}

static inline __attribute__((always_inline)) bool colors_sdk_hle_try(CPUState* cpu, u32 address, u32 offset, u32 index)
{
  const u32 local = offset & (COLORS_CHUNK_SIZE - 1u);
  const u16 id = s_sdk_hle_ids[index][local >> 2];
  if (id == 0u)
    return false;
  ColorsSdkHleHandler fn = s_sdk_hle_handlers[id];
  if (!fn || !fn(cpu))
    return false;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// Called directly from optimized generated chunks for cross-chunk calls whose
// target is an SDK HLE entry.  Returns 0 when not handled (caller falls back
// to the normal dispatch path), 1 when handled and execution can continue in
// the caller, and 2 when the handler handled the call but the current batch
// must return to the chassis (exception / slow marker).
int colors_hle_direct_call(CPUState* cpu, u32 address)
{
  const u32 offset = address - COLORS_CHUNK_BASE;
  if (__builtin_expect(offset < COLORS_CHUNK_SPAN, 1))
  {
    const u32 index = offset >> 14;
    const u16 id = s_sdk_hle_ids[index][(offset & (COLORS_CHUNK_SIZE - 1u)) >> 2];
    if (__builtin_expect(id != 0u, 1))
    {
      ColorsSdkHleHandler fn = s_sdk_hle_handlers[id];
      if (fn && fn(cpu))
      {
        cpu->pc = cpu->lr & ~3u;
        return (cpu->exception != 0u || g_batch_slow != 0) ? 2 : 1;
      }
      return 0;
    }
    return 0;
  }
  if (colors_hle_direct_enabled && address == 0x800043C4u &&
      colors_hle_at_800043c4(cpu))
  {
    cpu->pc = cpu->lr & ~3u;
    return (cpu->exception != 0u || g_batch_slow != 0) ? 2 : 1;
  }
  return 0;
}

static inline bool colors_hle_call(CPUState* cpu, u32 address)
{
  if (g_batch_enabled && g_sdk_hle && address == 0x800043C4u)
  {
    if (colors_hle_at_800043c4(cpu))
    {
      cpu->pc = cpu->lr & ~3u;
      return true;
    }
  }
  return colors_ext_hle_call(cpu, address);
}

static void colors_hooks_install(CPUState* cpu)
{
  g_saved_hooks.external_read = cpu->external_read;
  g_saved_hooks.external_write = cpu->external_write;
  g_saved_hooks.external_read32 = cpu->external_read32;
  g_saved_hooks.external_write32 = cpu->external_write32;
  g_saved_hooks.instruction_fallback = cpu->instruction_fallback;
  if (!g_l1_cache && cpu->external_pointer)
    g_l1_cache = (u8*)cpu->external_pointer(cpu, COLORS_L1_CACHE_BASE, 1u);

  if (g_batch_enabled)
  {
    if (cpu->external_read)
      cpu->external_read = colors_external_read;
    if (cpu->external_write)
      cpu->external_write = colors_external_write;
    if (cpu->external_read32)
      cpu->external_read32 = colors_external_read32;
    if (cpu->external_write32)
      cpu->external_write32 = colors_external_write32;
    if (cpu->instruction_fallback)
      cpu->instruction_fallback = colors_instruction_fallback;
  }
}

static void colors_hooks_ensure(CPUState* cpu)
{
  if (g_hooks_installed)
    return;
  g_hooks_installed = true;
  if (!g_batch_enabled)
    return;
  colors_hooks_install(cpu);
}

static bool colors_range_overlaps(u32 a0, u32 a1, u32 b0, u32 b1)
{
  return a0 < b1 && b0 < a1;
}

static void colors_init_chunk_fns(void)
{
  if (s_chunk_fns_ready)
    return;
  s_chunk_fns_ready = true;
  colors_sdk_hle_init();
  for (u32 i = 0; i < COLORS_CHUNK_COUNT; ++i)
  {
    const u32 base = COLORS_CHUNK_BASE + i * COLORS_CHUNK_SIZE;
    const u16* ids = s_sdk_hle_ids[i];
    u16 any = 0;
    for (u32 k = 0; k < COLORS_CHUNK_SIZE / 4u; ++k)
      any |= ids[k];
    uintptr_t flags = any != 0u ? 1u : 0u;
    if (colors_range_overlaps(base, base + COLORS_CHUNK_SIZE, 0x80545000u, 0x80556000u) ||
        colors_range_overlaps(base, base + COLORS_CHUNK_SIZE, 0x805ed000u, 0x805ee000u) ||
        colors_range_overlaps(base, base + COLORS_CHUNK_SIZE, 0x805fd000u, 0x80601000u))
      flags |= 2u;
    s_chunk_entries[i] = flags;
  }
}

static inline int colors_dispatch_block(CPUState* ctx, u32 address)
{
  ctx->pc = address;
  if (dolrecomp_call(ctx, address))
    return 1;
  if (address < ctx->ram_size)
  {
    const u32 alias = address | GC_RAM_BASE;
    if (alias != address)
    {
      ctx->pc = alias;
      if (dolrecomp_call(ctx, alias))
        return 1;
    }
  }
  ctx->pc = address;
  return 0;
}

static inline __attribute__((always_inline)) int colors_run_block_impl(CPUState* ctx, u32 address)
{
  const u32 offset = address - COLORS_CHUNK_BASE;
  if (offset < COLORS_CHUNK_SPAN && (offset & 3u) == 0u)
  {
    const u32 index = offset >> 14;
    const uintptr_t entry = s_chunk_entries[index];
    const u8 flags = (u8)entry & 3u;
    if (flags != 0u)
    {
      if ((flags & 1u) != 0u &&
          colors_sdk_hle_try(ctx, address, offset, index))
        return 1;
      if ((flags & 2u) != 0u && colors_ext_hle_call(ctx, address))
        return 1;
    }
    ctx->pc = address;
    if (!dolrecomp_call(ctx, address))
      return 0;
    return 1;
  }
  if (colors_hle_call(ctx, address))
    return 1;
  return colors_dispatch_block(ctx, address);
}

// --------------------------------------------------------------------------
// Batched dispatch.
// --------------------------------------------------------------------------

static int colors_batched_dispatch(CPUState* ctx, u32 address)
{
  static CPUState* s_arena_cpu;
  static const void* s_arena_ram;
  static const void* s_arena_exram;
  static u32 s_arena_rs, s_arena_xs;
  if (__builtin_expect(s_arena_cpu != ctx || s_arena_ram != (const void*)ctx->ram ||
                       s_arena_exram != (const void*)ctx->exram ||
                       s_arena_rs != ctx->ram_size || s_arena_xs != ctx->exram_size, 0))
  {
    ppc_set_fastmem_arena(ctx->ram, ctx->exram, ctx->ram_size, ctx->exram_size);
    s_arena_cpu = ctx;
    s_arena_ram = ctx->ram;
    s_arena_exram = ctx->exram;
    s_arena_rs = ctx->ram_size;
    s_arena_xs = ctx->exram_size;
  }
  if (!g_template_dispatch)
    return 0;
  g_current_cpu = ctx;
  colors_audio_hle_tick(ctx);
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_resume(ctx, address);
  if (!g_batch_enabled)
  {
    colors_hooks_ensure(ctx);
    return colors_run_block_impl(ctx, address);
  }

  const s64 start = ctx->downcount;
  const u64 start_tb = ctx->timebase;
  const s64 budget = g_batch_cycles;
  const u32 max_blocks = g_batch_blocks;
  const u32 idle_pc = g_idle_pc;
  u32 pc = address;
  u32 blocks = 0;
  s64 spent = 0;
  int ran = 0;

  g_batch_slow = 0;
  colors_hooks_ensure(ctx);
  s_batch_tb_base = start_tb;
  s_batch_dc_base = budget;
  s_batch_active = 1;

  // Keep one running credit for the whole slice: generated loop back-edges
  // yield to this loop once the absolute -256 threshold is crossed, so a
  // long-running guest loop no longer needs to be re-entered every 2K cycles.
  ctx->downcount = budget;
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_sync(ctx);
  while (blocks < max_blocks)
  {
    const s64 before = ctx->downcount;
    const int hl = __builtin_expect(pc == COLORS_RENDER_HLE_ENTRY, 0)
                       ? colors_render_hle_dispatch_enter(ctx, pc)
                       : 0;
    int ok;
    if (hl == 1)
    {
      ok = 1;
    }
    else
    {
      ok = colors_run_block_impl(ctx, pc);
      if (hl == 2)
        colors_render_hle_guest_end(ctx, pc, false);
    }
    const s64 delta = before - ctx->downcount;
    spent += delta;
    if (!ok)
      break;
    ran = 1;
    ++blocks;
    if (__builtin_expect(colors_render_hle_capturing, 0))
      colors_render_hle_poll(ctx);

    // Stop at the kernel idle loop's post-reschedule PC so the chassis can
    // fast-forward the idle spin via CoreTiming::Idle() instead of emulating
    // it for the rest of the slice.
    if (idle_pc != 0 && ctx->pc == idle_pc)
      break;

    // Stop before the chassis loses the ability to see a state change.
    if (ctx->exception || g_batch_slow)
    {
      if (__builtin_expect(colors_render_hle_capturing, 0))
        colors_render_hle_poll(ctx);
      break;
    }
    // The chassis flushes ctx->downcount into ppc.downcount once per call;
    // keep the slice short so external-interrupt and timing latency stay
    // close to the per-block baseline.
    if (spent >= budget)
      break;
    if (ctx->pc == 0)
      break;
    pc = ctx->pc;
  }
  if (__builtin_expect(colors_render_hle_capturing, 0))
    colors_render_hle_batch_end(ctx);
  ctx->downcount = start - spent;
  // The chassis adds the returned charge to ctx->timebase; keep that single
  // source of truth while still letting guest timebase reads advance within
  // long batches (handlers/mftb compute it from the batch base on demand).
  s_batch_active = 0;
  ctx->timebase = start_tb;
  colors_hle_gx_flush(ctx);
  return ran;
}

// --------------------------------------------------------------------------
// Configuration.
// --------------------------------------------------------------------------

static bool colors_env_disabled(const char* name)
{
  const char* value = getenv(name);
  if (!value || !*value)
    return false;
  return value[0] == '0' || value[0] == 'n' || value[0] == 'N' ||
         value[0] == 'f' || value[0] == 'F';
}

static long colors_env_long(const char* name, long fallback, long minimum,
                            long maximum)
{
  const char* value = getenv(name);
  if (!value || !*value)
    return fallback;

  char* end = NULL;
  const long parsed = strtol(value, &end, 0);
  if (end == value)
    return fallback;
  if (parsed < minimum)
    return minimum;
  if (parsed > maximum)
    return maximum;
  return parsed;
}

static bool colors_batch_should_enable(const StaticRecompModuleDesc* base)
{
  if (colors_env_disabled("COLORS_BATCH_DISPATCH"))
    return false;
  // Tracing and event sampling are defined per dispatch; batching would
  // silently change what they record.
  const char* trace = getenv("STATICRECOMP_TRACE_FILE");
  if (trace && *trace)
    return false;
  if (getenv("STATICRECOMP_DISPATCH_SAMPLES"))
    return false;
  // Addresses forced onto the interpreter must be gated out by the chassis
  // before dispatch.  Honour the environment-configured list; the equivalent
  // Dolphin config key is not visible to the module, so the opt-out switch
  // remains the escape hatch for that case.
  const char* forced_fallback = getenv("STATICRECOMP_FALLBACK_RANGES");
  if (forced_fallback && *forced_fallback)
    return false;
  // The differential verifier snapshots and replays a single dispatch; it has
  // no way to shadow a multi-block batch faithfully (and its mid-run checks
  // already hit long-standing entry-state artifacts).  Keep its one-block
  // contract intact so its reports stay meaningful.  This matches the
  // runtime's own enable check: unset, empty or leading '0' mean disabled.
  const char* lockstep = getenv("STATICRECOMP_LOCKSTEP");
  if (lockstep && lockstep[0] != '0' && lockstep[0] != '\0')
    return false;
  (void)base;
  return true;
}

static void colors_batch_init(const StaticRecompModuleDesc* base)
{
  colors_resolve_runtime_hooks();
  g_template_dispatch = base->dispatch;
  g_batch_cycles = colors_env_long("COLORS_BATCH_CYCLES",
                                   COLORS_BATCH_CYCLES_DEFAULT,
                                   COLORS_BATCH_CYCLES_MIN,
                                   COLORS_BATCH_CYCLES_MAX);
  g_batch_blocks = (u32)colors_env_long("COLORS_BATCH_BLOCKS",
                                        COLORS_BATCH_BLOCKS_DEFAULT,
                                        COLORS_BATCH_BLOCKS_MIN,
                                        COLORS_BATCH_BLOCKS_MAX);
  g_idle_pc = (u32)colors_env_long("COLORS_IDLE_PC", 0, 0, 0xFFFFFFFFl);
  g_batch_gx = !colors_env_disabled("COLORS_BATCH_GX");
  g_sdk_hle = !colors_env_disabled("COLORS_SDK_HLE");
  g_batch_enabled = colors_batch_should_enable(base);
  colors_hle_direct_enabled = (g_batch_enabled && g_sdk_hle) ? 1 : 0;
  colors_render_hle_set_gx_emitter(colors_render_hle_emit_gx);
  colors_render_hle_init(colors_hle_direct_enabled && g_batch_gx);
  if (!g_batch_enabled || !g_sdk_hle)
  {
    memset(s_sdk_hle_ids, 0, sizeof(s_sdk_hle_ids));
    for (u32 i = 0; i < COLORS_CHUNK_COUNT; ++i)
      s_chunk_entries[i] &= ~(uintptr_t)1u;
  }
}

COLORS_MODULE_EXPORT const StaticRecompModuleDesc* staticrecomp_get_module(void)
{
  static StaticRecompModuleDesc s_desc;
  static int s_initialised;

  if (!s_initialised)
  {
    const StaticRecompModuleDesc* base = colors_template_get_module();
    s_desc = *base;
    colors_init_chunk_fns();
    colors_batch_init(base);
    s_desc.dispatch = colors_batched_dispatch;
    s_initialised = 1;
  }
  return &s_desc;
}
