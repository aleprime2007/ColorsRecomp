// ColorsRecomp: high-level 2D rendering HLE.
//
// Sonic Colors renders its 2D sprites/UI/effects through small GX immediate
// mode helpers:
//   * 0x8011CEA8 begins a primitive and feeds a vertex array through one of
//     seven vertex-format writers (position, color and texture coordinates),
//   * 0x80138280 emits a textured screen-space quad with s16 positions and
//     floating-point UV bounds,
//   * 0x802DEFB4 emits a screen-space quad with s16 positions and 0/1 UVs.
// The guest implementations write every attribute through individual MMIO
// stores to 0xCC008000.  This layer packs the exact GX FIFO byte stream in one
// native pass and preserves the original guest cycle charge.

#include "render2d_hle.h"

#include <string.h>

static inline u32 render2d_load_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
         ((u32)p[2] << 8) | (u32)p[3];
}

static inline void render2d_store_be16(u8* p, u16 v)
{
  p[0] = (u8)(v >> 8);
  p[1] = (u8)v;
}

static inline void render2d_store_be32(u8* p, u32 v)
{
  p[0] = (u8)(v >> 24);
  p[1] = (u8)(v >> 16);
  p[2] = (u8)(v >> 8);
  p[3] = (u8)v;
}

typedef struct
{
  CPUState* ctx;
  u8 buf[1024];
  u32 len;
} ColorsRender2DBuffer;

static inline void render2d_flush(ColorsRender2DBuffer* b)
{
  if (b->len != 0u)
  {
    colors_hle_stage_gx_bytes(b->ctx, b->buf, b->len);
    b->len = 0u;
  }
}

static inline void render2d_need(ColorsRender2DBuffer* b, u32 n)
{
  if (b->len + n > (u32)sizeof(b->buf))
    render2d_flush(b);
}

static inline void render2d_u8(ColorsRender2DBuffer* b, u8 v)
{
  render2d_need(b, 1u);
  b->buf[b->len++] = v;
}

static inline void render2d_u16(ColorsRender2DBuffer* b, u16 v)
{
  render2d_need(b, 2u);
  render2d_store_be16(b->buf + b->len, v);
  b->len += 2u;
}

static inline void render2d_u32(ColorsRender2DBuffer* b, u32 v)
{
  render2d_need(b, 4u);
  render2d_store_be32(b->buf + b->len, v);
  b->len += 4u;
}

static inline void render2d_copy(ColorsRender2DBuffer* b, const u8* p, u32 n)
{
  render2d_need(b, n);
  memcpy(b->buf + b->len, p, n);
  b->len += n;
}

static inline void render2d_begin(ColorsRender2DBuffer* b, u8 cmd,
                                  u16 count)
{
  render2d_u8(b, cmd);
  render2d_u16(b, count);
}

