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

#define RENDER2D_UI_SCREEN_ADDR 0x80851260u
#define RENDER2D_UI_BASE_WIDTH 640.0f
#define RENDER2D_UI_BASE_HEIGHT 480.0f

typedef struct
{
  float x_scale;
  float y_scale;
  float x_shift;
  float y_shift;
} Render2DCanvasTransform;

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

static void render2d_widescreen_transform_ui_widget(
    CPUState* ctx, u8* data, u32 prim_idx, u32 fmt, u32 count);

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
  u8* data = colors_hle_guest_ptr(ctx, ctx->gpr[5], (u32)bytes);
  if (count != 0u && !data)
    return false;

  if (count != 0u)
    render2d_widescreen_transform_ui_widget(ctx, data, prim_idx, fmt, count);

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
// We rewrite queued quad positions into the 640x480 framebuffer coordinate
// system as a centered 16:9 UI canvas: the 4:3 design is stretched horizontally
// to the 16:9 layout width, then that 16:9 canvas is scaled uniformly to fit
// the actual output screen:
//   * on a 16:9 display the stretched UI fills the frame;
//   * on wider aspects the 16:9 UI layout is centered horizontally;
//   * on narrower aspects top/bottom UI rows are shifted toward their screen
//     edges, while their element size and all other elements keep the same
//     16:9 vertical scale and centered layout;
//   * full-screen backgrounds keep covering the whole frame.
//
// The hook mutates the queued quads and lets the guest renderer emit them.
// This preserves the guest GX state synchronisation, vertex cache handling
// and exact cycle cost, including the dirty-shadow fallback path.

#define RENDER2D_UI_QUEUE_ADDR 0x808512E0u
#define RENDER2D_UI_COUNT_ADDR 0x80853AE0u
#define RENDER2D_UI_MAX_QUADS 128u
#define RENDER2D_UI_QUAD_BYTES 80u
#define RENDER2D_UI_VERTEX_BYTES 20u

static int render2d_ui_queue_transformed;

static bool render2d_rect_covers_full_frame(
    float min_x, float max_x, float min_y, float max_y,
    float base_w, float base_h)
{
  const float width = max_x - min_x;
  const float height = max_y - min_y;
  const bool full_width =
      (min_x <= base_w * 0.0125f && max_x >= base_w * 0.9875f &&
       width >= base_w * 0.975f);
  const bool full_height =
      (min_y <= base_h * 0.0125f && max_y >= base_h * 0.9875f &&
       height >= base_h * 0.975f);
  return full_width && full_height;
}

static void render2d_widescreen_canvas_transform(
    CPUState* ctx, float* base_w_out, float* base_h_out,
    Render2DCanvasTransform* out)
{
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
  if (base_w_out)
    *base_w_out = base_w;
  if (base_h_out)
    *base_h_out = base_h;

  const float target_aspect = 16.0f / 9.0f;
  float aspect = target_aspect;
  u32 screen_w = 0u, screen_h = 0u;
  if (colors_hle_screen_size(&screen_w, &screen_h) && screen_w != 0u &&
      screen_h != 0u)
    aspect = (float)screen_w / (float)screen_h;

  float x_scale = 1.0f;
  float y_scale = 1.0f;
  float x_shift = 0.0f;
  float y_shift = 0.0f;
  if (aspect <= target_aspect)
  {
    // Fit the 16:9 canvas to the screen width; center it vertically.
    y_scale = aspect / target_aspect;
    y_shift = base_h * (1.0f - y_scale) * 0.5f;
  }
  else
  {
    // Fit the 16:9 canvas to the screen height; center it horizontally.
    x_scale = target_aspect / aspect;
    x_shift = base_w * (1.0f - x_scale) * 0.5f;
  }
  if (!(x_scale > 0.05f && x_scale < 20.0f))
    x_scale = 1.0f;
  if (!(y_scale > 0.05f && y_scale < 20.0f))
    y_scale = 1.0f;

  out->x_scale = x_scale;
  out->y_scale = y_scale;
  out->x_shift = x_shift;
  out->y_shift = y_shift;
}

