// ColorsRecomp: native HLE for the NW4R EF particle/effect runtime.

#include "particle_hle.h"
#include "hle_support.h"

#include <math.h>
#include <string.h>

static inline u32 pt_be16(const u8* p)
{
  return ((u32)p[0] << 8) | (u32)p[1];
}

static inline u32 pt_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
         ((u32)p[2] << 8) | (u32)p[3];
}

static inline void pt_put_be16(u8* p, u16 v)
{
  p[0] = (u8)(v >> 8);
  p[1] = (u8)v;
}

static inline void pt_put_be32(u8* p, u32 v)
{
  p[0] = (u8)(v >> 24);
  p[1] = (u8)(v >> 16);
  p[2] = (u8)(v >> 8);
  p[3] = (u8)v;
}

static inline f32 pt_load_f32(const u8* p)
{
  const u32 bits = pt_be32(p);
  f32 value;
  memcpy(&value, &bits, sizeof(value));
  return value;
}

static inline void pt_store_f32(u8* p, f32 value)
{
  u32 bits;
  memcpy(&bits, &value, sizeof(bits));
  pt_put_be32(p, bits);
}

static inline u32 pt_rotl32(u32 v, u32 n)
{
  n &= 31u;
  return n != 0u ? ((v << n) | (v >> (32u - n))) : v;
}

static inline f64 pt_force25_double(f64 value)
{
  u64 bits;
  memcpy(&bits, &value, sizeof(bits));
  const u64 exponent = bits & 0x7FF0000000000000ull;
  const u64 fraction = bits & 0x000FFFFFFFFFFFFFull;
  if (exponent == 0 && fraction != 0)
    return value;
  bits = (bits & 0xFFFFFFFFF8000000ull) + (bits & 0x8000000ull);
  f64 result;
  memcpy(&result, &bits, sizeof(result));
  return result;
}


// 0x80348C20: approximate length of a 3-float vector.
static f32 pt_sqrt3_approx(const f32 v[3])
{
  const f32 x2 = (f32)(v[0] * v[0]);
  const f32 y2 = (f32)(v[1] * v[1]);
  const f32 m = fmaf(v[2], v[2], x2);
  const f32 len2 = (f32)(m + y2);
  if (len2 == 0.0f)
    return len2;
  const f64 yf = ppc_approx_rsqrt((f64)len2);
  const f64 yf25 = pt_force25_double(yf);
  const f32 f2 = (f32)(yf * yf25);
  const f32 f0 = (f32)(yf * 0.5);
  const f32 t = (f32)fma((f64)f2, (f64)len2, -3.0);
  const f32 f2b = -t;
  const f32 f0b = (f32)(f2b * f0);
  return (f32)(len2 * f0b);
}

// 0x80348840: transform a 3D point by a 3x4 affine matrix (implicit w=1).
static void pt_mtx_mul_point(const u8* m, const u8* v, u8* out)
{
  const f32 x = pt_load_f32(v + 0u);
  const f32 y = pt_load_f32(v + 4u);
  const f32 z = pt_load_f32(v + 8u);
  for (u32 row = 0; row < 3u; ++row)
  {
    const u8* r = m + row * 16u;
    const f32 m0 = pt_load_f32(r + 0u);
    const f32 m1 = pt_load_f32(r + 4u);
    const f32 m2 = pt_load_f32(r + 8u);
    const f32 m3 = pt_load_f32(r + 12u);
    const f32 p0 = (f32)(m0 * x);
    const f32 p1 = (f32)(m1 * y);
    const f32 l0 = fmaf(m2, z, p0);
    const f32 l1 = (f32)(m3 + p1);
    pt_store_f32(out + row * 4u, (f32)(l0 + l1));
  }
}

