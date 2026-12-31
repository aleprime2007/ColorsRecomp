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

#include <stdlib.h>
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
  // Every vertex format writes exactly its input record bytes in order, so
  // stage the vertex array directly in one contiguous transfer.
  if (count != 0u)
  {
    render2d_flush(&b);
    colors_hle_stage_gx_bytes(ctx, data, (u32)bytes);
  }
  else
  {
    render2d_flush(&b);
  }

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

// ---------------------------------------------------------------------------
// Widescreen UI/HUD layout
// ---------------------------------------------------------------------------
//
// The game lays its 2D UI/HUD out on a 640x480 virtual screen and draws it
// through a single global quad queue (128 quads of four 20-byte vertices at
// 0x808512E0, count at 0x80853AE0).  Dolphin's widescreen presentation
// stretches the 640x480 framebuffer to the actual output surface, which keeps
// 3D correct but also stretches 2D UI/HUD sprites horizontally.
//
// The runtime enables this path only when widescreen_hack is on, and
// COLORS_WIDESCREEN_HLE=0 opts the module-side layout pass back out.  The host
// runtime publishes the current presentation surface size, so resizing the
// window or changing the display aspect recomputes the layout automatically.
// We rewrite queued X positions into the 640x480 framebuffer coordinate system
// as if the UI had been laid out on a canvas whose width matches the actual
// output aspect ratio:
//   * sprites keep their vertical pixel scale, so X is scaled by
//     (base_width * screen_height) / (base_height * screen_width) and become
//     square again after presentation stretches the frame;
//   * full-width backgrounds keep covering the whole frame instead of shrinking;
//   * left-anchored elements stay at x=0, right-anchored elements keep their
//     right margin, and centered groups stay centered.
//
// The hook mutates the queued quads and lets the guest renderer emit them.
// This preserves the guest GX state synchronisation, vertex cache handling
// and exact cycle cost, including the dirty-shadow fallback path.

#define RENDER2D_UI_SCREEN_ADDR 0x80851260u
#define RENDER2D_UI_QUEUE_ADDR 0x808512E0u
#define RENDER2D_UI_COUNT_ADDR 0x80853AE0u
#define RENDER2D_UI_MAX_QUADS 128u
#define RENDER2D_UI_QUAD_BYTES 80u
#define RENDER2D_UI_VERTEX_BYTES 20u
#define RENDER2D_UI_BASE_WIDTH 640.0f
#define RENDER2D_UI_BASE_HEIGHT 480.0f

static int render2d_ui_queue_transformed;

static inline float render2d_load_f32(const u8* p)
{
  const u32 u = render2d_load_be32(p);
  float f;
  memcpy(&f, &u, sizeof(f));
  return f;
}

static inline void render2d_store_f32(u8* p, float f)
{
  u32 u;
  memcpy(&u, &f, sizeof(u));
  render2d_store_be32(p, u);
}

static bool render2d_env_disabled(const char* name)
{
  const char* value = getenv(name);
  if (!value || !*value)
    return false;
  return value[0] == '0' || value[0] == 'n' || value[0] == 'N' ||
         value[0] == 'f' || value[0] == 'F' ||
         (value[0] == 'o' && value[1] == 'f' && value[2] == 'f' &&
          value[3] == '\0');
}

__attribute__((visibility("hidden"))) bool
colors_hle_render2d_widescreen_enabled(void)
{
  static int enabled = -1;
  if (enabled < 0)
  {
    const char* value = getenv("COLORS_WIDESCREEN_HACK");
    enabled = (value && *value && !render2d_env_disabled("COLORS_WIDESCREEN_HACK") &&
               !render2d_env_disabled("COLORS_WIDESCREEN_HLE")) ? 1 : 0;
  }
  return enabled != 0;
}

