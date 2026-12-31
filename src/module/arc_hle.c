// ColorsRecomp: native HLE for the NW4R ARC archive filesystem.
//
// The U8 archive stays in guest memory.  These handlers implement the ARC
// library's path lookup, file/directory metadata access, directory iteration
// and path formatting directly against that memory while preserving the guest
// ARCHandle/ARCFileInfo/ARCDir layouts and observable side effects.

#include "arc_hle.h"
#include "hle_support.h"

#include <string.h>

#define AR_MAX_PATH 1024u
#define AR_MAX_DEPTH 64u

static inline u32 ar_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
         ((u32)p[2] << 8) | (u32)p[3];
}

static inline void ar_put_be32(u8* p, u32 value)
{
  p[0] = (u8)(value >> 24);
  p[1] = (u8)(value >> 16);
  p[2] = (u8)(value >> 8);
  p[3] = (u8)value;
}

// Same mapping rules as colors_guest_ptr() in batch_dispatch.c, kept local so
// the hot archive lookups avoid a host-call for normal RAM/MEM2 accesses.
static inline u8* ar_guest_ptr(CPUState* cpu, u32 addr, u32 len)
{
  if ((addr & 0x80000000u) != 0u)
  {
    const u32 off = addr & 0x3FFFFFFFu;
    if ((u64)off + (u64)len <= (u64)cpu->ram_size)
      return cpu->ram + off;
    if (cpu->exram && off >= 0x10000000u)
    {
      const u32 eoff = off - 0x10000000u;
      if ((u64)eoff + (u64)len <= (u64)cpu->exram_size)
        return cpu->exram + eoff;
    }
  }
  return colors_hle_guest_ptr(cpu, addr, len);
}

static inline bool ar_read_u8(CPUState* cpu, u32 addr, u8* out)
{
  const u8* p = ar_guest_ptr(cpu, addr, 1u);
  if (!p)
    return false;
  *out = *p;
  return true;
}

static inline bool ar_read_u32(CPUState* cpu, u32 addr, u32* out)
{
  const u8* p = ar_guest_ptr(cpu, addr, 4u);
  if (!p)
    return false;
  *out = ar_be32(p);
  return true;
}

static bool ar_read_cstr(CPUState* cpu, u32 addr, char* out, u32 cap)
{
  if (!out || cap == 0u)
    return false;
  u32 i = 0;
  const u8* base = NULL;
  u32 avail = 0;
  if ((addr & 0x80000000u) != 0u)
  {
    const u32 off = addr & 0x3FFFFFFFu;
    if (off < cpu->ram_size)
    {
      base = cpu->ram + off;
      avail = cpu->ram_size - off;
    }
    else if (cpu->exram && off >= 0x10000000u)
    {
      const u32 eoff = off - 0x10000000u;
      if (eoff < cpu->exram_size)
      {
        base = cpu->exram + eoff;
        avail = cpu->exram_size - eoff;
      }
    }
  }
  if (base)
  {
    const u32 limit = avail < cap ? avail : cap;
    while (i < limit)
    {
      const u8 c = base[i];
      out[i] = (char)c;
      if (c == 0u)
        return true;
      ++i;
    }
  }
  while (i < cap)
  {
    u8 c = 0;
    if (!ar_read_u8(cpu, addr + i, &c))
      return false;
    out[i] = (char)c;
    if (c == 0u)
      return true;
    ++i;
  }
  return false;
}

static inline u8 ar_fold(u8 c)
{
  // The guest library folds ASCII A-Z with its locale's lowercase table; all
  // other byte values compare unchanged.
  return (c >= (u8)'A' && c <= (u8)'Z') ? (u8)(c + 0x20u) : c;
}

typedef struct ArHandle
{
  u32 archive;
  u32 root;
  u32 data;
  u32 nodes;
  u32 strings;
  u32 header_size;
  u32 current_dir;
} ArHandle;

static bool ar_handle_load(CPUState* cpu, u32 addr, ArHandle* h, u8** raw_out)
{
  u8* p = ar_guest_ptr(cpu, addr, 28u);
  if (!p)
    return false;
  h->archive = ar_be32(p + 0u);
  h->root = ar_be32(p + 4u);
  h->data = ar_be32(p + 8u);
  h->nodes = ar_be32(p + 12u);
  h->strings = ar_be32(p + 16u);
  h->header_size = ar_be32(p + 20u);
  h->current_dir = ar_be32(p + 24u);
  if (raw_out)
    *raw_out = p;
  return true;
}

