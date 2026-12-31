// ColorsRecomp: native HLE for player physics, states and flags.

#include "player_hle.h"
#include "hle_support.h"

#include <string.h>

static inline u32 ph_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static inline void ph_put_be32(u8* p, u32 v)
{
  p[0] = (u8)(v >> 24);
  p[1] = (u8)(v >> 16);
  p[2] = (u8)(v >> 8);
  p[3] = (u8)v;
}

static inline bool ph_read32(CPUState* cpu, u32 addr, u32* out)
{
  const u8* p = colors_hle_guest_ptr(cpu, addr, 4u);
  if (!p)
    return false;
  *out = ph_be32(p);
  return true;
}

static inline bool ph_write32(CPUState* cpu, u32 addr, u32 value)
{
  u8* p = colors_hle_guest_ptr(cpu, addr, 4u);
  if (!p)
    return false;
  ph_put_be32(p, value);
  return true;
}

static inline bool ph_write8(CPUState* cpu, u32 addr, u8 value)
{
  u8* p = colors_hle_guest_ptr(cpu, addr, 1u);
  if (!p)
    return false;
  *p = value;
  return true;
}

static inline f64 ph_lfs_to_f64(u32 bits)
{
  return f64_value(convert_to_double(bits));
}

static inline u32 ph_stfs_from_f64(f64 value)
{
  return convert_to_single(f64_bits(value));
}

static inline u32 ph_psq_roundtrip_bits(u32 bits)
{
  // PSQ format-0 stores flush single-precision subnormals to signed zero.
  if ((bits & 0x7F800000u) != 0u)
    return bits;
  return bits & 0x80000000u;
}

static inline bool ph_fp_ok(CPUState* cpu)
{
  return !g_ppc_lazy_fp_enabled || (cpu->msr & PPC_MSR_FP) != 0u;
}

static inline bool ph_load_f32(CPUState* cpu, u32 addr, u8 fpr)
{
  if ((addr & 3u) != 0u)
    return false;
  u32 bits;
  if (!ph_read32(cpu, addr, &bits))
    return false;
  const f64 value = ph_lfs_to_f64(bits);
  cpu->fpr[fpr] = value;
  cpu->ps1[fpr] = value;
  return true;
}

static inline bool ph_store_f32(CPUState* cpu, u32 addr, u8 fpr)
{
  if ((addr & 3u) != 0u)
    return false;
  return ph_write32(cpu, addr, ph_stfs_from_f64(cpu->fpr[fpr]));
}

static inline bool ph_load_ptr_field(CPUState* cpu, u32 base, u32 off, u32* out)
{
  return ph_read32(cpu, base + off, out);
}

// The result screen runs a fresh Player3DNormal actor in an otherwise normal
// action state machine, so CStateResultPose is not necessarily entered there.
// Track the result-screen lifecycle from the player state machine instead:
// CStateGoal (state 59) marks the end of the stage, the next Player3DNormal
// constructed is the result-screen actor, and a new player outside that
// transition is a normal gameplay actor.
static bool g_ph_result_screen_active;
static bool g_ph_result_pending;

void colors_player_hle_set_result_screen(bool active)
{
  g_ph_result_screen_active = active;
}

bool colors_player_hle_result_screen_active(void)
{
  return g_ph_result_screen_active;
}

static bool ph_result_state_enter(CPUState* cpu)
{
  (void)cpu;
  g_ph_result_screen_active = true;
  // Let the original CStateResultPose initializer run after noting the state.
  return false;
}

// 0x80033878: CStateGOC::SetState.  State 59 (CStateGoal) is entered when the
// stage goal is reached just before the result actor is built; state 61
// (CStateStartEventWait) starts a fresh gameplay stage.
static bool ph_track_player_state(CPUState* cpu)
{
  const u32 state_id = cpu->gpr[4];
  if (state_id == 59u)
  {
    g_ph_result_pending = true;
  }
  else if (state_id == 60u)
  {
    g_ph_result_screen_active = true;
  }
  else if (state_id == 61u)
  {
    g_ph_result_pending = false;
    g_ph_result_screen_active = false;
  }
  return false;
}

