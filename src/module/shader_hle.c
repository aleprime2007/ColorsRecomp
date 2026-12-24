// ColorsRecomp: high-level Shaders/vertex-transform HLE.
//
// 0x8058D400 is a software vertex interpolation kernel used by the game's
// model renderer.  It reads two 40-byte transform records (three 3-float
// vectors + one scalar each) and per-vertex weight pairs, computes two output
// positions per vertex, optionally emits two extra floats, and streams the
// result directly into the GX FIFO.  The guest implementation spends most of
// its time in paired-single loads/stores and per-instruction dispatch; this
// native version performs the same single-precision blends in one tight loop
// and stages the same big-endian FIFO byte stream, preserving the original
// guest cycle charge for timing.

#include "shader_hle.h"

#include "hle_parallel.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static inline u32 shader_load_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
         ((u32)p[2] << 8) | (u32)p[3];
}

static inline f32 shader_load_f32(const u8* p)
{
  const u32 bits = shader_load_be32(p);
  f32 v;
  memcpy(&v, &bits, sizeof(v));
  return v;
}

static inline u32 shader_f32_bits(f32 v)
{
  u32 bits;
  memcpy(&bits, &v, sizeof(bits));
  return bits;
}

static inline void shader_store_be32(u8* p, u32 v)
{
  p[0] = (u8)(v >> 24);
  p[1] = (u8)(v >> 16);
  p[2] = (u8)(v >> 8);
  p[3] = (u8)v;
}

static inline void shader_append_f32(u8* p, u32* pos, f32 v)
{
  shader_store_be32(p + *pos, shader_f32_bits(v));
  *pos += 4u;
}

// Each transform record holds three vectors (12 bytes each) followed by a
// scalar.  Guest sequence: {M[0],M[1]} + w1*{M[3],M[4]} + w0*{M[6],M[7]}
// for x/y, and {M[2]} + w1*{M[5]} + w0*{M[8]} for z, with each paired-single
// operation rounded to single precision.
static inline void shader_blend_point(const u8* m, f32 w1, f32 w0, f32 out[3])
{
  const f32 a0 = shader_load_f32(m + 0u);
  const f32 a1 = shader_load_f32(m + 4u);
  const f32 a2 = shader_load_f32(m + 8u);
  const f32 b0 = shader_load_f32(m + 12u);
  const f32 b1 = shader_load_f32(m + 16u);
  const f32 b2 = shader_load_f32(m + 20u);
  const f32 c0 = shader_load_f32(m + 24u);
  const f32 c1 = shader_load_f32(m + 28u);
  const f32 c2 = shader_load_f32(m + 32u);
  const f32 p0 = b0 * w1;
  const f32 p1 = b1 * w1;
  const f32 q0 = c0 * w0;
  const f32 q1 = c1 * w0;
  const f32 s0 = p0 + q0;
  const f32 s1 = p1 + q1;
  out[0] = (f32)(s0 + a0);
  out[1] = (f32)(s1 + a1);
  const f32 p2 = b2 * w1;
  const f32 q2 = c2 * w0;
  const f32 s2 = p2 + q2;
  out[2] = (f32)(s2 + a2);
}

static inline void shader_emit_record(u8* buf, u32* pos, const u8* m,
                                      f32 w1, f32 w0, bool extra,
                                      f32 inv_count, u32 index)
{
  f32 p[3];
  shader_blend_point(m, w1, w0, p);
  shader_append_f32(buf, pos, p[0]);
  shader_append_f32(buf, pos, p[1]);
  shader_append_f32(buf, pos, p[2]);
  if (extra)
  {
    const f32 norm = inv_count * (f32)index;
    shader_append_f32(buf, pos, norm);
    shader_append_f32(buf, pos, shader_load_f32(m + 36u));
  }
}

typedef struct
{
  const u8* rec_first;
  const u8* rec_second;
  const u8* weights;
  u8* out;
  u32 nverts;
  u32 stride;
  bool extra;
  f32 inv_count;
} ShaderParallelJob;