// On aspects narrower than 16:9 the centered canvas shrink pulls top/bottom
// UI rows away from screen edges.  Identify elements that sit in the top or
// bottom bands and return -1 (top) / +1 (bottom) / 0 (keep centered).  The
// caller translates the whole element without changing its scale, so element
// sizes (including centered artwork such as the title logo) stay unchanged.
static int render2d_widescreen_edge_zone(
    float x_min, float x_max, float y_min, float y_max,
    float base_w, float base_h)
{
  if (base_w <= 1.0f || base_h <= 1.0f)
    return 0;
  if (x_min < -base_w * 0.10f || x_max > base_w * 1.10f ||
      y_min < -base_h * 0.10f || y_max > base_h * 1.10f)
    return 0;
  const float center_x = (x_min + x_max) * 0.5f;
  const float center_y = (y_min + y_max) * 0.5f;
  if (y_max <= base_h * 0.18f)
    return -1;
  if (y_max <= base_h * 0.30f &&
      (center_x <= base_w * 0.25f || center_x >= base_w * 0.79f))
    return -1;
  if (center_y >= base_h * 0.79f)
    return 1;
  return 0;
}

static int render2d_widescreen_text_zone(
    float x, float y, float base_w, float base_h)
{
  if (base_w <= 1.0f || base_h <= 1.0f)
    return 0;
  if (y <= base_h * 0.18f)
    return -1;
  if (y <= base_h * 0.30f && (x <= base_w * 0.25f || x >= base_w * 0.70f))
    return -1;
  if (y >= base_h * 0.78f)
    return 1;
  return 0;
}

static float render2d_widescreen_zone_shift(
    int zone, const Render2DCanvasTransform* transform)
{
  if (zone < 0)
    return -transform->y_shift;
  if (zone > 0)
    return transform->y_shift;
  return 0.0f;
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
  Render2DCanvasTransform transform;
  render2d_widescreen_canvas_transform(ctx, &base_w, &base_h, &transform);
  const float x_scale = transform.x_scale;
  const float y_scale = transform.y_scale;
  const float x_shift = transform.x_shift;
  const float y_shift = transform.y_shift;

  float min_x = 1.0e30f;
  float max_x = -1.0e30f;
  float min_y = 1.0e30f;
  float max_y = -1.0e30f;
  for (u32 i = 0; i < count; ++i)
  {
    const u8* q = quads + i * RENDER2D_UI_QUAD_BYTES;
    for (u32 v = 0; v < 4u; ++v)
    {
      const u8* p = q + v * RENDER2D_UI_VERTEX_BYTES;
      const float x = render2d_load_f32(p);
      const float y = render2d_load_f32(p + 4u);
      if (x < min_x) min_x = x;
      if (x > max_x) max_x = x;
      if (y < min_y) min_y = y;
      if (y > max_y) max_y = y;
    }
  }
  const bool full_frame = render2d_rect_covers_full_frame(
      min_x, max_x, min_y, max_y, base_w, base_h);

  for (u32 i = 0; i < count; ++i)
  {
    u8* q = quads + i * RENDER2D_UI_QUAD_BYTES;
    int zone = 0;
    if (!full_frame && y_scale < 0.9999f)
    {
      float qx0 = 1.0e30f, qx1 = -1.0e30f;
      float qy0 = 1.0e30f, qy1 = -1.0e30f;
      for (u32 v = 0; v < 4u; ++v)
      {
        const u8* p = q + v * RENDER2D_UI_VERTEX_BYTES;
        const float x = render2d_load_f32(p);
        const float y = render2d_load_f32(p + 4u);
        if (x < qx0) qx0 = x;
        if (x > qx1) qx1 = x;
        if (y < qy0) qy0 = y;
        if (y > qy1) qy1 = y;
      }
      zone = render2d_widescreen_edge_zone(qx0, qx1, qy0, qy1,
                                           base_w, base_h);
    }
    const float zone_shift =
        full_frame ? 0.0f : render2d_widescreen_zone_shift(zone, &transform);
    for (u32 v = 0; v < 4u; ++v)
    {
      u8* p = q + v * RENDER2D_UI_VERTEX_BYTES;
      const float x = render2d_load_f32(p);
      const float y = render2d_load_f32(p + 4u);
      const float new_x = full_frame ? x : x * x_scale + x_shift;
      const float new_y = full_frame ? y : y * y_scale + y_shift + zone_shift;
      render2d_store_f32(p, new_x);
      render2d_store_f32(p + 4u, new_y);
    }
  }
  render2d_ui_queue_transformed = 1;
}
// The game's UI layout also draws certain custom image widgets (for example
// the save-file character/Mii picture) as immediate-mode vertex arrays through
// 0x8011CEA8 rather than through the global UI quad queue.  Apply the same
// centered 16:9 canvas transform to the four full-float vertices emitted by
// those UI layout helpers.
static bool render2d_is_ui_widget_call_site(u32 lr)
{
  switch (lr & ~3u)
  {
  case 0x8019CAF8u:
  case 0x8023DCE8u:
  case 0x80281218u:
  case 0x802CC314u:
  case 0x802F0094u:
    return true;
  default:
    return false;
  }
}