// 0x80055884: Player3DNormal constructor.  The actor constructed right after
// CStateGoal is the result-screen actor; any other actor is gameplay.
static bool ph_track_player_ctor(CPUState* cpu)
{
  (void)cpu;
  g_ph_result_screen_active = g_ph_result_pending;
  g_ph_result_pending = false;
  return false;
}

// The result-screen input component is at actor +0x54 -> owner, owner +0x88.
// It stores the local movement axes at +0x0c (screen left/right stick) and
// +0x10 (screen forward/back stick).  Zero the forward/back axis at the source
// so movement stays on the screen-horizontal plane for every stage, regardless
// of the diorama's world orientation.
static void ph_zero_result_forward_input(CPUState* cpu, u32 actor)
{
  u32 owner = 0;
  if (!ph_read32(cpu, actor + 0x54u, &owner) || owner == 0u)
    return;
  u32 input = 0;
  if (!ph_read32(cpu, owner + 0x88u, &input) || input == 0u)
    return;
  ph_write32(cpu, input + 0x10u, 0u);
}

// 0x80056f30: movement input calculation.  Filter the forward/back stick axis
// before the original transform runs.
static bool ph_result_input_filter(CPUState* cpu)
{
  if (g_ph_result_screen_active)
    ph_zero_result_forward_input(cpu, cpu->gpr[4]);
  return false;
}

// 0x80052f54: posture += input vector.  Keep the original paired-single vector
// add path untouched.
static bool ph_80052f54(CPUState* cpu)
{
  if (g_ph_result_screen_active)
    ph_zero_result_forward_input(cpu, cpu->gpr[3]);
  return false;
}

// ---------------------------------------------------------------------------
// Player base flag methods (flags at +0x60).
// ---------------------------------------------------------------------------

static bool ph_flag_set_cond(CPUState* cpu, u32 mask)
{
  const u32 base = cpu->gpr[3];
  u32 flags;
  if (!ph_read32(cpu, base + 0x60u, &flags))
    return false;
  if (cpu->gpr[4] != 0u)
    flags |= mask;
  else
    flags &= ~mask;
  if (!ph_write32(cpu, base + 0x60u, flags))
    return false;
  cpu->downcount -= 7;
  return true;
}

static bool ph_flag_set(CPUState* cpu, u32 mask)
{
  const u32 base = cpu->gpr[3];
  u32 flags;
  if (!ph_read32(cpu, base + 0x60u, &flags) ||
      !ph_write32(cpu, base + 0x60u, flags | mask))
    return false;
  cpu->downcount -= 6;
  return true;
}

static bool ph_flag_get(CPUState* cpu, u32 mask)
{
  u32 flags;
  if (!ph_read32(cpu, cpu->gpr[3] + 0x60u, &flags))
    return false;
  cpu->gpr[3] = (flags & mask) != 0u ? 1u : 0u;
  cpu->downcount -= 6;
  return true;
}

static bool ph_8002e07c(CPUState* cpu) { return ph_flag_set_cond(cpu, 1u); }
static bool ph_8002e0a4(CPUState* cpu) { return ph_flag_get(cpu, 1u); }
static bool ph_8002e0b0(CPUState* cpu) { return ph_flag_set(cpu, 2u); }
static bool ph_8002e0c0(CPUState* cpu) { return ph_flag_get(cpu, 2u); }
static bool ph_8002e0cc(CPUState* cpu) { return ph_flag_set(cpu, 8u); }
static bool ph_8002e0dc(CPUState* cpu) { return ph_flag_get(cpu, 8u); }

static bool ph_8002e0e8(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  if (!ph_store_f32(cpu, cpu->gpr[3] + 0x0cu, 1u))
    return false;
  cpu->downcount -= 6;
  return true;
}

static bool ph_8002e020(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  if (!ph_load_f32(cpu, cpu->gpr[3] + 0x0cu, 1u))
    return false;
  cpu->downcount -= 6;
  return true;
}

// ---------------------------------------------------------------------------
// Player3DNormal small virtual helpers.
// ---------------------------------------------------------------------------