static bool ar_node_read(CPUState* cpu, const ArHandle* h, u32 entry,
                         u32* w0, u32* w1, u32* w2)
{
  const u32 addr = h->root + entry * 12u;
  const u8* p = ar_guest_ptr(cpu, addr, 12u);
  if (!p)
    return false;
  *w0 = ar_be32(p + 0u);
  *w1 = ar_be32(p + 4u);
  *w2 = ar_be32(p + 8u);
  return true;
}

// ARCConvertPathToEntrynum (0x8039C520).
static bool ar_convert_path(CPUState* cpu, const ArHandle* h, const char* path,
                            s32* out_entry)
{
  u32 current = h->current_dir;
  const char* p = path;

  for (;;)
  {
    const u8 c = (u8)*p;
    if (c == 0u)
    {
      *out_entry = (s32)current;
      return true;
    }
    if (c == '/')
    {
      current = 0u;
      ++p;
      continue;
    }
    if (c == '.')
    {
      const u8 c1 = (u8)p[1];
      if (c1 == '.')
      {
        const u8 c2 = (u8)p[2];
        if (c2 == '/')
        {
          u32 w0 = 0, w1 = 0, w2 = 0;
          if (!ar_node_read(cpu, h, current, &w0, &w1, &w2))
            return false;
          current = w1;
          p += 3;
          continue;
        }
        if (c2 == 0u)
        {
          u32 w0 = 0, w1 = 0, w2 = 0;
          if (!ar_node_read(cpu, h, current, &w0, &w1, &w2))
            return false;
          *out_entry = (s32)w1;
          return true;
        }
      }
      else
      {
        if (c1 == '/')
        {
          p += 2;
          continue;
        }
        if (c1 == 0u)
        {
          *out_entry = (s32)current;
          return true;
        }
      }
    }

    const char* comp = p;
    const char* q = p;
    while (*q != 0 && *q != '/')
      ++q;
    const bool trailing_slash = (*q == '/');

    u32 cw0 = 0, cw1 = 0, end = 0;
    if (!ar_node_read(cpu, h, current, &cw0, &cw1, &end))
      return false;

    u32 child = current + 1u;
    bool matched = false;
    while (child < end)
    {
      u32 nw0 = 0, nw1 = 0, nw2 = 0;
      if (!ar_node_read(cpu, h, child, &nw0, &nw1, &nw2))
        return false;
      const bool is_dir = (nw0 & 0xFF000000u) != 0u;
      if (!is_dir && trailing_slash)
      {
        ++child;
        continue;
      }

      const u32 name_addr = h->strings + (nw0 & 0x00FFFFFFu);
      // The guest path walker explicitly ignores entries whose complete name
      // is "." (it advances by one node, without using the directory end).
      u8 n0 = 0;
      if (!ar_read_u8(cpu, name_addr, &n0))
        return false;
      if (n0 == '.')
      {
        u8 n1 = 0;
        if (!ar_read_u8(cpu, name_addr + 1u, &n1))
          return false;
        if (n1 == 0u)
        {
          ++child;
          continue;
        }
      }
      u32 k = 0;
      bool equal = false;
      for (;;)
      {
        u8 nc = 0;
        if (!ar_read_u8(cpu, name_addr + k, &nc))
          return false;
        if (nc == 0u)
        {
          const u8 pc = (u8)comp[k];
          equal = (pc == 0u || pc == '/');
          break;
        }
        const u8 pc = (u8)comp[k];
        if (ar_fold(nc) != ar_fold(pc))
        {
          equal = false;
          break;
        }
        ++k;
      }

      if (equal)
      {
        if (!trailing_slash)
        {
          *out_entry = (s32)child;
          return true;
        }
        current = child;
        p = q + 1;
        matched = true;
        break;
      }

      if (is_dir)
        child = nw2;
      else
        ++child;
    }

    if (!matched)
    {
      *out_entry = -1;
      return true;
    }
  }
}