static void render2d_widescreen_transform_ui_widget(
    CPUState* ctx, u8* data, u32 prim_idx, u32 fmt, u32 count)
{
  if (!colors_hle_render2d_widescreen_enabled())
    return;
  // fmt 4 is the full-float position/color/texture vertex layout used by the
  // UI layout image helpers; they draw one triangle-strip quad.
  if (prim_idx != 1u || fmt != 4u || count != 4u)
    return;
  if (!render2d_is_ui_widget_call_site(ctx->lr))
    return;

  float base_w = RENDER2D_UI_BASE_WIDTH;
  float base_h = RENDER2D_UI_BASE_HEIGHT;
  Render2DCanvasTransform transform;
  render2d_widescreen_canvas_transform(ctx, &base_w, &base_h, &transform);

  // Full-frame image widgets (the result-screen background, for example) are
  // backdrops and must keep covering the whole output frame instead of being
  // shrunk into the centered 16:9 UI canvas.
  float min_x = 1.0e30f;
  float max_x = -1.0e30f;
  float min_y = 1.0e30f;
  float max_y = -1.0e30f;
  for (u32 i = 0; i < count; ++i)
  {
    const u8* v = data + i * 24u;
    const float x = render2d_load_f32(v);
    const float y = render2d_load_f32(v + 4u);
    if (x < min_x) min_x = x;
    if (x > max_x) max_x = x;
    if (y < min_y) min_y = y;
    if (y > max_y) max_y = y;
  }
  if (render2d_rect_covers_full_frame(min_x, max_x, min_y, max_y,
                                      base_w, base_h))
    return;

  int zone = 0;
  if (transform.y_scale < 0.9999f)
    zone = render2d_widescreen_edge_zone(min_x, max_x, min_y, max_y,
                                         base_w, base_h);
  const float zone_shift =
      render2d_widescreen_zone_shift(zone, &transform);
  for (u32 i = 0; i < count; ++i)
  {
    u8* v = data + i * 24u;
    const float x = render2d_load_f32(v);
    const float y = render2d_load_f32(v + 4u);
    render2d_store_f32(v, x * transform.x_scale + transform.x_shift);
    render2d_store_f32(v + 4u,
                       y * transform.y_scale + transform.y_shift + zone_shift);
  }
}