// 0x8011CEA8: GXBegin(primitive_table[arg4], GX_VTXFMT0, (u16)arg6) followed
// by the manager's current vertex-format writer over arg5/arg6.
__attribute__((visibility("hidden"))) bool colors_hle_render2d_8011cea8(
    CPUState* cpu)
{
  CPUState* ctx = cpu;
  u32 gx = 0;
  if (!colors_hle_gx_stream_ok(ctx, &gx))
    return false;
  const u32 prim_idx = ctx->gpr[4];
  if (prim_idx > 2u)
    return false;
  const u8* thisp = colors_hle_guest_ptr(ctx, ctx->gpr[3], 4u);
  const u8* primp = colors_hle_guest_ptr(ctx, 0x807184D8u + prim_idx * 4u, 4u);
  if (!thisp || !primp)
    return false;
  const u32 state_addr = render2d_load_be32(thisp);
  const u8* state = colors_hle_guest_ptr(ctx, state_addr, 60u);
  if (!state)
    return false;
  const u32 fmt = render2d_load_be32(state + 56u);
  static const u8 strides[7] = {12u, 24u, 16u, 32u, 24u, 32u, 40u};
  static const s64 body_cycles[7] = {14, 24, 26, 32, 34, 42, 50};
  if (fmt > 6u)
    return false;
  const u32 count = ctx->gpr[6];
  if (count > 0xFFFFu)
    return false;
  const u32 stride = strides[fmt];
  const u64 bytes = (u64)count * stride;
  if (bytes > 0xFFFFFFFFull)
    return false;
  const u8* data = colors_hle_guest_ptr(ctx, ctx->gpr[5], (u32)bytes);
  if (count != 0u && !data)
    return false;

  ColorsRender2DBuffer b;
  b.ctx = ctx;
  b.len = 0u;
  render2d_begin(&b, (u8)render2d_load_be32(primp), (u16)count);

  for (u32 i = 0u; i < count; ++i)
  {
    const u8* v = data + (u64)i * stride;
    render2d_copy(&b, v + 0u, 12u);      // position 3f
    switch (fmt)
    {
    case 0:
      break;
    case 1:
      render2d_copy(&b, v + 12u, 12u);   // vector 3f
      break;
    case 2:
      render2d_copy(&b, v + 12u, 4u);    // color 4u8
      break;
    case 3:
      render2d_copy(&b, v + 12u, 12u);   // vector 3f
      render2d_copy(&b, v + 24u, 8u);    // texcoord 2f
      break;
    case 4:
      render2d_copy(&b, v + 12u, 4u);    // color 4u8
      render2d_copy(&b, v + 16u, 8u);    // texcoord 2f
      break;
    case 5:
      render2d_copy(&b, v + 12u, 4u);    // color 4u8
      render2d_copy(&b, v + 16u, 8u);    // texcoord 2f
      render2d_copy(&b, v + 24u, 8u);    // texcoord 2f
      break;
    default:
      render2d_copy(&b, v + 12u, 4u);    // color 4u8
      render2d_copy(&b, v + 16u, 8u);    // texcoord 2f
      render2d_copy(&b, v + 24u, 8u);    // texcoord 2f
      render2d_copy(&b, v + 32u, 8u);    // texcoord 2f
      break;
    }
  }
  render2d_flush(&b);

  // 0x8011CEA8 own blocks (24 + 10 + 16), GXBegin HLE charge (10), and the
  // selected vertex writer's entry/loop/epilogue charge.
  s64 charge = 60 + 36 + body_cycles[fmt] * (s64)count;
  ctx->downcount -= charge;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x80138280: GX_QUADS / GX_VTXFMT0; positions are s16 x/y, UVs are two
// floats per corner, with UV rectangle passed in f1..f4 (u0,v0,u1,v1).
__attribute__((visibility("hidden"))) bool colors_hle_render2d_80138280(
    CPUState* cpu)
{
  CPUState* ctx = cpu;
  u32 gx = 0;
  if (!colors_hle_gx_stream_ok(ctx, &gx))
    return false;
  const u8* rect = colors_hle_guest_ptr(ctx, ctx->gpr[3], 16u);
  if (!rect)
    return false;
  const u32 w0 = render2d_load_be32(rect + 0u);
  const u32 w1 = render2d_load_be32(rect + 4u);
  const u32 w2 = render2d_load_be32(rect + 8u);
  const u32 w3 = render2d_load_be32(rect + 12u);
  const u16 x0 = (u16)w0, y0 = (u16)w1;
  const u16 x1 = (u16)w2, y1 = (u16)w3;
  const u32 u0 = colors_hle_fpr_f32_bits(ctx, 1u);
  const u32 v0 = colors_hle_fpr_f32_bits(ctx, 2u);
  const u32 u1 = colors_hle_fpr_f32_bits(ctx, 3u);
  const u32 v1 = colors_hle_fpr_f32_bits(ctx, 4u);

  ColorsRender2DBuffer b;
  b.ctx = ctx;
  b.len = 0u;
  render2d_begin(&b, 0x80u, 4u);
  render2d_u16(&b, x0); render2d_u16(&b, y0);
  render2d_u32(&b, u0); render2d_u32(&b, v0);
  render2d_u16(&b, x1); render2d_u16(&b, y0);
  render2d_u32(&b, u1); render2d_u32(&b, v0);
  render2d_u16(&b, x1); render2d_u16(&b, y1);
  render2d_u32(&b, u1); render2d_u32(&b, v1);
  render2d_u16(&b, x0); render2d_u16(&b, y1);
  render2d_u32(&b, u0); render2d_u32(&b, v1);
  render2d_flush(&b);

  // Entry 5 + save helper + body 27 + GXBegin HLE 10 + tail 19 + restore
  // helper + epilogue 16.
  ctx->downcount -= 77;
  ctx->pc = ctx->lr & ~3u;
  return true;
}

// 0x802DEFB4: GX_QUADS / GX_VTXFMT7; s16 x/y positions and two u8 UV values
// per corner (0/0, 1/0, 1/1, 0/1).
__attribute__((visibility("hidden"))) bool colors_hle_render2d_802defb4(
    CPUState* cpu)
{
  CPUState* ctx = cpu;
  u32 gx = 0;
  if (!colors_hle_gx_stream_ok(ctx, &gx))
    return false;
  const u8* rect = colors_hle_guest_ptr(ctx, ctx->gpr[3], 16u);
  if (!rect)
    return false;
  const u32 w0 = render2d_load_be32(rect + 0u);
  const u32 w1 = render2d_load_be32(rect + 4u);
  const u32 w2 = render2d_load_be32(rect + 8u);
  const u32 w3 = render2d_load_be32(rect + 12u);
  const u16 x0 = (u16)w0, y0 = (u16)w1;
  const u16 x1 = (u16)w2, y1 = (u16)w3;

  ColorsRender2DBuffer b;
  b.ctx = ctx;
  b.len = 0u;
  render2d_begin(&b, 0x87u, 4u);
  render2d_u16(&b, x0); render2d_u16(&b, y0); render2d_u8(&b, 0u); render2d_u8(&b, 0u);
  render2d_u16(&b, x1); render2d_u16(&b, y0); render2d_u8(&b, 1u); render2d_u8(&b, 0u);
  render2d_u16(&b, x1); render2d_u16(&b, y1); render2d_u8(&b, 1u); render2d_u8(&b, 1u);
  render2d_u16(&b, x0); render2d_u16(&b, y1); render2d_u8(&b, 0u); render2d_u8(&b, 1u);
  render2d_flush(&b);

  // Entry 26 + GXBegin HLE 10 + tail 35.
  ctx->downcount -= 71;
  ctx->pc = ctx->lr & ~3u;
  return true;
}