// 0x805C0050: fast table-based sine (input is 256 units per full turn).
static f32 pt_sin_table(CPUState* cpu, f32 input)
{
  f32 f3 = fabsf(input);
  const f32 range = 65536.0f;
  while (f3 >= range)
    f3 = (f32)(f3 - range);

  // psq_st GQR3 (u16, scale 0) followed by lhz/psq_l.
  f32 conv = (f32)(f3 * 1.0f);
  u32 q;
  if (isnan(conv))
    q = 0u;
  else if (conv <= 0.0f)
    q = 0u;
  else if (conv >= 65535.0f)
    q = 65535u;
  else
    q = (u32)conv;
  const f32 qf = (f32)q;
  const f32 delta = (f32)(f3 - qf);
  const u32 off = (q & 0xFFu) << 4;
  const u8* entry = colors_hle_guest_ptr(cpu, 0x80747828u + off, 16u);
  if (!entry)
    return 0.0f;
  const f32 sin0 = pt_load_f32(entry + 0u);
  const f32 dsin = pt_load_f32(entry + 8u);
  const f32 product = (f32)(delta * dsin);
  f32 result = (f32)(sin0 + product);
  if (input < 0.0f)
    result = -result;
  return result;
}

// 0x8057BF60: evaluate a particle color curve to an 8-bit alpha value.
static u32 pt_curve_alpha(CPUState* cpu, u32 particle_addr)
{
  const u8* particle = colors_hle_guest_ptr(cpu, particle_addr, 0x100u);
  if (!particle)
    return 0xFFFFFFFFu;
  u32 anim_addr = pt_be32(particle + 200u);
  const u8* anim = colors_hle_guest_ptr(cpu, anim_addr, 0x30u);
  if (!anim)
    return 0xFFFFFFFFu;
  u32 cfg_addr = pt_be32(anim + 36u);
  const u8* cfg = colors_hle_guest_ptr(cpu, cfg_addr, 0x120u);
  if (!cfg)
    return 0xFFFFFFFFu;

  const u32 mode = cfg[269];
  if (mode == 0u)
    return 255u;

  const u32 base = pt_be16(cfg + 270u);
  const u32 density = cfg[272];
  const s32 phase_s = (s32)(s8)particle[153];
  const u32 product_low = density * base * (u32)phase_s;
  const s64 product = (s64)(s32)0x14A4299Bu * (s64)(s32)product_low;
  s32 adjust = (s32)(product >> 32);
  adjust >>= 10;
  adjust += (adjust < 0) ? 1 : 0;
  const u32 sum = base + (u32)adjust;
  const u32 period = (sum > 0xFFFFu) ? 0xFFFFu : sum;
  if (period == 0u)
    return 0xFFFFFFFFu;

  const u32 life = pt_be16(particle + 220u);
  const s32 s_period = (s32)period;
  const s32 life_m1 = (s32)life - 1;
  const s32 div = life_m1 / s_period;
  const u32 pos = (u32)(life_m1 - div * s_period) & 0xFFFFu;

  const s32 amp = (s32)cfg[273];
  s32 value = 0;
  switch (mode)
  {
  case 1:
    if ((s32)(pos << 1) > s_period)
    {
      const s32 t = (s32)((u32)amp * pos);
      const s32 t4 = (s32)(((u32)t << 2) & 0xFFFFFFFCu);
      const s32 r = 128 + 3 * amp + (-t4 / s_period);
      value = (s16)r;
    }
    else
    {
      const s32 t = (s32)((u32)amp * (((pos << 2) & 0x3FFFCu)));
      const s32 r = 128 - amp + (t / s_period);
      value = (s16)r;
    }
    break;
  case 2:
  {
    const u32 p = ((pos * (u32)amp) << 1) & 0xFFFFFFFEu;
    const s32 r = 128 + amp + (-(s32)p / s_period);
    value = (s16)r;
    break;
  }
  case 3:
  {
    const u32 t = (u32)amp * ((pos << 1) & 0x1FFFEu);
    const s32 r = 128 - amp + ((s32)t / s_period);
    value = (s16)r;
    break;
  }
  case 4:
    if ((s32)(pos << 1) > s_period)
      value = (s16)(128 - amp);
    else
      value = (s16)(128 + amp);
    break;
  case 5:
  {
    const f32 f3 = (f32)pos;
    const f32 f1 = (f32)period;
    const f32 f2 = (f32)(6.2831854820251465f * f3);
    const f32 angle = (f32)(40.7436637878418f * (f32)(f2 / f1));
    const f32 s = pt_sin_table(cpu, angle);
    const f32 amp_f = (f32)amp;
    const f32 v = (f32)(128.0f + (f32)(amp_f * s));
    value = (s32)v;
    break;
  }
  default:
    value = 0;
    break;
  }

  const s16 sv = (s16)value;
  if (sv < 0)
    value = 0;
  else if (sv > 255)
    value = 255;
  return (u32)value & 0xFFu;
}