static bool ph_copy_words(CPUState* cpu, u32 dst, u32 src, u32 words,
                          bool psq_store)
{
  if (((dst | src) & 3u) != 0u)
    return false;
  if (psq_store &&
      ((cpu->hid2 & PPC_HID2_LSQE) == 0u ||
       ((cpu->gqr[0] >> 16) & 7u) != 0u || (cpu->gqr[0] & 7u) != 0u))
    return false;
  const u8* s = colors_hle_guest_ptr(cpu, src, words * 4u);
  u8* d = colors_hle_guest_ptr(cpu, dst, words * 4u);
  if (!s || !d)
    return false;
  u32 vals[8];
  if (words > 8u)
    return false;
  for (u32 i = 0; i < words; ++i)
    vals[i] = ph_be32(s + i * 4u);
  for (u32 i = 0; i < words; ++i)
  {
    u32 bits = vals[i];
    if (psq_store)
      bits = ph_psq_roundtrip_bits(bits);
    ph_put_be32(d + i * 4u, bits);
  }
  return true;
}

static bool ph_80029714(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  const u32 base = cpu->gpr[3];
  if (!ph_load_f32(cpu, cpu->gpr[2] + (u32)(s32)(-32328), 0u) ||
      !ph_write8(cpu, base + 0xb8u, 1u) ||
      !ph_store_f32(cpu, base + 0xbcu, 0u))
    return false;
  cpu->downcount -= 7;
  return true;
}

static bool ph_80029728(CPUState* cpu)
{
  if (!ph_write8(cpu, cpu->gpr[3] + 0xb8u, 0u))
    return false;
  cpu->downcount -= 6;
  return true;
}

static bool ph_80029734(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  if (!ph_copy_words(cpu, cpu->gpr[3] + 100u, cpu->gpr[4], 5u, false))
    return false;
  cpu->downcount -= 10;
  return true;
}

static bool ph_80029760(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  if (!ph_copy_words(cpu, cpu->gpr[3] + 120u, cpu->gpr[4], 3u, false))
    return false;
  cpu->downcount -= 8;
  return true;
}

static bool ph_ret0(CPUState* cpu)
{
  cpu->gpr[3] = 0u;
  cpu->downcount -= 4;
  return true;
}

static bool ph_ret(CPUState* cpu)
{
  cpu->downcount -= 4;
  return true;
}

static bool ph_nop_leaf(CPUState* cpu)
{
  cpu->downcount -= 1;
  return true;
}

static bool ph_const_leaf(CPUState* cpu, u32 value)
{
  cpu->gpr[3] = value;
  cpu->downcount -= 2;
  return true;
}

static bool ph_direct_get(CPUState* cpu, u32 off)
{
  u32 value;
  if (!ph_read32(cpu, cpu->gpr[3] + off, &value))
    return false;
  cpu->gpr[3] = value;
  cpu->downcount -= 2;
  return true;
}


// ---------------------------------------------------------------------------
// CStateGOC field getters.  +0x28 points at the state owner (player), while
// +0x20/+0x30/+0x38 are direct slots on the state component.
// ---------------------------------------------------------------------------

static bool ph_state_owner_get(CPUState* cpu, u32 off)
{
  u32 value;
  if (!ph_load_ptr_field(cpu, cpu->gpr[3], 0x28u, &value) ||
      !ph_read32(cpu, value + off, &value))
    return false;
  cpu->gpr[3] = value;
  cpu->downcount -= 8;
  return true;
}

static bool ph_80033a24(CPUState* cpu) { return ph_state_owner_get(cpu, 0x88u); }
static bool ph_80033a30(CPUState* cpu) { return ph_state_owner_get(cpu, 0x84u); }
static bool ph_80033a8c(CPUState* cpu) { return ph_state_owner_get(cpu, 0x90u); }
static bool ph_80033a98(CPUState* cpu)
{
  u32 value;
  if (!ph_read32(cpu, cpu->gpr[3] + 0x20u, &value))
    return false;
  cpu->gpr[3] = value;
  cpu->downcount -= 6;
  return true;
}
static bool ph_80033aa0(CPUState* cpu)
{
  u32 value;
  if (!ph_read32(cpu, cpu->gpr[3] + 0x38u, &value))
    return false;
  cpu->gpr[3] = value;
  cpu->downcount -= 6;
  return true;
}
static bool ph_80033aa8(CPUState* cpu) { return ph_state_owner_get(cpu, 0x60u); }
static bool ph_80033ab0(CPUState* cpu) { return ph_state_owner_get(cpu, 0x68u); }
static bool ph_80033ab8(CPUState* cpu) { return ph_state_owner_get(cpu, 0x64u); }
static bool ph_80033ac8(CPUState* cpu) { return ph_state_owner_get(cpu, 0x6cu); }
static bool ph_80033b0c(CPUState* cpu) { return ph_state_owner_get(cpu, 0x34u); }
static bool ph_80033b18(CPUState* cpu) { return ph_state_owner_get(cpu, 0x0cu); }