// Append "/<name>" to the guest path buffer using the ARC library's exact
// truncation rule: nothing is appended once len == capacity, otherwise the
// separator is written first and the name is copied only while space remains
// (no terminator is written by this helper).
static bool ar_append_path_segment(CPUState* cpu, u32 buf, u32 cap, u32* len_io,
                                   u32 name_addr)
{
  const u32 len = *len_io;
  if (len == cap)
    return true;
  u8* slash = ar_guest_ptr(cpu, buf + len, 1u);
  if (!slash)
    return false;
  *slash = '/';
  const u32 next = len + 1u;
  const u32 avail = cap - next;
  u32 copied = 0;
  while (copied < avail)
  {
    u8 c = 0;
    if (!ar_read_u8(cpu, name_addr + copied, &c))
      return false;
    if (c == 0u)
      break;
    u8* dst = ar_guest_ptr(cpu, buf + next + copied, 1u);
    if (!dst)
      return false;
    *dst = c;
    ++copied;
  }
  *len_io = next + copied;
  return true;
}

static bool ar_collect_names(CPUState* cpu, const ArHandle* h, u32 entry,
                             u32 names[AR_MAX_DEPTH], u32* count)
{
  u32 n = 0;
  u32 cur = entry;
  while (cur != 0u)
  {
    if (n >= AR_MAX_DEPTH)
      return false;
    u32 w0 = 0, w1 = 0, w2 = 0;
    if (!ar_node_read(cpu, h, cur, &w0, &w1, &w2))
      return false;
    names[n++] = h->strings + (w0 & 0x00FFFFFFu);
    cur = w1;
  }
  *count = n;
  return true;
}