// 0x8057E090: apply a particle color animation to two 4-byte color records.
static bool pt_color_apply(CPUState* cpu, u32 anim_addr, u32 particle_addr,
                           u8* color_a, u8* color_b)
{
  const u8* anim = colors_hle_guest_ptr(cpu, anim_addr, 0x90u);
  if (!anim)
    return false;
  const u32 mode = anim[108];
  if (mode != 1u && mode != 2u)
    return true;

  bool simple = (mode == 1u);
  if (mode == 2u)
  {
    const f32 radius = pt_load_f32(anim + 120u);
    if (radius < 1.1920928955078125e-07f)
      simple = true;
    else
    {
      const u8* particle = colors_hle_guest_ptr(cpu, particle_addr, 0xC0u);
      const u8* matrix = colors_hle_guest_ptr(cpu, 0x808333D8u, 48u);
      if (!particle || !matrix)
        return false;
      u8 world[12];
      pt_mtx_mul_point(matrix, particle + 172u, world);
      f32 delta[3];
      delta[0] = (f32)(pt_load_f32(world + 0u) - pt_load_f32(anim + 124u));
      delta[1] = (f32)(pt_load_f32(world + 4u) - pt_load_f32(anim + 128u));
      delta[2] = (f32)(pt_load_f32(world + 8u) - pt_load_f32(anim + 132u));
      const f32 len = pt_sqrt3_approx(delta);
      if (!(len > radius))
      {
        const f32 t_float = (f32)((f32)(256.0f * len) / radius);
        const s32 t = (s32)t_float;
        u32 factor[4];
        for (u32 i = 0; i < 4u; ++i)
        {
          const s32 start = (s32)anim[113u + i];
          const s32 end = (s32)anim[109u + i];
          const s32 f = start * 256 + t * (end - start);
          factor[i] = (u32)f & 0xFFFFu;
        }
        for (u32 i = 0; i < 4u; ++i)
        {
          color_a[i] = (u8)(((u32)color_a[i] * factor[i] + 128u) >> 16);
          color_b[i] = (u8)(((u32)color_b[i] * factor[i] + 128u) >> 16);
        }
        return true;
      }
      simple = true;
    }
  }

  if (simple)
  {
    for (u32 i = 0; i < 4u; ++i)
    {
      const u32 factor = anim[109u + i];
      color_a[i] = (u8)(((u32)color_a[i] * factor + 128u) >> 8);
      color_b[i] = (u8)(((u32)color_b[i] * factor + 128u) >> 8);
    }
  }
  return true;
}

// GX TEV color register update emitted by 0x8036D640 (three BP writes) and
// 0x8036D710 (two BP writes).  Both helpers write the 0x61 (LOAD_BP_REG)
// command and the packed register word directly into the GX FIFO.
static bool pt_emit_gx_bp_bytes(CPUState* cpu, u32* gx_out, const u32* words, u32 count)
{
  u8 buf[20];
  u32 pos = 0;
  for (u32 i = 0; i < count; ++i)
  {
    buf[pos++] = 0x61u;
    pt_put_be32(buf + pos, words[i]);
    pos += 4u;
  }
  u32 gx = 0;
  if (!colors_hle_gx_stream_ok(cpu, &gx))
    return false;
  u8* gx_mem = colors_hle_guest_ptr(cpu, gx, 4u);
  if (!gx_mem)
    return false;
  colors_hle_stage_gx_bytes(cpu, buf, pos);
  pt_put_be16(gx_mem + 2u, 0u);
  *gx_out = gx;
  return true;
}

static bool pt_gx_color_1(CPUState* cpu, u32 index, u32 color)
{
  const u32 r3 = (index << 1) & 0xFFFFFFFEu;
  const u32 r7 = (pt_rotl32(224u + r3, 24u) & 0xFF000000u) |
                 (pt_rotl32(color, 8u) & 0x000000FFu) |
                 (pt_rotl32(color, 12u) & 0x000FF000u);
  const u32 r6 = (pt_rotl32(225u + r3, 24u) & 0xFF000000u) |
                 (pt_rotl32(color, 24u) & 0x000000FFu) |
                 (pt_rotl32(color, 28u) & 0x000FF000u);
  const u32 words[4] = {r7, r6, r6, r6};
  u32 gx;
  return pt_emit_gx_bp_bytes(cpu, &gx, words, 4u);
}