// Text glyphs are drawn one quad at a time by 0x805C4540, which reads the
// writer's scale fields at +36/+40 to size the glyph and receives its top-left
// position in f1/f2.  Scale the position and temporarily scale those fields so
// the glyph quad matches the rest of the UI canvas; restore them right after
// the call returns (at 0x805C4514) so text layout measurements stay unchanged.
static struct
{
  u8* scale_ptr;
  u32 orig_scale_x;
  u32 orig_scale_y;
  int pending;
} render2d_text_scale_restore;

static void render2d_restore_text_scale(void)
{
  if (render2d_text_scale_restore.pending &&
      render2d_text_scale_restore.scale_ptr)
  {
    render2d_store_be32(render2d_text_scale_restore.scale_ptr + 0u,
                        render2d_text_scale_restore.orig_scale_x);
    render2d_store_be32(render2d_text_scale_restore.scale_ptr + 4u,
                        render2d_text_scale_restore.orig_scale_y);
  }
  render2d_text_scale_restore.pending = 0;
  render2d_text_scale_restore.scale_ptr = NULL;
}

static inline float render2d_fpr_f32(CPUState* ctx, u8 reg)
{
  const u32 bits = colors_hle_fpr_f32_bits(ctx, reg);
  float f;
  memcpy(&f, &bits, sizeof(f));
  return f;
}

static inline void render2d_set_fpr_f32(CPUState* ctx, u8 reg, float f)
{
  ctx->fpr[reg] = (f64)f;
  ctx->ps1[reg] = (f64)f;
}

__attribute__((visibility("hidden"))) bool colors_hle_render2d_805c4540(
    CPUState* cpu)
{
  render2d_restore_text_scale();
  if (!colors_hle_render2d_widescreen_enabled())
    return false;

  float base_w = RENDER2D_UI_BASE_WIDTH;
  float base_h = RENDER2D_UI_BASE_HEIGHT;
  Render2DCanvasTransform transform;
  render2d_widescreen_canvas_transform(cpu, &base_w, &base_h, &transform);
  const float x = render2d_fpr_f32(cpu, 1u);
  const float y = render2d_fpr_f32(cpu, 2u);
  int zone = 0;
  if (transform.y_scale < 0.9999f)
    zone = render2d_widescreen_text_zone(x, y, base_w, base_h);
  const float zone_shift =
      render2d_widescreen_zone_shift(zone, &transform);
  render2d_set_fpr_f32(cpu, 1u, x * transform.x_scale + transform.x_shift);
  render2d_set_fpr_f32(cpu, 2u,
                       y * transform.y_scale + transform.y_shift + zone_shift);

  u8* fields = colors_hle_guest_ptr(cpu, cpu->gpr[3] + 36u, 8u);
  if (fields)
  {
    const u32 sx = render2d_load_be32(fields + 0u);
    const u32 sy = render2d_load_be32(fields + 4u);
    render2d_store_f32(fields + 0u,
                       render2d_load_f32(fields + 0u) * transform.x_scale);
    render2d_store_f32(fields + 4u,
                       render2d_load_f32(fields + 4u) * transform.y_scale);
    render2d_text_scale_restore.scale_ptr = fields;
    render2d_text_scale_restore.orig_scale_x = sx;
    render2d_text_scale_restore.orig_scale_y = sy;
    render2d_text_scale_restore.pending = 1;
  }
  return false;
}