// 0x8039C180: ARCInitHandle.
static bool ar_8039c180(CPUState* cpu)
{
  const u32 archive = cpu->gpr[3];
  const u32 handle = cpu->gpr[4];
  const u8* hdr = ar_guest_ptr(cpu, archive, 16u);
  if (!hdr)
    return false;
  if (ar_be32(hdr) != 0x55AA382Du)
    return false; // let the original report the bad format

  const u32 root_off = ar_be32(hdr + 4u);
  const u32 data_off = ar_be32(hdr + 12u);
  const u32 root = archive + root_off;
  const u8* root_node = ar_guest_ptr(cpu, root, 12u);
  if (!root_node)
    return false;
  const u32 node_count = ar_be32(root_node + 8u);

  u8* out = ar_guest_ptr(cpu, handle, 28u);
  if (!out)
    return false;
  ar_put_be32(out + 0u, archive);
  ar_put_be32(out + 4u, root);
  ar_put_be32(out + 8u, archive + data_off);
  ar_put_be32(out + 12u, node_count);
  ar_put_be32(out + 16u, root + node_count * 12u);
  ar_put_be32(out + 20u, ar_be32(hdr + 8u));
  ar_put_be32(out + 24u, 0u);

  cpu->gpr[3] = 1u;
  cpu->downcount -= 30;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039C220: ARCOpen.
static bool ar_8039c220(CPUState* cpu)
{
  const u32 handle_addr = cpu->gpr[3];
  const u32 path_addr = cpu->gpr[4];
  const u32 info_addr = cpu->gpr[5];
  char path[AR_MAX_PATH];
  if (!ar_read_cstr(cpu, path_addr, path, (u32)sizeof(path)))
    return false;
  ArHandle h;
  if (!ar_handle_load(cpu, handle_addr, &h, NULL))
    return false;

  s32 entry = -1;
  if (!ar_convert_path(cpu, &h, path, &entry))
    return false;

  u32 result = 0u;
  if (entry >= 0)
  {
    u32 w0 = 0, w1 = 0, w2 = 0;
    if (!ar_node_read(cpu, &h, (u32)entry, &w0, &w1, &w2))
      return false;
    if ((w0 & 0xFF000000u) == 0u)
    {
      u8* info = ar_guest_ptr(cpu, info_addr, 12u);
      if (!info)
        return false;
      ar_put_be32(info + 0u, handle_addr);
      ar_put_be32(info + 4u, w1);
      ar_put_be32(info + 8u, w2);
      result = 1u;
    }
  }

  cpu->gpr[3] = result;
  cpu->downcount -= (s64)(24u + strlen(path) * 2u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039C4D0: ARCFastOpen (open by entry number).
static bool ar_8039c4d0(CPUState* cpu)
{
  const u32 handle_addr = cpu->gpr[3];
  const s32 entry = (s32)cpu->gpr[4];
  const u32 info_addr = cpu->gpr[5];
  ArHandle h;
  if (!ar_handle_load(cpu, handle_addr, &h, NULL))
    return false;

  u32 result = 0u;
  if (entry >= 0 && (u32)entry < h.nodes)
  {
    u32 w0 = 0, w1 = 0, w2 = 0;
    if (!ar_node_read(cpu, &h, (u32)entry, &w0, &w1, &w2))
      return false;
    if ((w0 & 0xFF000000u) == 0u)
    {
      u8* info = ar_guest_ptr(cpu, info_addr, 12u);
      if (!info)
        return false;
      ar_put_be32(info + 0u, handle_addr);
      ar_put_be32(info + 4u, w1);
      ar_put_be32(info + 8u, w2);
      result = 1u;
    }
  }

  cpu->gpr[3] = result;
  cpu->downcount -= 14;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039C520: ARCConvertPathToEntrynum.
static bool ar_8039c520(CPUState* cpu)
{
  const u32 handle_addr = cpu->gpr[3];
  const u32 path_addr = cpu->gpr[4];
  char path[AR_MAX_PATH];
  if (!ar_read_cstr(cpu, path_addr, path, (u32)sizeof(path)))
    return false;
  ArHandle h;
  if (!ar_handle_load(cpu, handle_addr, &h, NULL))
    return false;
  s32 entry = -1;
  if (!ar_convert_path(cpu, &h, path, &entry))
    return false;
  cpu->gpr[3] = (u32)entry;
  cpu->downcount -= (s64)(20u + strlen(path) * 2u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039C7A0: build the slash-separated path for an entry into a buffer,
// returning the number of bytes written (without a terminator).
static bool ar_8039c7a0(CPUState* cpu)
{
  const u32 handle_addr = cpu->gpr[3];
  const u32 entry = cpu->gpr[4];
  const u32 buf = cpu->gpr[5];
  const u32 cap = cpu->gpr[6];
  ArHandle h;
  if (!ar_handle_load(cpu, handle_addr, &h, NULL))
    return false;
  if (entry == 0u)
  {
    cpu->gpr[3] = 0u;
    cpu->downcount -= 8;
    cpu->pc = cpu->lr & ~3u;
    return true;
  }

  u32 names[AR_MAX_DEPTH];
  u32 count = 0;
  if (!ar_collect_names(cpu, &h, entry, names, &count))
    return false;
  u32 len = 0;
  for (u32 i = count; i > 0; --i)
  {
    if (!ar_append_path_segment(cpu, buf, cap, &len, names[i - 1u]))
      return false;
  }
  cpu->gpr[3] = len;
  cpu->downcount -= (s64)(12u + count * 8u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039C970: format the current directory path (always with a trailing '/'
// when it names a directory) and return whether it fit in the buffer.
static bool ar_8039c970(CPUState* cpu)
{
  const u32 handle_addr = cpu->gpr[3];
  const u32 buf = cpu->gpr[4];
  const u32 cap = cpu->gpr[5];
  if (cap == 0u)
    return false;
  ArHandle h;
  if (!ar_handle_load(cpu, handle_addr, &h, NULL))
    return false;

  u32 names[AR_MAX_DEPTH];
  u32 count = 0;
  if (!ar_collect_names(cpu, &h, h.current_dir, names, &count))
    return false;
  u32 len = 0;
  for (u32 i = count; i > 0; --i)
  {
    if (!ar_append_path_segment(cpu, buf, cap, &len, names[i - 1u]))
      return false;
  }

  u32 result = 0u;
  if (len == cap)
  {
    u8* term = ar_guest_ptr(cpu, buf + cap - 1u, 1u);
    if (!term)
      return false;
    *term = 0u;
  }
  else
  {
    u32 w0 = 0, w1 = 0, w2 = 0;
    if (!ar_node_read(cpu, &h, h.current_dir, &w0, &w1, &w2))
      return false;
    const bool is_dir = (w0 & 0xFF000000u) != 0u;
    if (is_dir)
    {
      if (len == cap - 1u)
      {
        u8* term = ar_guest_ptr(cpu, buf + len, 1u);
        if (!term)
          return false;
        *term = 0u;
      }
      else
      {
        u8* slash = ar_guest_ptr(cpu, buf + len, 1u);
        if (!slash)
          return false;
        *slash = '/';
        u8* term = ar_guest_ptr(cpu, buf + len + 1u, 1u);
        if (!term)
          return false;
        *term = 0u;
        result = 1u;
      }
    }
    else
    {
      u8* term = ar_guest_ptr(cpu, buf + len, 1u);
      if (!term)
        return false;
      *term = 0u;
      result = 1u;
    }
  }

  cpu->gpr[3] = result;
  cpu->downcount -= (s64)(16u + count * 8u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CBA0: get the file data pointer from an ARCFileInfo.
static bool ar_8039cba0(CPUState* cpu)
{
  const u32 info = cpu->gpr[3];
  u32 handle = 0, offset = 0, archive = 0;
  if (!ar_read_u32(cpu, info, &handle) ||
      !ar_read_u32(cpu, info + 4u, &offset) ||
      !ar_read_u32(cpu, handle, &archive))
    return false;
  cpu->gpr[3] = archive + offset;
  cpu->downcount -= 6;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CBC0: get the file offset.
static bool ar_8039cbc0(CPUState* cpu)
{
  u32 offset = 0;
  if (!ar_read_u32(cpu, cpu->gpr[3] + 4u, &offset))
    return false;
  cpu->gpr[3] = offset;
  cpu->downcount -= 3;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CBD0: get the file size.
static bool ar_8039cbd0(CPUState* cpu)
{
  u32 size = 0;
  if (!ar_read_u32(cpu, cpu->gpr[3] + 8u, &size))
    return false;
  cpu->gpr[3] = size;
  cpu->downcount -= 3;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CBE0: constant helper (always returns true).
static bool ar_8039cbe0(CPUState* cpu)
{
  cpu->gpr[3] = 1u;
  cpu->downcount -= 2;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CBF0: set the current directory from a path.
static bool ar_8039cbf0(CPUState* cpu)
{
  const u32 handle_addr = cpu->gpr[3];
  const u32 path_addr = cpu->gpr[4];
  char path[AR_MAX_PATH];
  if (!ar_read_cstr(cpu, path_addr, path, (u32)sizeof(path)))
    return false;
  ArHandle h;
  u8* raw = NULL;
  if (!ar_handle_load(cpu, handle_addr, &h, &raw))
    return false;
  s32 entry = -1;
  if (!ar_convert_path(cpu, &h, path, &entry))
    return false;

  u32 result = 0u;
  if (entry >= 0)
  {
    u32 w0 = 0, w1 = 0, w2 = 0;
    if (!ar_node_read(cpu, &h, (u32)entry, &w0, &w1, &w2))
      return false;
    if ((w0 & 0xFF000000u) != 0u)
    {
      ar_put_be32(raw + 24u, (u32)entry);
      result = 1u;
    }
  }

  cpu->gpr[3] = result;
  cpu->downcount -= (s64)(20u + strlen(path) * 2u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CC50: open a directory iterator on a path.
static bool ar_8039cc50(CPUState* cpu)
{
  const u32 handle_addr = cpu->gpr[3];
  const u32 path_addr = cpu->gpr[4];
  const u32 dir_addr = cpu->gpr[5];
  char path[AR_MAX_PATH];
  if (!ar_read_cstr(cpu, path_addr, path, (u32)sizeof(path)))
    return false;
  ArHandle h;
  if (!ar_handle_load(cpu, handle_addr, &h, NULL))
    return false;
  s32 entry = -1;
  if (!ar_convert_path(cpu, &h, path, &entry))
    return false;

  u32 result = 0u;
  if (entry >= 0)
  {
    u32 w0 = 0, w1 = 0, w2 = 0;
    if (!ar_node_read(cpu, &h, (u32)entry, &w0, &w1, &w2))
      return false;
    if ((w0 & 0xFF000000u) != 0u)
    {
      u8* dir = ar_guest_ptr(cpu, dir_addr, 16u);
      if (!dir)
        return false;
      ar_put_be32(dir + 0u, handle_addr);
      ar_put_be32(dir + 4u, (u32)entry);
      ar_put_be32(dir + 8u, (u32)entry + 1u);
      ar_put_be32(dir + 12u, w2);
      result = 1u;
    }
  }

  cpu->gpr[3] = result;
  cpu->downcount -= (s64)(20u + strlen(path) * 2u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CCD0: read the next directory entry.
static bool ar_8039ccd0(CPUState* cpu)
{
  const u32 dir_addr = cpu->gpr[3];
  const u32 entry_addr = cpu->gpr[4];
  const u8* dir = ar_guest_ptr(cpu, dir_addr, 16u);
  if (!dir)
    return false;
  // The guest writes the output entry as it walks and reads the iterator
  // fields from memory each iteration.  Aliasing between the two structs is
  // not a supported use case; fall back rather than emulate it incorrectly.
  if (entry_addr < dir_addr + 16u && dir_addr < entry_addr + 16u)
    return false;
  u8* entry_out = ar_guest_ptr(cpu, entry_addr, 16u);
  if (!entry_out)
    return false;

  const u32 handle_addr = ar_be32(dir + 0u);
  const u32 base = ar_be32(dir + 4u);
  u32 idx = ar_be32(dir + 8u);
  const u32 end = ar_be32(dir + 12u);
  ArHandle h;
  if (!ar_handle_load(cpu, handle_addr, &h, NULL))
    return false;

  u32 steps = 0;
  u32 result = 0u;
  for (;;)
  {
    if (!(idx > base && end > idx))
      break;
    ++steps;
    u32 w0 = 0, w1 = 0, w2 = 0;
    if (!ar_node_read(cpu, &h, idx, &w0, &w1, &w2))
      return false;
    const u32 is_dir = (w0 & 0xFF000000u) != 0u ? 1u : 0u;
    const u32 name_addr = h.strings + (w0 & 0x00FFFFFFu);

    ar_put_be32(entry_out + 0u, handle_addr);
    ar_put_be32(entry_out + 4u, idx);
    ar_put_be32(entry_out + 8u, is_dir);
    ar_put_be32(entry_out + 12u, name_addr);

    u8 c0 = 0;
    if (!ar_read_u8(cpu, name_addr, &c0))
      return false;
    if (c0 == '.')
    {
      u8 c1 = 0;
      if (!ar_read_u8(cpu, name_addr + 1u, &c1))
        return false;
      if (c1 == 0u)
      {
        ++idx;
        continue;
      }
    }

    const u32 next = is_dir ? w2 : (idx + 1u);
    ar_put_be32((u8*)dir + 8u, next);
    result = 1u;
    break;
  }

  cpu->gpr[3] = result;
  cpu->downcount -= (s64)(12u + steps * 8u);
  cpu->pc = cpu->lr & ~3u;
  return true;
}

// 0x8039CD90: constant true helper.
static bool ar_8039cd90(CPUState* cpu)
{
  cpu->gpr[3] = 1u;
  cpu->downcount -= 2;
  cpu->pc = cpu->lr & ~3u;
  return true;
}

const ColorsArcHleEntry colors_arc_hle_entries[] = {
  { 0x8039C180u, ar_8039c180 },
  { 0x8039C220u, ar_8039c220 },
  { 0x8039C4D0u, ar_8039c4d0 },
  { 0x8039C520u, ar_8039c520 },
  { 0x8039C7A0u, ar_8039c7a0 },
  { 0x8039C970u, ar_8039c970 },
  { 0x8039CBA0u, ar_8039cba0 },
  { 0x8039CBC0u, ar_8039cbc0 },
  { 0x8039CBD0u, ar_8039cbd0 },
  { 0x8039CBE0u, ar_8039cbe0 },
  { 0x8039CBF0u, ar_8039cbf0 },
  { 0x8039CC50u, ar_8039cc50 },
  { 0x8039CCD0u, ar_8039ccd0 },
  { 0x8039CD90u, ar_8039cd90 },
};
const unsigned colors_arc_hle_entry_count =
    (unsigned)(sizeof(colors_arc_hle_entries) / sizeof(colors_arc_hle_entries[0]));