static bool pt_gx_color_2(CPUState* cpu, u32 index, u32 color)
{
  const u32 r3 = (index << 1) & 0xFFFFFFFEu;
  const u32 extra = pt_rotl32(8u, 20u) & 0x00F00000u;
  const u32 r8 = (pt_rotl32(224u + r3, 24u) & 0xFF000000u) |
                 (pt_rotl32(color, 8u) & 0x000000FFu) |
                 (pt_rotl32(color, 12u) & 0x000FF000u) |
                 extra;
  const u32 r6 = (pt_rotl32(225u + r3, 24u) & 0xFF000000u) |
                 (pt_rotl32(color, 24u) & 0x000000FFu) |
                 (pt_rotl32(color, 28u) & 0x000FF000u) |
                 extra;
  const u32 words[2] = {r8, r6};
  u32 gx;
  return pt_emit_gx_bp_bytes(cpu, &gx, words, 2u);
}

// 0x8036D640: set one TEV color register pair from r4 color word.
static bool pt_8036d640(CPUState* cpu)
{
  if (!(cpu->msr & PPC_MSR_FP) || !(cpu->hid2 & PPC_HID2_LSQE))
    return false;
  const u32 index = cpu->gpr[3];
  u32 color = 0;
  const u8* p = colors_hle_guest_ptr(cpu, cpu->gpr[4], 4u);
  if (!p)
    return false;
  color = pt_be32(p);
  if (!pt_gx_color_1(cpu, index, color))
    return false;
  cpu->downcount -= 24;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8036D710: set one TEV color register pair from r4 color word.
static bool pt_8036d710(CPUState* cpu)
{
  if (!(cpu->msr & PPC_MSR_FP) || !(cpu->hid2 & PPC_HID2_LSQE))
    return false;
  const u32 index = cpu->gpr[3];
  u32 color = 0;
  const u8* p = colors_hle_guest_ptr(cpu, cpu->gpr[4], 4u);
  if (!p)
    return false;
  color = pt_be32(p);
  if (!pt_gx_color_2(cpu, index, color))
    return false;
  cpu->downcount -= 23;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8057BF60: return the evaluated particle alpha curve.
static bool pt_8057bf60(CPUState* cpu)
{
  if (!(cpu->msr & PPC_MSR_FP) || !(cpu->hid2 & PPC_HID2_LSQE))
    return false;
  const u32 result = pt_curve_alpha(cpu, cpu->gpr[3]);
  if (result == 0xFFFFFFFFu)
    return false;
  cpu->gpr[3] = result;
  cpu->downcount -= 100;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8057E090: blend two particle color records according to the animation.
static bool pt_8057e090(CPUState* cpu)
{
  if (!(cpu->msr & PPC_MSR_FP) || !(cpu->hid2 & PPC_HID2_LSQE))
    return false;
  u8* a = colors_hle_guest_ptr(cpu, cpu->gpr[5], 4u);
  u8* b = colors_hle_guest_ptr(cpu, cpu->gpr[6], 4u);
  if (!a || !b)
    return false;
  if (!pt_color_apply(cpu, cpu->gpr[3], cpu->gpr[4], a, b))
    return false;
  cpu->downcount -= 100;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

static inline u32 pt_compose_rgb(const u8* state, u32 mode)
{
  switch (mode)
  {
  case 1: return ((u32)state[192] << 24) | ((u32)state[193] << 16) | ((u32)state[194] << 8);
  case 2: return ((u32)state[196] << 24) | ((u32)state[197] << 16) | ((u32)state[198] << 8);
  case 3: return ((u32)state[200] << 24) | ((u32)state[201] << 16) | ((u32)state[202] << 8);
  case 4: return ((u32)state[204] << 24) | ((u32)state[205] << 16) | ((u32)state[206] << 8);
  case 5:
    return ((u32)((u32)state[192] * state[196] + 128u) >> 8) << 24 |
           ((u32)((u32)state[193] * state[197] + 128u) >> 8) << 16 |
           ((u32)((u32)state[194] * state[198] + 128u) >> 8) << 8;
  case 6:
    return ((u32)((u32)state[200] * state[204] + 128u) >> 8) << 24 |
           ((u32)((u32)state[201] * state[205] + 128u) >> 8) << 16 |
           ((u32)((u32)state[202] * state[206] + 128u) >> 8) << 8;
  default:
    return 0u;
  }
}

static inline u32 pt_compose_alpha(const u8* state, u32 mode)
{
  switch (mode)
  {
  case 1: return state[195];
  case 2: return state[199];
  case 3: return state[203];
  case 4: return state[207];
  case 5: return ((u32)state[195] * state[199] + 128u) >> 8;
  case 6: return ((u32)state[203] * state[207] + 128u) >> 8;
  default: return 0u;
  }
}

// 0x80585A90: update the cached particle TEV color words and emit GX BP
// color register writes only when something changed (or param_4 forces it).
static bool pt_80585a90(CPUState* cpu)
{
  if (!(cpu->msr & PPC_MSR_FP) || !(cpu->hid2 & PPC_HID2_LSQE))
    return false;
  u32 gx = 0;
  if (!colors_hle_gx_stream_ok(cpu, &gx))
    return false;
  u8* state = colors_hle_guest_ptr(cpu, cpu->gpr[3], 0x100u);
  const u8* particle = colors_hle_guest_ptr(cpu, cpu->gpr[4], 0x100u);
  const u8* params = colors_hle_guest_ptr(cpu, cpu->gpr[5], 0x100u);
  if (!state || !particle || !params)
    return false;
  const u32 anim_addr = pt_be32(particle + 200u);
  if (!colors_hle_guest_ptr(cpu, anim_addr, 0x90u))
    return false;

  // Copy per-channel source colors when their dirty flags are set.
  if (state[184]) { state[192] = particle[32]; state[193] = particle[33]; state[194] = particle[34]; }
  if (state[185]) { state[196] = particle[36]; state[197] = particle[37]; state[198] = particle[38]; }
  if (state[186]) { state[200] = particle[40]; state[201] = particle[41]; state[202] = particle[42]; }
  if (state[187]) { state[204] = particle[44]; state[205] = particle[45]; state[206] = particle[46]; }

  u32 alpha_scale = 255u;
  if ((state[188] || state[189] || state[190] || state[191]) && params[113])
  {
    const u32 a = pt_curve_alpha(cpu, cpu->gpr[4]);
    if (a == 0xFFFFFFFFu)
      return false;
    alpha_scale = a;
  }
  if (state[188])
  {
    const u32 v = particle[35];
    state[195] = (u8)v;
    if (alpha_scale != 255u)
      state[195] = (u8)((v * alpha_scale + 128u) >> 8);
  }
  if (state[189])
  {
    const u32 v = particle[39];
    state[199] = (u8)v;
    if (alpha_scale != 255u)
      state[199] = (u8)((v * alpha_scale + 128u) >> 8);
  }
  if (state[190])
  {
    const u32 v = particle[43];
    state[203] = (u8)v;
    if (alpha_scale != 255u)
      state[203] = (u8)((v * alpha_scale + 128u) >> 8);
  }
  if (state[191])
  {
    const u32 v = particle[47];
    state[207] = (u8)v;
    if (alpha_scale != 255u)
      state[207] = (u8)((v * alpha_scale + 128u) >> 8);
  }

  const u8* anim = colors_hle_guest_ptr(cpu, anim_addr, 0x90u);
  if (anim[108])
  {
    if (state[184] || state[185] || state[188] || state[189])
    {
      if (!pt_color_apply(cpu, anim_addr, cpu->gpr[4], state + 192, state + 196))
        return false;
    }
    if (state[186] || state[187] || state[190] || state[191])
    {
      if (!pt_color_apply(cpu, anim_addr, cpu->gpr[4], state + 200, state + 204))
        return false;
    }
  }

  bool changed = false;
  for (u32 i = 0; i < 3u; ++i)
  {
    const u32 mr = params[97u + i];
    const u32 ma = params[105u + i];
    if (mr == 0u && ma == 0u)
      continue;
    u32 word = pt_compose_rgb(state, mr) | pt_compose_alpha(state, ma);
    const u32 cache_off = 148u + i * 4u;
    if (cpu->gpr[6] != 0u || pt_be32(state + cache_off) != word)
    {
      if (!pt_gx_color_1(cpu, i + 1u, word))
        return false;
      pt_put_be32(state + cache_off, word);
      changed = true;
    }
  }
  for (u32 i = 0; i < 4u; ++i)
  {
    const u32 mr = params[100u + i];
    const u32 ma = params[108u + i];
    if (mr == 0u && ma == 0u)
      continue;
    u32 word = pt_compose_rgb(state, mr) | pt_compose_alpha(state, ma);
    const u32 cache_off = 160u + i * 4u;
    if (cpu->gpr[6] != 0u || pt_be32(state + cache_off) != word)
    {
      if (!pt_gx_color_2(cpu, i, word))
        return false;
      pt_put_be32(state + cache_off, word);
      changed = true;
    }
  }

  cpu->gpr[3] = changed ? 1u : 0u;
  cpu->downcount -= 300;
  cpu->pc = cpu->lr & ~3u;
  return true;
}


// Intrusive-list helpers shared by the EF particles and the game's effect
// manager.  0x805C1540 returns the next node (or the head when node==0);
// 0x805C14D0 unlinks a node and decrements the list count.
static bool pt_list_get(CPUState* cpu, u32 list, u32 node, u32* out)
{
  if (node == 0u)
  {
    const u8* head = colors_hle_guest_ptr(cpu, list, 4u);
    if (!head)
      return false;
    *out = pt_be32(head);
    return true;
  }
  const u8* offp = colors_hle_guest_ptr(cpu, list + 10u, 2u);
  if (!offp)
    return false;
  const u32 off = pt_be16(offp);
  const u8* linkp = colors_hle_guest_ptr(cpu, node + off + 4u, 4u);
  if (!linkp)
    return false;
  *out = pt_be32(linkp);
  return true;
}

static bool pt_805c1540(CPUState* cpu)
{
  u32 node = 0;
  if (!pt_list_get(cpu, cpu->gpr[3], cpu->gpr[4], &node))
    return false;
  cpu->gpr[3] = node;
  cpu->downcount -= 4;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

static bool pt_805c14d0(CPUState* cpu)
{
  const u32 list_addr = cpu->gpr[3];
  const u32 node_addr = cpu->gpr[4];
  u8* list = colors_hle_guest_ptr(cpu, list_addr, 12u);
  if (!list)
    return false;
  const u32 off = pt_be16(list + 10u);
  u8* node = colors_hle_guest_ptr(cpu, node_addr + off, 8u);
  if (!node)
    return false;
  const u32 link_a = pt_be32(node + 0u);
  const u32 link_b = pt_be32(node + 4u);
  u8* link_a_mem = link_a != 0u ? colors_hle_guest_ptr(cpu, link_a + off, 8u) : NULL;
  u8* link_b_mem = link_b != 0u ? colors_hle_guest_ptr(cpu, link_b + off, 4u) : NULL;
  if ((link_a != 0u && !link_a_mem) || (link_b != 0u && !link_b_mem))
    return false;
  if (link_a == 0u)
    pt_put_be32(list + 0u, link_b);
  else
    pt_put_be32(link_a_mem + 4u, link_b);
  if (link_b == 0u)
    pt_put_be32(list + 4u, link_a);
  else
    pt_put_be32(link_b_mem + 0u, link_a);
  pt_put_be32(node + 0u, 0u);
  pt_put_be32(node + 4u, 0u);
  const u16 count = (u16)pt_be16(list + 8u);
  pt_put_be16(list + 8u, (u16)(count - 1u));
  cpu->downcount -= 30;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8057F1C0: collect up to count list nodes into an array and return the
// number of entries written.
static bool pt_8057f1c0(CPUState* cpu)
{
  const u32 list = cpu->gpr[3];
  const u32 out = cpu->gpr[4];
  const s32 max_count = (s32)cpu->gpr[5];
  u32 count = 0;
  u32 node = 0;
  for (;;)
  {
    u32 next = 0;
    if (!pt_list_get(cpu, list, node, &next))
      return false;
    if (next == 0u)
      break;
    u8* dst = colors_hle_guest_ptr(cpu, out + ((count << 2) & 0x3FFFCu), 4u);
    if (!dst)
      return false;
    pt_put_be32(dst, next);
    ++count;
    if ((s32)(count & 0xFFFFu) >= max_count)
      break;
    node = next;
  }
  cpu->gpr[3] = count;
  cpu->downcount -= (s64)(20u + count * 16u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}


// 0x8057DEC0 / 0x8057DF30: walk the effect/emitter list and advance the
// per-node lifetime counter and state flags.  Both are pure guest-memory
// loops; no FP or GX state is touched.
static bool pt_8057dec0(CPUState* cpu)
{
  const u32 system = cpu->gpr[3];
  const u32 param = cpu->gpr[4];
  u8* sys = colors_hle_guest_ptr(cpu, system, 88u);
  if (!sys)
    return false;
  const u32 offset = pt_be16(sys + 66u);
  u32 node = pt_be32(sys + 56u);
  // Validate the chain before mutating counters so a failed lookup falls
  // back to the original guest function without double-decrementing.
  u32 scan = node;
  for (u32 guard = 0; scan != 0u && guard < 65536u; ++guard)
  {
    const u8* n = colors_hle_guest_ptr(cpu, scan, 228u);
    if (!n)
      return false;
    const u8* nextp = colors_hle_guest_ptr(cpu, scan + offset + 4u, 4u);
    if (!nextp)
      return false;
    scan = pt_be32(nextp);
  }
  if (scan != 0u)
    return false;
  pt_put_be32(sys + 84u, 0u);
  u32 count = 0;
  while (node != 0u)
  {
    u8* n = colors_hle_guest_ptr(cpu, node, 228u);
    const u8* nextp = colors_hle_guest_ptr(cpu, node + offset + 4u, 4u);
    if (!n || !nextp)
      return false;
    const u16 life = (u16)pt_be16(n + 226u);
    const bool process = (param == 0u) || (life != 0u);
    if (process)
    {
      if (life != 0u)
        pt_put_be16(n + 226u, (u16)(life - 1u));
      if (pt_be32(n + 12u) == 1u && pt_be32(n + 216u) == 1u)
        pt_put_be32(n + 216u, 0u);
    }
    node = pt_be32(nextp);
    ++count;
  }
  cpu->downcount -= (s64)(8u + count * 14u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

static bool pt_8057df30(CPUState* cpu)
{
  const u32 system = cpu->gpr[3];
  const u8* sys = colors_hle_guest_ptr(cpu, system, 88u);
  if (!sys)
    return false;
  const u32 offset = pt_be16(sys + 66u);
  u32 scan = pt_be32(sys + 56u);
  for (u32 guard = 0; scan != 0u && guard < 65536u; ++guard)
  {
    const u8* n = colors_hle_guest_ptr(cpu, scan, 220u);
    if (!n)
      return false;
    const u8* nextp = colors_hle_guest_ptr(cpu, scan + offset + 4u, 4u);
    if (!nextp)
      return false;
    scan = pt_be32(nextp);
  }
  if (scan != 0u)
    return false;
  u32 node = pt_be32(sys + 56u);
  u32 count = 0;
  while (node != 0u)
  {
    u8* n = colors_hle_guest_ptr(cpu, node, 220u);
    const u8* nextp = colors_hle_guest_ptr(cpu, node + offset + 4u, 4u);
    if (!n || !nextp)
      return false;
    if (pt_be32(n + 12u) == 1u && pt_be32(n + 216u) != 3u)
      pt_put_be32(n + 216u, 1u);
    node = pt_be32(nextp);
    ++count;
  }
  cpu->downcount -= (s64)(6u + count * 10u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

const ColorsParticleHleEntry colors_particle_hle_entries[] = {
  { 0x8036D640u, pt_8036d640 },
  { 0x8036D710u, pt_8036d710 },
  { 0x8057BF60u, pt_8057bf60 },
  { 0x8057E090u, pt_8057e090 },
  { 0x80585A90u, pt_80585a90 },
  { 0x805C1540u, pt_805c1540 },
  { 0x805C14D0u, pt_805c14d0 },
  { 0x8057F1C0u, pt_8057f1c0 },
  { 0x8057DEC0u, pt_8057dec0 },
  { 0x8057DF30u, pt_8057df30 },
};
const unsigned colors_particle_hle_entry_count =
    (unsigned)(sizeof(colors_particle_hle_entries) / sizeof(colors_particle_hle_entries[0]));