static void render2d_widescreen_transform_ui_queue(CPUState* ctx)
{
  if (render2d_ui_queue_transformed)
    return;
  const u8* countp = colors_hle_guest_ptr(ctx, RENDER2D_UI_COUNT_ADDR, 4u);
  if (!countp)
    return;
  const u32 count = render2d_load_be32(countp);
  if (count == 0u || count > RENDER2D_UI_MAX_QUADS)
  {
    render2d_ui_queue_transformed = 1;
    return;
  }
  u8* quads = colors_hle_guest_ptr(ctx, RENDER2D_UI_QUEUE_ADDR,
                                   count * RENDER2D_UI_QUAD_BYTES);
  if (!quads)
    return;

  // The UI library keeps its virtual canvas dimensions in the first screen
  // transform struct (width at +0, height at +4).
  float base_w = RENDER2D_UI_BASE_WIDTH;
  float base_h = RENDER2D_UI_BASE_HEIGHT;
  const u8* screenp = colors_hle_guest_ptr(ctx, RENDER2D_UI_SCREEN_ADDR, 8u);
  if (screenp)
  {
    const float w = render2d_load_f32(screenp + 0u);
    const float h = render2d_load_f32(screenp + 4u);
    if (w > 1.0f && w < 10000.0f && h > 1.0f && h < 10000.0f)
    {
      base_w = w;
      base_h = h;
    }
  }

  // Use the current host presentation surface aspect so the UI adapts live to
  // window resizes and display aspect changes.  Fall back to 16:9 when the
  // runtime bridge is unavailable (e.g. an isolated module test harness).
  float aspect = 16.0f / 9.0f;
  u32 screen_w = 0u, screen_h = 0u;
  if (colors_hle_screen_size(&screen_w, &screen_h) && screen_w != 0u &&
      screen_h != 0u)
    aspect = (float)screen_w / (float)screen_h;
  float scale = (base_h * aspect > 1.0f) ? base_w / (base_h * aspect) : 0.75f;
  if (!(scale > 0.05f && scale < 20.0f))
    scale = 0.75f;
  const float right_shift = base_w * (1.0f - scale);
  const float center_shift = right_shift * 0.5f;

  float min_x = 1.0e30f;
  float max_x = -1.0e30f;
  for (u32 i = 0; i < count; ++i)
  {
    u8* q = quads + i * RENDER2D_UI_QUAD_BYTES;
    for (u32 v = 0; v < 4u; ++v)
    {
      const u8* p = q + v * RENDER2D_UI_VERTEX_BYTES;
      const float x = render2d_load_f32(p);
      if (x < min_x) min_x = x;
      if (x > max_x) max_x = x;
    }
  }

  const float width = max_x - min_x;
  const float left_margin = min_x;
  const float right_margin = base_w - max_x;
  const bool full_width =
      (min_x <= base_w * 0.0125f && max_x >= base_w * 0.9875f &&
       width >= base_w * 0.975f);

  float x_scale = scale;
  float shift = 0.0f;
  if (full_width)
  {
    x_scale = 1.0f;
    shift = 0.0f;
  }
  else
  {
    float margin_delta = left_margin - right_margin;
    if (margin_delta < 0.0f)
      margin_delta = -margin_delta;
    float center_tolerance = width * 0.15f;
    const float min_center_tolerance = base_h * 0.10f;
    if (center_tolerance < min_center_tolerance)
      center_tolerance = min_center_tolerance;
    if (margin_delta <= center_tolerance)
      shift = center_shift;
    else if (right_margin < left_margin)
      shift = right_shift;
  }

  for (u32 i = 0; i < count; ++i)
  {
    u8* q = quads + i * RENDER2D_UI_QUAD_BYTES;
    for (u32 v = 0; v < 4u; ++v)
    {
      u8* p = q + v * RENDER2D_UI_VERTEX_BYTES;
      const float x = render2d_load_f32(p);
      render2d_store_f32(p, x * x_scale + shift);
    }
  }
  render2d_ui_queue_transformed = 1;
}

__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec60c(
    CPUState* cpu)
{
  (void)cpu;
  render2d_ui_queue_transformed = 0;
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec854(
    CPUState* cpu)
{
  (void)cpu;
  render2d_ui_queue_transformed = 0;
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec784(
    CPUState* cpu)
{
  render2d_widescreen_transform_ui_queue(cpu);
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_render2d_805ec964(
    CPUState* cpu)
{
  render2d_widescreen_transform_ui_queue(cpu);
  return false;
}
