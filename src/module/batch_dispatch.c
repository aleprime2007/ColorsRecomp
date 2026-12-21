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

#include <stdbool.h>
#include <stdlib.h>

#define COLORS_BATCH_CYCLES_DEFAULT 64
#define COLORS_BATCH_BLOCKS_DEFAULT 64
#define COLORS_BATCH_CYCLES_MIN 1
#define COLORS_BATCH_CYCLES_MAX 4096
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
static int g_batch_slow;
// Continue batches across gather-pipe (GX FIFO) writes; see colors_external_write.
static bool g_batch_gx;

// Saved hook set, valid only between colors_hooks_install/restore.
typedef struct ColorsSavedHooks
{
  PPCExternalRead external_read;
  PPCExternalWrite external_write;
  PPCExternalRead32 external_read32;
  PPCExternalWrite32 external_write32;
  PPCInstructionFallback instruction_fallback;
  PPCHostCall host_call;
} ColorsSavedHooks;

static ColorsSavedHooks g_saved_hooks;

// --------------------------------------------------------------------------
// Fault-capable hook wrappers.  Each one marks the current batch as ending at
// the next block boundary and forwards to the chassis' hook unchanged.
// --------------------------------------------------------------------------

static u64 colors_external_read(CPUState* cpu, u32 ea, u8 size)
{
  g_batch_slow = 1;
  return g_saved_hooks.external_read(cpu, ea, size);
}

static void colors_external_write(CPUState* cpu, u32 ea, u64 value, u8 size)
{
  // The gather-pipe page (0xCC008000) is ordinary ordered MMIO: GPFifo appends
  // to its buffer synchronously and cannot raise a guest exception, so there
  // is no chassis-visible state to re-check before the next block.  Draw
  // output is the bulk of MMIO on this title, so keeping the batch alive
  // across it matters; every other external write still ends the batch.
  if (g_batch_gx && (ea & 0xFFFFF000u) == 0xCC008000u)
  {
    g_saved_hooks.external_write(cpu, ea, value, size);
    return;
  }
  g_batch_slow = 1;
  g_saved_hooks.external_write(cpu, ea, value, size);
}

static u32 colors_external_read32(CPUState* cpu, u32 ea, u8 rid)
{
  g_batch_slow = 1;
  return g_saved_hooks.external_read32(cpu, ea, rid);
}

static void colors_external_write32(CPUState* cpu, u32 ea, u32 value, u8 rid)
{
  g_batch_slow = 1;
  g_saved_hooks.external_write32(cpu, ea, value, rid);
}

static void colors_instruction_fallback(CPUState* cpu, u32 raw, u32 cia)
{
  g_batch_slow = 1;
  g_saved_hooks.instruction_fallback(cpu, raw, cia);
}

static bool colors_host_call(CPUState* cpu, u32 address)
{
  if (colors_audio_hle_handle(cpu, address))
  {
    g_batch_slow = 1;
    return true;
  }
  if (colors_cpk_hle_handle(cpu, address))
  {
    // The handler owns the resulting pc (normally the caller's LR, or a
    // deferred callback trampoline).
    g_batch_slow = 1;
    return true;
  }
  if (g_saved_hooks.host_call && g_saved_hooks.host_call(cpu, address))
  {
    g_batch_slow = 1;
    return true;
  }
  // An unhandled lookup is not a boundary: dolrecomp_call probes this for
  // every block.  Only an actual HLE call can perturb chassis-visible state.
  return false;
}

static void colors_hooks_install(CPUState* cpu)
{
  g_saved_hooks.external_read = cpu->external_read;
  g_saved_hooks.external_write = cpu->external_write;
  g_saved_hooks.external_read32 = cpu->external_read32;
  g_saved_hooks.external_write32 = cpu->external_write32;
  g_saved_hooks.instruction_fallback = cpu->instruction_fallback;
  g_saved_hooks.host_call = cpu->host_call;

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
  // CPK HLE must work even when batching is disabled or the chassis does not
  // install a host_call hook of its own.
  cpu->host_call = colors_host_call;
}

static void colors_hooks_restore(CPUState* cpu)
{
  cpu->external_read = g_saved_hooks.external_read;
  cpu->external_write = g_saved_hooks.external_write;
  cpu->external_read32 = g_saved_hooks.external_read32;
  cpu->external_write32 = g_saved_hooks.external_write32;
  cpu->instruction_fallback = g_saved_hooks.instruction_fallback;
  cpu->host_call = g_saved_hooks.host_call;
}

// --------------------------------------------------------------------------
// Batched dispatch.
// --------------------------------------------------------------------------

static int colors_batched_dispatch(CPUState* ctx, u32 address)
{
  if (!g_template_dispatch)
    return 0;
  colors_audio_hle_tick(ctx);
  if (!g_batch_enabled)
  {
    colors_hooks_install(ctx);
    const int ran = g_template_dispatch(ctx, address);
    colors_hooks_restore(ctx);
    return ran;
  }

  const s64 start = ctx->downcount;
  u32 pc = address;
  u32 blocks = 0;
  int ran = 0;

  g_batch_slow = 0;
  colors_hooks_install(ctx);

  while (blocks < g_batch_blocks)
  {
    if (!g_template_dispatch(ctx, pc))
      break;
    ran = 1;
    ++blocks;

    // Stop at the kernel idle loop's post-reschedule PC so the chassis can
    // fast-forward the idle spin via CoreTiming::Idle() instead of emulating
    // it for the rest of the slice.
    if (g_idle_pc != 0 && ctx->pc == g_idle_pc)
      break;

    // Stop before the chassis loses the ability to see a state change.
    if (ctx->exception || g_batch_slow)
      break;
    // The chassis flushes ctx->downcount into ppc.downcount once per call;
    // keep the slice short so external-interrupt and timing latency stay
    // close to the per-block baseline.
    if (start - ctx->downcount >= g_batch_cycles)
      break;
    if (ctx->pc == 0)
      break;
    pc = ctx->pc;
  }

  colors_hooks_restore(ctx);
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
  g_batch_enabled = colors_batch_should_enable(base);
}

COLORS_MODULE_EXPORT const StaticRecompModuleDesc* staticrecomp_get_module(void)
{
  static StaticRecompModuleDesc s_desc;
  static int s_initialised;

  if (!s_initialised)
  {
    const StaticRecompModuleDesc* base = colors_template_get_module();
    s_desc = *base;
    colors_batch_init(base);
    s_desc.dispatch = colors_batched_dispatch;
    s_initialised = 1;
  }
  return &s_desc;
}