static void shader_process_vertex_range(void* user, u32 task, u32 worker)
{
  (void)worker;
  ShaderParallelJob* j = (ShaderParallelJob*)user;
  const u32 begin = task * 64u;
  u32 end = begin + 64u;
  if (end > j->nverts)
    end = j->nverts;
  for (u32 i = begin; i < end; ++i)
  {
    const u8* w = j->weights + i * 8u;
    const f32 w0 = shader_load_f32(w + 0u);
    const f32 w1 = shader_load_f32(w + 4u);
    u8* dst = j->out + (size_t)i * j->stride;
    u32 pos = 0u;
    shader_emit_record(dst, &pos, j->rec_first, w1, w0, j->extra,
                       j->inv_count, i);
    shader_emit_record(dst, &pos, j->rec_second, w1, w0, j->extra,
                       j->inv_count, i);
  }
}

__attribute__((visibility("hidden"))) bool colors_hle_shader_8058d400(CPUState* cpu)
{
  CPUState* ctx = cpu;
  u32 gx = 0;
  if (!colors_hle_gx_stream_ok(ctx, &gx))
    return false;
  const u32 count_arg = ctx->gpr[7];
  if (count_arg > 0xFFFFu)
    return false;
  const u32 flags = ctx->gpr[6];
  const bool path_a = (flags & 0x10u) != 0u;
  const bool extra = (flags & 0x01u) != 0u;
  const s32 count = (s32)count_arg;

  const u8* rec_a = colors_hle_guest_ptr(ctx, ctx->gpr[4], 40u);
  const u8* rec_b = colors_hle_guest_ptr(ctx, ctx->gpr[5], 40u);
  if (!rec_a || !rec_b)
    return false;
  const u32 nverts = count >= 0 ? (u32)count + 1u : 0u;
  const u8* weights = colors_hle_guest_ptr(ctx, ctx->gpr[8], nverts * 8u);
  if (nverts != 0u && !weights)
    return false;

  // Reciprocal used by the optional normalized vertex parameter.  Mirror the
  // guest fres + one paired-single Newton update exactly.
  const f32 denom = (f32)count_arg;
  const f64 fres = ppc_approx_reciprocal((f64)denom);
  const f32 r = (f32)fres;
  const f32 two_r = (f32)(r + r);
  const f32 r_sq = (f32)(r * r);
  const f32 inv_count =
      (f32)(-(f32)fma((f64)denom, (f64)r_sq, -(f64)two_r));

  const u32 stride = extra ? 40u : 24u;
  const size_t out_len = (size_t)nverts * (size_t)stride;
  u8 small[4096];
  u8* out = small;
  if (out_len > sizeof(small))
  {
    out = (u8*)malloc(out_len);
    if (!out)
      return false;
  }

  // Same stream setup as the guest's helper call at 0x8036A600:
  // GX command 0x98 + 16-bit vertex count for the stream.
  const u16 stream_count = (u16)((count_arg << 1) + 2u);
  u8 setup[3] = {0x98u, (u8)(stream_count >> 8), (u8)stream_count};
  colors_hle_stage_gx_bytes(ctx, setup, 3u);

  if (nverts != 0u)
  {
    ShaderParallelJob job;
    job.rec_first = path_a ? rec_a : rec_b;
    job.rec_second = path_a ? rec_b : rec_a;
    job.weights = weights;
    job.out = out;
    job.nverts = nverts;
    job.stride = stride;
    job.extra = extra;
    job.inv_count = inv_count;
    const u32 tasks = (nverts + 63u) / 64u;
    colors_hle_parallel_tasks(tasks, 8u, shader_process_vertex_range, &job);
    colors_hle_stage_gx_bytes(ctx, out, (u32)out_len);
  }
  if (out != small)
    free(out);

  s64 charge = 7 + 14 + 23 + 10 + 2 + 18;
  if (count >= 0)
  {
    const s64 per_vertex = 71 + (extra ? 16 : 0);
    charge += (s64)((u64)nverts * (u64)per_vertex);
    if (path_a)
      ++charge;
  }
  charge += 4 + 14 + 5;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}