static bool ph_80033a50(CPUState* cpu)
{
  u32 value;
  if (!ph_load_ptr_field(cpu, cpu->gpr[3], 0x28u, &value) ||
      !ph_read32(cpu, value + 0x8cu, &value) ||
      !ph_read32(cpu, value + 0x84u, &value))
    return false;
  cpu->gpr[3] = value;
  cpu->downcount -= 12;
  return true;
}

static bool ph_80033afc(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  u32 value;
  if (!ph_load_ptr_field(cpu, cpu->gpr[3], 0x28u, &value) ||
      !ph_read32(cpu, value + 0x8cu, &value) ||
      !ph_load_f32(cpu, value + 0x34u, 1u))
    return false;
  cpu->downcount -= 12;
  return true;
}

static bool ph_8002e0f0(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  if (!ph_copy_words(cpu, cpu->gpr[3] + 0x10u, cpu->gpr[4], 3u, true) ||
      !ph_copy_words(cpu, cpu->gpr[3] + 0x1cu, cpu->gpr[5], 3u, true) ||
      !ph_copy_words(cpu, cpu->gpr[3] + 0x28u, cpu->gpr[6], 3u, true))
    return false;
  cpu->downcount -= 14;
  return true;
}

static bool ph_8002e028(CPUState* cpu)
{
  if (!ph_fp_ok(cpu))
    return false;
  if (!ph_copy_words(cpu, cpu->gpr[4], cpu->gpr[3] + 0x10u, 3u, true) ||
      !ph_copy_words(cpu, cpu->gpr[5], cpu->gpr[3] + 0x1cu, 3u, true) ||
      !ph_copy_words(cpu, cpu->gpr[6], cpu->gpr[3] + 0x28u, 3u, true))
    return false;
  cpu->downcount -= 14;
  return true;
}

static bool ph_80029b90(CPUState* cpu) { return ph_direct_get(cpu, 0u); }
static bool ph_80029b98(CPUState* cpu) { return ph_direct_get(cpu, 0u); }
static bool ph_8002aadc(CPUState* cpu) { return ph_direct_get(cpu, 0u); }
static bool ph_8003015c(CPUState* cpu) { return ph_direct_get(cpu, 4u); }
static bool ph_80030324(CPUState* cpu) { return ph_direct_get(cpu, 0u); }
static bool ph_80033a3c(CPUState* cpu) { return ph_direct_get(cpu, 0x30u); }

static bool ph_8002aab8_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002b330_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002bb94_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002cb30_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002cc00_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002cc54_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002cca8_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002d364_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_8002d548_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_80032b00_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_80032b04_nop(CPUState* cpu) { return ph_nop_leaf(cpu); }
static bool ph_ret0_leaf(CPUState* cpu) { return ph_const_leaf(cpu, 0u); }
static bool ph_ret1_leaf(CPUState* cpu) { return ph_const_leaf(cpu, 1u); }
static bool ph_retm1_leaf(CPUState* cpu) { return ph_const_leaf(cpu, 0xFFFFFFFFu); }
// lis 0x80760000 followed by a negative addi; e.g. -25112 -> 0x80759DE8.
static bool ph_800326f4(CPUState* cpu) { return ph_const_leaf(cpu, 0x80759de8u); }
static bool ph_80032700(CPUState* cpu) { return ph_const_leaf(cpu, 0x80759df4u); }
static bool ph_8003270c(CPUState* cpu) { return ph_const_leaf(cpu, 0x80759e08u); }
static bool ph_80032718(CPUState* cpu) { return ph_const_leaf(cpu, 0x80759e14u); }
static bool ph_8003272c(CPUState* cpu) { return ph_const_leaf(cpu, 0x80759e28u); }
static bool ph_80032740(CPUState* cpu)
{
  cpu->gpr[3] = cpu->gpr[13] + (u32)(s32)(-32660);
  cpu->downcount -= 1;
  return true;
}
static bool ph_80032748(CPUState* cpu) { return ph_const_leaf(cpu, 0x80759e38u); }
static bool ph_80032754(CPUState* cpu) { return ph_const_leaf(cpu, 0x80759e48u); }