__attribute__((visibility("hidden"))) bool colors_hle_render2d_805c4514(
    CPUState* cpu)
{
  (void)cpu;
  render2d_restore_text_scale();
  return false;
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

// The UI-attached NW4R EF effects (result-screen hit sparkles and the wisp
// gauge activation effect) are spawned in the OverFrame draw order.  That pass
// replaces GX's projection with a fixed orthographic matrix (left/bottom zero,
// right/top from the 640x480 UI screen) that maps UI pixel space directly to
// the framebuffer, so unlike the queued UI, text and custom widgets it was not
// following the centered 16:9 canvas transform.  Scale the orthographic
// projection's screen axes at the GXSetProjection call from that pass
// (0x800B4974 calls 0x8036ED10 at 0x800B49AC) so OverFrame particles stay
// aligned and proportioned with the rest of the UI on non-16:9 surfaces.
//
// The loading-screen planet is a G3D scene rendered with its own orthographic
// camera (NW4R G3D applies it through GXSetProjection at 0x805B2334).  GX's
// widescreen aspect hack only adjusts perspective projections, so this
// orthographic camera also needs the same centered 16:9 canvas scale.  Its
// projection matrix is cached in the camera object (dirty bit 0x80 in the
// camera flags at +112), so clear that bit after scaling: the camera wrapper
// rebuilds the untransformed matrix on the next call instead of compounding
// the scale on the cached matrix.
//
// The SFD video player draws its frame through the same 640x480 2D renderer
// and installs its own orthographic projection through 0x8011CF84 at the
// 0x801758EC call site.  Scale that projection too so movies keep their 16:9
// aspect ratio on non-16:9 outputs instead of stretching to the window.
__attribute__((visibility("hidden"))) bool colors_hle_render2d_8036ed10(
    CPUState* cpu)
{
  if (!colors_hle_render2d_widescreen_enabled())
    return false;
  const u32 lr = cpu->lr & ~3u;
  const bool overframe = lr == 0x800B49B0u;
  const bool loading_scene_camera =
      lr == 0x805B2334u && cpu->gpr[4] == 1u;
  const bool movie_player = lr == 0x801758ECu && cpu->gpr[4] == 1u;
  if (!overframe && !loading_scene_camera && !movie_player)
    return false;
  u8* matrix = colors_hle_guest_ptr(cpu, cpu->gpr[3], 64u);
  if (!matrix)
    return false;

  float base_w = RENDER2D_UI_BASE_WIDTH;
  float base_h = RENDER2D_UI_BASE_HEIGHT;
  Render2DCanvasTransform transform;
  render2d_widescreen_canvas_transform(cpu, &base_w, &base_h, &transform);
  const float x_scale = transform.x_scale;
  const float y_scale = transform.y_scale;
  const float x_shift = transform.x_shift;
  const float y_shift = transform.y_shift;
  if (x_scale == 1.0f && y_scale == 1.0f &&
      x_shift == 0.0f && y_shift == 0.0f)
    return false;

  // The transform maps framebuffer pixels to NDC as:
  //   ndc' = scale * ndc + c
  // with c derived from the centered shift.  Apply that row-wise to the
  // orthographic projection matrix (row3=[0,0,0,1] for this projection).
  const float c_x = x_scale + 2.0f * x_shift / base_w - 1.0f;
  const float c_y = 1.0f - y_scale - 2.0f * y_shift / base_h;
  float row3[4];
  for (u32 i = 0; i < 4u; ++i)
    row3[i] = render2d_load_f32(matrix + 48u + i * 4u);
  for (u32 i = 0; i < 4u; ++i)
  {
    const u32 off_x = i * 4u;
    const u32 off_y = 16u + i * 4u;
    const float row0 = render2d_load_f32(matrix + off_x);
    const float row1 = render2d_load_f32(matrix + off_y);
    render2d_store_f32(matrix + off_x, x_scale * row0 + c_x * row3[i]);
    render2d_store_f32(matrix + off_y, y_scale * row1 + c_y * row3[i]);
  }
  if (loading_scene_camera)
  {
    const u32 camera = cpu->gpr[31];
    if (camera != 0u && cpu->gpr[3] == camera + 48u)
    {
      u8* flags = colors_hle_guest_ptr(cpu, camera + 112u, 4u);
      if (flags)
        render2d_store_be32(flags, render2d_load_be32(flags) & ~0x80u);
    }
  }
  return false;
}