const ColorsPlayerHleEntry colors_player_hle_entries[] = {
  { 0x8003219cu, ph_result_state_enter },
  { 0x80033878u, ph_track_player_state },
  { 0x80055884u, ph_track_player_ctor },
  { 0x80052f54u, ph_80052f54 },
  { 0x80056f30u, ph_result_input_filter },
  { 0x8002e020u, ph_8002e020 },
  { 0x8002e07cu, ph_8002e07c },
  { 0x8002e0a4u, ph_8002e0a4 },
  { 0x8002e0b0u, ph_8002e0b0 },
  { 0x8002e0c0u, ph_8002e0c0 },
  { 0x8002e0ccu, ph_8002e0cc },
  { 0x8002e0dcu, ph_8002e0dc },
  { 0x8002e0e8u, ph_8002e0e8 },
  { 0x8002e0f0u, ph_8002e0f0 },
  { 0x80029714u, ph_80029714 },
  { 0x80029728u, ph_80029728 },
  { 0x80029734u, ph_80029734 },
  { 0x80029760u, ph_80029760 },
  { 0x80029b7cu, ph_ret },
  { 0x80029b80u, ph_ret0 },
  { 0x80029b88u, ph_ret },
  { 0x80029b8cu, ph_ret },
  { 0x80033a24u, ph_80033a24 },
  { 0x80033a30u, ph_80033a30 },
  { 0x80033a50u, ph_80033a50 },
  { 0x80033a8cu, ph_80033a8c },
  { 0x80033a98u, ph_80033a98 },
  { 0x80033aa0u, ph_80033aa0 },
  { 0x80033aa8u, ph_80033aa8 },
  { 0x80033ab0u, ph_80033ab0 },
  { 0x80033ab8u, ph_80033ab8 },
  { 0x80033ac8u, ph_80033ac8 },
  { 0x80033afcu, ph_80033afc },
  { 0x80033b0cu, ph_80033b0c },
  { 0x80033b18u, ph_80033b18 },
  { 0x8002e028u, ph_8002e028 },
  { 0x80029b90u, ph_80029b90 },
  { 0x80029b98u, ph_80029b98 },
  { 0x8002aadcu, ph_8002aadc },
  { 0x8003015cu, ph_8003015c },
  { 0x80030324u, ph_80030324 },
  { 0x80033a3cu, ph_80033a3c },
  { 0x8002aab8u, ph_8002aab8_nop },
  { 0x8002b330u, ph_8002b330_nop },
  { 0x8002bb94u, ph_8002bb94_nop },
  { 0x8002cb30u, ph_8002cb30_nop },
  { 0x8002cc00u, ph_8002cc00_nop },
  { 0x8002cc54u, ph_8002cc54_nop },
  { 0x8002cca8u, ph_8002cca8_nop },
  { 0x8002d364u, ph_8002d364_nop },
  { 0x8002d3c0u, ph_8002d364_nop },
  { 0x8002d548u, ph_8002d548_nop },
  { 0x80032b00u, ph_80032b00_nop },
  { 0x80032b04u, ph_80032b04_nop },
  { 0x80032b08u, ph_ret0_leaf },
  { 0x80032b10u, ph_ret0_leaf },
  { 0x80024448u, ph_ret0_leaf },
  { 0x80032724u, ph_ret1_leaf },
  { 0x80032738u, ph_ret1_leaf },
  { 0x80032760u, ph_ret0_leaf },
  { 0x80032768u, ph_retm1_leaf },
  { 0x800326f4u, ph_800326f4 },
  { 0x80032700u, ph_80032700 },
  { 0x8003270cu, ph_8003270c },
  { 0x80032718u, ph_80032718 },
  { 0x8003272cu, ph_8003272c },
  { 0x80032740u, ph_80032740 },
  { 0x80032748u, ph_80032748 },
  { 0x80032754u, ph_80032754 },
};
const unsigned colors_player_hle_entry_count =
    (unsigned)(sizeof(colors_player_hle_entries) / sizeof(colors_player_hle_entries[0]));
