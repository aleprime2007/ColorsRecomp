// ColorsRecomp: high-level emulation of the CRI FS binder/loader path.
//
// The game's statically recompiled CRI middleware reads its single CPK
// archive through a small surface of the CRI FS API.  Those calls are
// intercepted at the module host-call boundary and backed by this native
// reader: UTF tables are parsed from the CPK header/TOC, CRILAYLA entries are
// decompressed into a host buffer and copied into the guest buffer, and the
// game-visible binder/loader handles are tracked here.  The rest of the
// recompiled game (archive parsing, audio, scripting) continues unchanged.

#include "cpk_hle.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define CPK_FSEEK(f, off) _fseeki64((f), (__int64)(off), SEEK_SET)
#define CPK_FSEEK_END(f) _fseeki64((f), 0, SEEK_END)
#define CPK_FTELL(f) _ftelli64(f)
#else
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>
#define CPK_FSEEK(f, off) fseeko((f), (off_t)(off), SEEK_SET)
#define CPK_FSEEK_END(f) fseeko((f), 0, SEEK_END)
#define CPK_FTELL(f) ftello(f)
#endif

static char* cpk_strdup(const char* s)
{
  if (!s)
    return NULL;
  const size_t n = strlen(s) + 1;
  char* out = (char*)malloc(n);
  if (out)
    memcpy(out, s, n);
  return out;
}

#define CPK_MAX_PATH 512
#define CPK_MAX_HOST_PATH 1024
#define CPK_MAX_ENTRIES 8192
#define CPK_MAX_BINDERS 16
#define CPK_MAX_BINDS 64
#define CPK_MAX_LOADERS 256
#define CPK_MAX_COLS 64
#define CPK_MAX_RAW_ALLOC (512ull * 1024 * 1024)

// CRI error / status values (see the CRI FS headers used by the game).
#define CRI_OK 0
#define CRI_ERR_PARAM (-2)
#define CRI_ERR_NG (-1)

#define CRI_BINDER_STATUS_ANALYZE 1
#define CRI_BINDER_STATUS_COMPLETE 2
#define CRI_BINDER_STATUS_ERROR 6

#define CRI_LOADER_STATUS_STOP 0
#define CRI_LOADER_STATUS_LOADING 1
#define CRI_LOADER_STATUS_COMPLETE 2
#define CRI_LOADER_STATUS_ERROR 3

// ---------------------------------------------------------------------------
// Small helpers.
// ---------------------------------------------------------------------------

static u32 cpk_read_be32(const u8* p)
{
  return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3];
}

static u64 cpk_read_be64(const u8* p)
{
  return ((u64)cpk_read_be32(p) << 32) | (u64)cpk_read_be32(p + 4);
}

static u16 cpk_read_be16(const u8* p)
{
  return (u16)(((u16)p[0] << 8) | p[1]);
}

static u32 cpk_read_le32(const u8* p)
{
  return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static bool guest_read_byte(CPUState* cpu, u32 addr, u8* out)
{
  const u32 masked = addr & ~0x40000000u;
  if (cpu->exram && masked >= 0x90000000u)
  {
    const u32 off = masked - 0x90000000u;
    if (off < cpu->exram_size)
    {
      *out = cpu->exram[off];
      return true;
    }
  }
  if (cpu->ram && masked >= 0x80000000u)
  {
    const u32 off = masked - 0x80000000u;
    if (off < cpu->ram_size)
    {
      *out = cpu->ram[off];
      return true;
    }
  }
  return false;
}

static bool guest_write_byte(CPUState* cpu, u32 addr, u8 value)
{
  const u32 masked = addr & ~0x40000000u;
  if (cpu->exram && masked >= 0x90000000u)
  {
    const u32 off = masked - 0x90000000u;
    if (off < cpu->exram_size)
    {
      cpu->exram[off] = value;
      return true;
    }
  }
  if (cpu->ram && masked >= 0x80000000u)
  {
    const u32 off = masked - 0x80000000u;
    if (off < cpu->ram_size)
    {
      cpu->ram[off] = value;
      return true;
    }
  }
  return false;
}

static u32 guest_read32(CPUState* cpu, u32 addr)
{
  u8 b[4];
  for (int i = 0; i < 4; ++i)
  {
    if (!guest_read_byte(cpu, addr + (u32)i, &b[i]))
      return 0;
  }
  return cpk_read_be32(b);
}

static bool guest_write32(CPUState* cpu, u32 addr, u32 value)
{
  for (int i = 0; i < 4; ++i)
  {
    if (!guest_write_byte(cpu, addr + (u32)i, (u8)(value >> (24 - 8 * i))))
      return false;
  }
  return true;
}

static bool guest_write64(CPUState* cpu, u32 addr, u64 value)
{
  if (!guest_write32(cpu, addr, (u32)(value >> 32)))
    return false;
  return guest_write32(cpu, addr + 4, (u32)value);
}

static bool guest_write_bytes(CPUState* cpu, u32 addr, const u8* src, size_t len)
{
  size_t done = 0;
  while (done < len)
  {
    if ((u64)addr + done > 0xFFFFFFFFull)
      return false;
    const u32 cur = addr + (u32)done;
    const u32 masked = cur & ~0x40000000u;
    u8* base = NULL;
    u64 off = 0;
    u64 avail = 0;
    if (cpu->exram && masked >= 0x90000000u && (u64)(masked - 0x90000000u) < cpu->exram_size)
    {
      base = cpu->exram;
      off = (u64)(masked - 0x90000000u);
      avail = (u64)cpu->exram_size - off;
    }
    else if (cpu->ram && masked >= 0x80000000u && (u64)(masked - 0x80000000u) < cpu->ram_size)
    {
      base = cpu->ram;
      off = (u64)(masked - 0x80000000u);
      avail = (u64)cpu->ram_size - off;
    }
    else
    {
      // Fall back to byte writes so external hooks still get a chance.
      for (size_t i = done; i < len; ++i)
      {
        if (!guest_write_byte(cpu, addr + (u32)i, src[i]))
          return false;
      }
      return true;
    }
    size_t take = len - done;
    if ((u64)take > avail)
      take = (size_t)avail;
    memcpy(base + off, src + done, take);
    done += take;
  }
  return true;
}

static bool guest_read_string(CPUState* cpu, u32 addr, char* out, size_t cap)
{
  if (!out || cap == 0)
    return false;
  out[0] = 0;
  if (!addr)
    return false;
  size_t i = 0;
  while (i + 1 < cap)
  {
    u8 c = 0;
    if (!guest_read_byte(cpu, addr + (u32)i, &c))
      break;
    if (c == 0)
      break;
    out[i++] = (char)c;
  }
  out[i] = 0;
  return i > 0;
}

static void normalize_path(const char* in, char* out, size_t cap, bool lower)
{
  if (!out || cap == 0)
    return;
  size_t j = 0;
  const char* p = in ? in : "";
  while (*p)
  {
    while (*p == '/' || *p == '\\')
      ++p;
    if (!*p)
      break;
    const char* seg = p;
    while (*p && *p != '/' && *p != '\\')
      ++p;
    const size_t len = (size_t)(p - seg);
    if (len == 1 && seg[0] == '.')
      continue;
    if (j && j + 1 < cap)
      out[j++] = '/';
    for (size_t i = 0; i < len && j + 1 < cap; ++i)
    {
      char c = seg[i];
      if (lower && c >= 'A' && c <= 'Z')
        c = (char)(c - 'A' + 'a');
      out[j++] = c;
    }
  }
  out[j] = 0;
}

static bool host_file_exists(const char* path)
{
  if (!path || !*path)
    return false;
#if !defined(_WIN32)
  struct stat st;
  return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#else
  FILE* f = fopen(path, "rb");
  if (!f)
    return false;
  fclose(f);
  return true;
#endif
}

static bool host_file_size(const char* path, u64* size)
{
  if (!path || !*path || !size)
    return false;
#if !defined(_WIN32)
  struct stat st;
  if (stat(path, &st) != 0 || st.st_size < 0)
    return false;
  *size = (u64)st.st_size;
  return true;
#else
  FILE* f = fopen(path, "rb");
  if (!f)
    return false;
  bool ok = false;
  if (CPK_FSEEK_END(f) == 0)
  {
    const long long end = (long long)CPK_FTELL(f);
    if (end >= 0)
    {
      *size = (u64)end;
      ok = true;
    }
  }
  fclose(f);
  return ok;
#endif
}

static const char* hle_game_root(void)
{
  static char root[CPK_MAX_HOST_PATH];
  static bool initialized = false;
  if (!initialized)
  {
    const char* env = getenv("COLORS_GAME_ROOT");
    if (!env || !*env)
      env = "game";
    snprintf(root, sizeof(root), "%s", env);
    size_t n = strlen(root);
    while (n > 1 && (root[n - 1] == '/' || root[n - 1] == '\\'))
      root[--n] = 0;
    initialized = true;
  }
  return root;
}

static bool resolve_host_path(const char* relative, char* out, size_t cap)
{
  if (!relative || !*relative || !out || cap == 0)
    return false;

  // An already-absolute path is used as-is.
  if (relative[0] == '/' ||
      (((relative[0] >= 'A' && relative[0] <= 'Z') ||
        (relative[0] >= 'a' && relative[0] <= 'z')) &&
       relative[1] == ':'))
  {
    if (host_file_exists(relative))
    {
      snprintf(out, cap, "%s", relative);
      return true;
    }
    return false;
  }

  char rel[CPK_MAX_PATH];
  normalize_path(relative, rel, sizeof(rel), false);
  if (!rel[0])
    return false;

  char candidates[4][CPK_MAX_HOST_PATH];
  const char* root = hle_game_root();
  snprintf(candidates[0], sizeof(candidates[0]), "%s", rel);
  snprintf(candidates[1], sizeof(candidates[1]), "%s/files/%s", root, rel);
  snprintf(candidates[2], sizeof(candidates[2]), "%s/%s", root, rel);
  snprintf(candidates[3], sizeof(candidates[3]), "%s/files/sonic2010/%s", root, rel);

  for (size_t i = 0; i < 4; ++i)
  {
    if (!candidates[i][0])
      continue;
    if (host_file_exists(candidates[i]))
    {
      snprintf(out, cap, "%s", candidates[i]);
      return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// UTF table reader (CRI's "@UTF" row table).
// ---------------------------------------------------------------------------

typedef struct
{
  const u8* data;
  u32 len;
  u32 base;
  u32 rows_off;
  u32 str_off;
  u32 data_off;
  u16 ncols;
  u16 row_len;
  u32 nrows;
  struct
  {
    char name[64];
    u8 storage;
    u8 type;
    u32 row_off;
    bool valid;
  } cols[CPK_MAX_COLS];
  u32 parsed_cols;
} UtfTable;

static u32 utf_type_size(u8 type)
{
  switch (type)
  {
  case 0:
  case 1:
    return 1;
  case 2:
  case 3:
    return 2;
  case 4:
  case 5:
  case 8:
  case 10:
    return 4;
  case 6:
  case 7:
  case 9:
  case 11:
    return 8;
  default:
    return 0;
  }
}

static bool utf_string_at(const UtfTable* t, u32 off, char* out, size_t cap)
{
  if (!out || cap == 0)
    return false;
  out[0] = 0;
  if (!t || !t->data)
    return false;
  const u64 start64 = (u64)t->base + t->str_off + off;
  if (start64 >= t->len)
    return false;
  const u32 start = (u32)start64;
  size_t i = 0;
  while (start + i < t->len && i + 1 < cap)
  {
    const u8 c = t->data[start + i];
    if (c == 0)
      break;
    out[i++] = (char)c;
  }
  out[i] = 0;
  return true;
}

static bool utf_init(UtfTable* t, const u8* data, u32 len)
{
  memset(t, 0, sizeof(*t));
  if (!data || len < 8 + 24)
    return false;
  if (memcmp(data, "@UTF", 4) != 0)
    return false;
  const u32 size = cpk_read_be32(data + 4);
  if ((u64)size + 8 > len)
    return false;
  t->data = data;
  t->len = len;
  t->base = 8;
  const u32 p = t->base;
  t->rows_off = cpk_read_be32(data + p + 0);
  t->str_off = cpk_read_be32(data + p + 4);
  t->data_off = cpk_read_be32(data + p + 8);
  const u32 name_off = cpk_read_be32(data + p + 12);
  t->ncols = cpk_read_be16(data + p + 16);
  t->row_len = cpk_read_be16(data + p + 18);
  t->nrows = cpk_read_be32(data + p + 20);
  (void)name_off;
  if (t->ncols > CPK_MAX_COLS)
    return false;
  if ((u64)t->base + t->rows_off + (u64)t->nrows * t->row_len > len)
    return false;
  if ((u64)t->base + t->str_off > len)
    return false;

  u32 cp = p + 24;
  u32 row_off = 0;
  for (u32 i = 0; i < t->ncols; ++i)
  {
    if ((u64)cp + 5 > len)
      return false;
    const u8 flags = data[cp];
    const u32 col_name_off = cpk_read_be32(data + cp + 1);
    cp += 5;
    const u8 storage = flags & 0xF0u;
    const u8 type = flags & 0x0Fu;
    char name[64];
    if (!utf_string_at(t, col_name_off, name, sizeof(name)))
      name[0] = 0;
    t->cols[i].storage = storage;
    t->cols[i].type = type;
    t->cols[i].valid = true;
    t->cols[i].row_off = UINT32_MAX;
    snprintf(t->cols[i].name, sizeof(t->cols[i].name), "%s", name);
    if (storage == 0x50)
    {
      const u32 csz = utf_type_size(type);
      t->cols[i].row_off = row_off;
      row_off += csz;
    }
    else if (storage == 0x30 || storage == 0x70)
    {
      // Constant-stored column: the value sits inline in the schema.
      const u32 csz = utf_type_size(type);
      if ((u64)cp + csz > len)
        return false;
      cp += csz;
    }
    t->parsed_cols = i + 1;
  }
  return row_off <= t->row_len;
}

static int utf_col(const UtfTable* t, const char* name)
{
  for (u32 i = 0; i < t->parsed_cols; ++i)
  {
    if (t->cols[i].valid && strcmp(t->cols[i].name, name) == 0)
      return (int)i;
  }
  return -1;
}

static bool utf_cell(const UtfTable* t, u32 row, int col, u32* addr)
{
  if (col < 0 || row >= t->nrows)
    return false;
  const u32 rowoff = t->cols[col].row_off;
  if (rowoff == UINT32_MAX)
    return false;
  const u64 a = (u64)t->base + t->rows_off + (u64)row * t->row_len + rowoff;
  const u32 sz = utf_type_size(t->cols[col].type);
  if (a + sz > t->len)
    return false;
  *addr = (u32)a;
  return true;
}

static u64 utf_get_u64(const UtfTable* t, u32 row, int col)
{
  u32 a = 0;
  if (!utf_cell(t, row, col, &a))
    return 0;
  switch (t->cols[col].type)
  {
  case 0:
  case 1:
    return t->data[a];
  case 2:
  case 3:
    return cpk_read_be16(t->data + a);
  case 4:
  case 5:
    return cpk_read_be32(t->data + a);
  case 6:
  case 7:
    return cpk_read_be64(t->data + a);
  default:
    return 0;
  }
}

static bool utf_get_string(const UtfTable* t, u32 row, int col, char* out, size_t cap)
{
  if (!out || cap == 0)
    return false;
  out[0] = 0;
  if (col < 0 || t->cols[col].type != 10)
    return false;
  u32 a = 0;
  if (!utf_cell(t, row, col, &a))
    return false;
  const u32 off = cpk_read_be32(t->data + a);
  return utf_string_at(t, off, out, cap);
}

static bool read_utf_table_file(FILE* f, u64 offset, u8** out_buf, u32* out_len)
{
  if (!f || !out_buf || !out_len)
    return false;
  if (CPK_FSEEK(f, offset) != 0)
    return false;
  u8 hdr[8];
  if (fread(hdr, 1, 8, f) != 8)
    return false;
  if (memcmp(hdr, "@UTF", 4) != 0)
    return false;
  const u32 size = cpk_read_be32(hdr + 4);
  if (size < 24 || size > (64u << 20))
    return false;
  u8* buf = (u8*)malloc((size_t)size + 8);
  if (!buf)
    return false;
  memcpy(buf, hdr, 8);
  if (fread(buf + 8, 1, size, f) != size)
  {
    free(buf);
    return false;
  }
  *out_buf = buf;
  *out_len = size + 8;
  return true;
}

// ---------------------------------------------------------------------------
// CPK archive parsing.
// ---------------------------------------------------------------------------

typedef struct
{
  char* path; // normalized lowercase lookup key
  u64 file_size;
  u64 extract_size;
  u64 file_offset; // raw TOC value
  u64 actual_offset; // raw + archive bias
  u32 id;
} cpk_entry_t;

#define CPK_DECODE_CACHE_SLOTS 24
#define CPK_DECODE_CACHE_MAX_ENTRY (2u * 1024u * 1024u)
#define CPK_DECODE_CACHE_MAX_TOTAL (24u * 1024u * 1024u)

typedef struct
{
  u32 entry_index; // index + 1; 0 = empty
  u32 tick;
  u32 len;
  u8* data;
} cpk_decode_cache_entry;

typedef struct
{
  char host_path[CPK_MAX_HOST_PATH];
  FILE* fp;
  u64 host_size;
  u64 bias;
  cpk_entry_t* entries;
  u32 count;
  u32 cap;
  u32* hash_slots; // entry index + 1; 0 = empty
  u32 hash_cap;
  u32 refs;
  u32 lru_tick;
  bool in_open_cache;
  const u8* map;
  u64 map_size;
  cpk_decode_cache_entry decoded[CPK_DECODE_CACHE_SLOTS];
  u64 decoded_bytes;
  u32 decoded_tick;
} cpk_archive_t;

static void cpk_archive_destroy(cpk_archive_t* cpk)
{
  if (!cpk)
    return;
#if !defined(_WIN32)
  if (cpk->map && cpk->map_size)
    munmap((void*)cpk->map, (size_t)cpk->map_size);
#endif
  if (cpk->fp)
    fclose(cpk->fp);
  if (cpk->entries)
  {
    for (u32 i = 0; i < cpk->count; ++i)
      free(cpk->entries[i].path);
    free(cpk->entries);
  }
  for (u32 i = 0; i < CPK_DECODE_CACHE_SLOTS; ++i)
    free(cpk->decoded[i].data);
  free(cpk->hash_slots);
  free(cpk);
}

static void cpk_archive_free(cpk_archive_t* cpk)
{
  if (!cpk || cpk->refs == 0)
    return;
  --cpk->refs;
  if (cpk->refs == 0 && !cpk->in_open_cache)
    cpk_archive_destroy(cpk);
}

static bool cpk_archive_read_at(cpk_archive_t* cpk, u64 offset, void* out, size_t len)
{
  if (!cpk || offset > cpk->host_size || (u64)len > cpk->host_size - offset)
    return false;
  if (cpk->map && cpk->map_size)
  {
    memcpy(out, cpk->map + offset, len);
    return true;
  }
  if (!cpk->fp)
    return false;
  if (CPK_FSEEK(cpk->fp, offset) != 0)
    return false;
  return fread(out, 1, len, cpk->fp) == len;
}

static const u8* cpk_archive_ptr(cpk_archive_t* cpk, u64 offset, size_t len)
{
  if (!cpk || !cpk->map || offset > cpk->host_size ||
      (u64)len > cpk->host_size - offset)
    return NULL;
  return cpk->map + offset;
}

static const u8* cpk_decode_cache_find(cpk_archive_t* cpk, u32 entry_index, u32* out_len)
{
  for (u32 i = 0; i < CPK_DECODE_CACHE_SLOTS; ++i)
  {
    cpk_decode_cache_entry* c = &cpk->decoded[i];
    if (c->entry_index == entry_index + 1u && c->data)
    {
      c->tick = ++cpk->decoded_tick;
      if (out_len)
        *out_len = c->len;
      return c->data;
    }
  }
  return NULL;
}

// Takes ownership of data on success.
static void cpk_decode_cache_add(cpk_archive_t* cpk, u32 entry_index, u8* data, u32 len)
{
  if (!cpk || !data || len == 0 || len > CPK_DECODE_CACHE_MAX_ENTRY)
  {
    free(data);
    return;
  }
  if (cpk->decoded_bytes + len > CPK_DECODE_CACHE_MAX_TOTAL)
  {
    u32 victim = 0;
    u32 best_tick = UINT32_MAX;
    u64 best_len = 0;
    for (u32 i = 0; i < CPK_DECODE_CACHE_SLOTS; ++i)
    {
      cpk_decode_cache_entry* c = &cpk->decoded[i];
      if (c->data && c->tick < best_tick)
      {
        best_tick = c->tick;
        victim = i;
        best_len = c->len;
      }
    }
    if (best_tick != UINT32_MAX)
    {
      cpk_decode_cache_entry* c = &cpk->decoded[victim];
      free(c->data);
      c->data = NULL;
      c->len = 0;
      c->entry_index = 0;
      if (cpk->decoded_bytes >= best_len)
        cpk->decoded_bytes -= best_len;
      else
        cpk->decoded_bytes = 0;
    }
  }
  if (cpk->decoded_bytes + len > CPK_DECODE_CACHE_MAX_TOTAL)
  {
    free(data);
    return;
  }
  u32 slot = 0;
  u32 oldest_tick = UINT32_MAX;
  for (u32 i = 0; i < CPK_DECODE_CACHE_SLOTS; ++i)
  {
    cpk_decode_cache_entry* c = &cpk->decoded[i];
    if (c->entry_index == entry_index + 1u)
    {
      free(c->data);
      if (cpk->decoded_bytes >= c->len)
        cpk->decoded_bytes -= c->len;
      c->data = data;
      c->len = len;
      c->tick = ++cpk->decoded_tick;
      cpk->decoded_bytes += len;
      return;
    }
    if (!c->data)
    {
      slot = i;
      oldest_tick = 0;
      break;
    }
    if (c->tick < oldest_tick)
    {
      oldest_tick = c->tick;
      slot = i;
    }
  }
  cpk_decode_cache_entry* c = &cpk->decoded[slot];
  if (c->data)
  {
    free(c->data);
    if (cpk->decoded_bytes >= c->len)
      cpk->decoded_bytes -= c->len;
    else
      cpk->decoded_bytes = 0;
  }
  c->entry_index = entry_index + 1u;
  c->data = data;
  c->len = len;
  c->tick = ++cpk->decoded_tick;
  cpk->decoded_bytes += len;
}

#define CPK_OPEN_CACHE_SLOTS 4
static cpk_archive_t* g_cpk_open_cache[CPK_OPEN_CACHE_SLOTS];
static u64 g_cpk_open_tick;

static void cpk_open_cache_add(cpk_archive_t* cpk)
{
  if (!cpk)
    return;
  u32 slot = CPK_OPEN_CACHE_SLOTS;
  for (u32 i = 0; i < CPK_OPEN_CACHE_SLOTS; ++i)
  {
    if (!g_cpk_open_cache[i])
    {
      slot = i;
      break;
    }
  }
  if (slot == CPK_OPEN_CACHE_SLOTS)
  {
    u64 best_tick = UINT64_MAX;
    slot = 0;
    for (u32 i = 0; i < CPK_OPEN_CACHE_SLOTS; ++i)
    {
      cpk_archive_t* c = g_cpk_open_cache[i];
      if (c && c->refs == 0 && c->lru_tick < best_tick)
      {
        best_tick = c->lru_tick;
        slot = i;
      }
    }
    if (best_tick == UINT64_MAX)
    {
      for (u32 i = 0; i < CPK_OPEN_CACHE_SLOTS; ++i)
      {
        cpk_archive_t* c = g_cpk_open_cache[i];
        if (c && c->lru_tick < best_tick)
        {
          best_tick = c->lru_tick;
          slot = i;
        }
      }
    }
    cpk_archive_t* old = g_cpk_open_cache[slot];
    if (old)
    {
      old->in_open_cache = false;
      if (old->refs == 0)
        cpk_archive_destroy(old);
    }
  }
  cpk->in_open_cache = true;
  cpk->lru_tick = (u32)++g_cpk_open_tick;
  g_cpk_open_cache[slot] = cpk;
}

// Returns a pointer directly into the mapped archive when available, or a
// malloc'd copy via *owned when falling back to stdio.
static const u8* cpk_read_utf_table(cpk_archive_t* cpk, u64 offset, u8** owned, u32* out_len)
{
  if (owned)
    *owned = NULL;
  if (!cpk || !out_len)
    return NULL;
  const u8* hdr = cpk_archive_ptr(cpk, offset, 8u);
  if (hdr && memcmp(hdr, "@UTF", 4) == 0)
  {
    const u32 size = cpk_read_be32(hdr + 4);
    if (size >= 24u && size <= (64u << 20) &&
        cpk_archive_ptr(cpk, offset, (u64)size + 8u))
    {
      *out_len = size + 8u;
      return hdr;
    }
  }
  if (!cpk->fp)
    return NULL;
  u8* buf = NULL;
  u32 len = 0;
  if (!read_utf_table_file(cpk->fp, offset, &buf, &len))
    return NULL;
  if (owned)
    *owned = buf;
  else
    free(buf);
  *out_len = len;
  return buf;
}

static bool cpk_add_entry(cpk_archive_t* cpk, const cpk_entry_t* e)
{
  if (cpk->count >= CPK_MAX_ENTRIES)
    return true; // keep going; this title has 3180 rows
  if (cpk->count == cpk->cap)
  {
    u32 ncap = cpk->cap ? cpk->cap * 2 : 512;
    if (ncap > CPK_MAX_ENTRIES)
      ncap = CPK_MAX_ENTRIES;
    cpk_entry_t* ne = (cpk_entry_t*)realloc(cpk->entries, (size_t)ncap * sizeof(*ne));
    if (!ne)
      return false;
    cpk->entries = ne;
    cpk->cap = ncap;
  }
  cpk->entries[cpk->count++] = *e;
  return true;
}

static u32 cpk_hash_path(const char* s)
{
  u32 h = 2166136261u;
  while (*s)
  {
    h ^= (u8)*s++;
    h *= 16777619u;
  }
  return h;
}

static bool cpk_archive_build_index(cpk_archive_t* cpk)
{
  if (!cpk || cpk->count == 0)
    return true;
  u32 cap = 16;
  while (cap < cpk->count * 2u)
    cap <<= 1;
  cpk->hash_slots = (u32*)calloc(cap, sizeof(u32));
  if (!cpk->hash_slots)
    return false;
  cpk->hash_cap = cap;
  const u32 mask = cap - 1u;
  for (u32 i = 0; i < cpk->count; ++i)
  {
    u32 slot = cpk_hash_path(cpk->entries[i].path) & mask;
    while (cpk->hash_slots[slot] != 0)
      slot = (slot + 1u) & mask;
    cpk->hash_slots[slot] = i + 1u;
  }
  return true;
}

static cpk_archive_t* cpk_archive_open(const char* host_path)
{
  if (!host_path || !*host_path)
    return NULL;
  for (u32 i = 0; i < CPK_OPEN_CACHE_SLOTS; ++i)
  {
    cpk_archive_t* c = g_cpk_open_cache[i];
    if (c && strcmp(c->host_path, host_path) == 0)
    {
      ++c->refs;
      c->lru_tick = (u32)++g_cpk_open_tick;
      return c;
    }
  }

  FILE* f = fopen(host_path, "rb");
  if (!f)
    return NULL;

  cpk_archive_t* cpk = (cpk_archive_t*)calloc(1, sizeof(*cpk));
  if (!cpk)
  {
    fclose(f);
    return NULL;
  }
  cpk->fp = f;
  cpk->refs = 1;
  snprintf(cpk->host_path, sizeof(cpk->host_path), "%s", host_path);

#if !defined(_WIN32)
  struct stat st;
  if (fstat(fileno(f), &st) == 0 && st.st_size > 0)
    cpk->host_size = (u64)st.st_size;
  else if (!host_file_size(host_path, &cpk->host_size))
  {
    cpk_archive_free(cpk);
    return NULL;
  }
  if (cpk->host_size > 0 && (u64)cpk->host_size <= (u64)SIZE_MAX)
  {
    void* m = mmap(NULL, (size_t)cpk->host_size, PROT_READ, MAP_PRIVATE, fileno(f), 0);
    if (m != MAP_FAILED)
    {
      cpk->map = (const u8*)m;
      cpk->map_size = cpk->host_size;
    }
  }
#else
  if (!host_file_size(host_path, &cpk->host_size))
  {
    cpk_archive_free(cpk);
    return NULL;
  }
#endif

  // Validate the outer "CPK " header and get the host file size.
  u8 magic[16];
  if (!cpk_archive_read_at(cpk, 0, magic, 16) || memcmp(magic, "CPK ", 4) != 0)
  {
    cpk_archive_free(cpk);
    return NULL;
  }

  u8* hown = NULL;
  u32 hlen = 0;
  const u8* hbuf = cpk_read_utf_table(cpk, 0x10, &hown, &hlen);
  if (!hbuf)
  {
    cpk_archive_free(cpk);
    return NULL;
  }
  UtfTable h;
  if (!utf_init(&h, hbuf, hlen))
  {
    free(hown);
    cpk_archive_free(cpk);
    return NULL;
  }
  const int c_content = utf_col(&h, "ContentOffset");
  const int c_toc = utf_col(&h, "TocOffset");
  if (c_content < 0 || c_toc < 0)
  {
    free(hown);
    cpk_archive_free(cpk);
    return NULL;
  }
  const u64 content_offset = utf_get_u64(&h, 0, c_content);
  const u64 toc_offset = utf_get_u64(&h, 0, c_toc);
  free(hown);

  if (toc_offset >= cpk->host_size)
  {
    cpk_archive_free(cpk);
    return NULL;
  }

  // TOC is preceded by a 16-byte "TOC " chunk header in normal CPK files.
  u64 table_off = toc_offset;
  u8 toc_hdr[16];
  if (cpk_archive_read_at(cpk, toc_offset, toc_hdr, 16) &&
      memcmp(toc_hdr, "@UTF", 4) != 0)
    table_off = toc_offset + 16;

  u8* town = NULL;
  u32 tlen = 0;
  const u8* tbuf = cpk_read_utf_table(cpk, table_off, &town, &tlen);
  if (!tbuf)
  {
    cpk_archive_free(cpk);
    return NULL;
  }
  UtfTable toc;
  if (!utf_init(&toc, tbuf, tlen))
  {
    free(town);
    cpk_archive_free(cpk);
    return NULL;
  }
  const int c_dir = utf_col(&toc, "DirName");
  const int c_name = utf_col(&toc, "FileName");
  const int c_fsize = utf_col(&toc, "FileSize");
  const int c_esize = utf_col(&toc, "ExtractSize");
  const int c_offset = utf_col(&toc, "FileOffset");
  const int c_id = utf_col(&toc, "ID");
  if (c_name < 0 || c_fsize < 0 || c_esize < 0 || c_offset < 0)
  {
    free(town);
    cpk_archive_free(cpk);
    return NULL;
  }

  u64 min_off = UINT64_MAX;
  for (u32 r = 0; r < toc.nrows; ++r)
  {
    char dir[CPK_MAX_PATH];
    char name[CPK_MAX_PATH];
    dir[0] = 0;
    name[0] = 0;
    if (c_dir >= 0)
      utf_get_string(&toc, r, c_dir, dir, sizeof(dir));
    utf_get_string(&toc, r, c_name, name, sizeof(name));
    if (!name[0])
      continue;

    char combined[CPK_MAX_PATH * 2];
    if (dir[0])
      snprintf(combined, sizeof(combined), "%s/%s", dir, name);
    else
      snprintf(combined, sizeof(combined), "%s", name);
    char norm[CPK_MAX_PATH];
    normalize_path(combined, norm, sizeof(norm), true);
    if (!norm[0])
      continue;

    cpk_entry_t e;
    memset(&e, 0, sizeof(e));
    e.path = cpk_strdup(norm);
    if (!e.path)
    {
      free(town);
      cpk_archive_free(cpk);
      return NULL;
    }
    e.file_size = utf_get_u64(&toc, r, c_fsize);
    e.extract_size = utf_get_u64(&toc, r, c_esize);
    e.file_offset = utf_get_u64(&toc, r, c_offset);
    e.id = c_id >= 0 ? (u32)utf_get_u64(&toc, r, c_id) : 0;
    if (e.file_offset < min_off)
      min_off = e.file_offset;
    if (!cpk_add_entry(cpk, &e))
    {
      free(e.path);
      free(town);
      cpk_archive_free(cpk);
      return NULL;
    }
  }
  free(town);

  // This archive format stores TOC file offsets relative to a base that is
  // the distance between ContentOffset and the first file offset (0x800 for
  // the Sonic Colors CPK).
  cpk->bias = 0;
  if (min_off != UINT64_MAX && content_offset >= min_off)
    cpk->bias = content_offset - min_off;
  for (u32 i = 0; i < cpk->count; ++i)
    cpk->entries[i].actual_offset = cpk->entries[i].file_offset + cpk->bias;
  if (!cpk_archive_build_index(cpk))
  {
    cpk_archive_free(cpk);
    return NULL;
  }
  cpk_open_cache_add(cpk);
  return cpk;
}

static cpk_entry_t* cpk_find_entry_exact(cpk_archive_t* cpk, const char* q)
{
  if (!cpk || !cpk->hash_slots || cpk->hash_cap == 0 || !q || !q[0])
    return NULL;
  const u32 mask = cpk->hash_cap - 1u;
  u32 slot = cpk_hash_path(q) & mask;
  for (u32 probe = 0; probe < cpk->hash_cap; ++probe)
  {
    const u32 v = cpk->hash_slots[slot];
    if (v == 0)
      return NULL;
    cpk_entry_t* e = &cpk->entries[v - 1u];
    if (strcmp(e->path, q) == 0)
      return e;
    slot = (slot + 1u) & mask;
  }
  return NULL;
}

static cpk_entry_t* cpk_find_entry_key(cpk_archive_t* cpk, const char* q)
{
  if (!cpk || !q || !q[0])
    return NULL;
  cpk_entry_t* e = cpk_find_entry_exact(cpk, q);
  if (e)
    return e;
  if (strncmp(q, "files/", 6) == 0)
    return cpk_find_entry_exact(cpk, q + 6);
  return NULL;
}

static cpk_entry_t* cpk_find_entry(cpk_archive_t* cpk, const char* path)
{
  if (!cpk || !path)
    return NULL;
  char q[CPK_MAX_PATH];
  normalize_path(path, q, sizeof(q), true);
  return cpk_find_entry_key(cpk, q);
}

// ---------------------------------------------------------------------------
// CRILAYLA decompressor.
// ---------------------------------------------------------------------------

typedef struct
{
  const u8* src;
  size_t len;
  s64 input_offset;
  u32 bit_pool;
  int bits_left;
  bool error;
} CriBits;

static inline u32 cri_get_bits(CriBits* b, int n)
{
  u32 out = 0;
  int produced = 0;
  while (produced < n)
  {
    if (b->bits_left == 0)
    {
      if (b->error || b->input_offset < 0 || (u64)b->input_offset >= b->len)
      {
        b->error = true;
        return 0;
      }
      b->bit_pool = b->src[b->input_offset];
      --b->input_offset;
      b->bits_left = 8;
    }
    int take = b->bits_left < (n - produced) ? b->bits_left : (n - produced);
    out = (out << take) | ((b->bit_pool >> (b->bits_left - take)) & ((1u << take) - 1u));
    b->bits_left -= take;
    produced += take;
  }
  return out;
}

static u8* crilayla_decompress(const u8* src, size_t src_len, u64 expected_out, u64* out_len)
{
  if (!src || src_len < 16 + 0x100)
    return NULL;
  const u32 compressed_uncomp = cpk_read_le32(src + 8);
  const u32 header_offset = cpk_read_le32(src + 12);
  const u64 uncompressed_size = (u64)compressed_uncomp;
  const u64 total = uncompressed_size + 0x100;
  if (total > CPK_MAX_RAW_ALLOC)
    return NULL;
  if ((u64)header_offset + 0x10 + 0x100 > src_len)
    return NULL;
  if (expected_out && total != expected_out)
  {
    // The stored size should equal ExtractSize; refuse a malformed archive.
    return NULL;
  }

  u8* result = (u8*)malloc((size_t)total);
  if (!result)
    return NULL;
  memcpy(result, src + header_offset + 0x10, 0x100);

  CriBits bits;
  bits.src = src;
  bits.len = src_len;
  bits.input_offset = (s64)src_len - 0x100 - 1;
  bits.bit_pool = 0;
  bits.bits_left = 0;
  bits.error = false;

  static const int vle_lens[4] = {2, 3, 5, 8};
  const u64 output_end = total - 1;
  u64 bytes_output = 0;

  while (bytes_output < uncompressed_size)
  {
    if (cri_get_bits(&bits, 1))
    {
      if (bits.error)
        break;
      const u32 extra = cri_get_bits(&bits, 13);
      const u64 dest = output_end - bytes_output;
      u64 backref = dest + (u64)extra + 3;
      u64 backref_length = 3;
      int level = 0;
      for (; level < 4; ++level)
      {
        const u32 v = cri_get_bits(&bits, vle_lens[level]);
        backref_length += v;
        if (v != ((1u << vle_lens[level]) - 1u))
          break;
      }
      if (level == 4)
      {
        for (;;)
        {
          const u32 v = cri_get_bits(&bits, 8);
          backref_length += v;
          if (v != 255)
            break;
        }
      }
      if (bits.error || dest >= total || backref >= total)
      {
        bits.error = true;
        break;
      }
      u64 copy_len = backref_length;
      const u64 remaining = uncompressed_size - bytes_output;
      if (copy_len > remaining)
        copy_len = remaining;
      u8* dst = result + dest;
      const u8* src = result + backref;
      const u64 dist = backref - dest;
      if (dist == 1)
      {
        memset(dst - copy_len + 1, *src, (size_t)copy_len);
      }
      else if (dist >= copy_len)
      {
        // Non-overlapping backward copy: source lies past destination.
        memmove(dst - copy_len + 1, src - copy_len + 1, (size_t)copy_len);
      }
      else
      {
        for (u64 k = 0; k < copy_len; ++k)
          *dst-- = *src--;
      }
      bytes_output += copy_len;
    }
    else
    {
      const u32 byte = cri_get_bits(&bits, 8);
      if (bits.error)
        break;
      result[output_end - bytes_output] = (u8)byte;
      ++bytes_output;
    }
  }
  if (bits.error || bytes_output != uncompressed_size)
  {
    free(result);
    return NULL;
  }
  if (out_len)
    *out_len = total;
  return result;
}

// ---------------------------------------------------------------------------
// HLE handle tables.
// ---------------------------------------------------------------------------

typedef struct
{
  bool used;
  u32 handle;
} binder_slot_t;

enum
{
  BIND_KIND_FILE = 0,
  BIND_KIND_CPK = 1,
};

typedef struct
{
  bool used;
  u32 id;
  u32 binder;
  int kind;
  u32 status;
  char path_key[CPK_MAX_PATH]; // normalized lookup path
  char host_path[CPK_MAX_HOST_PATH];
  cpk_archive_t* archive;
} bind_slot_t;

typedef struct
{
  bool used;
  u32 handle;
  u32 status;
  bool cancel;
  u32 config;
  u32 cb_fn;
  u32 cb_arg;
  bool cb_pending;
  bool registered;
  u32 reg_binder;
  char reg_path[CPK_MAX_PATH];
  u64 reg_size;
  u32 async_job_id;
} loader_slot_t;

// A loader callback is a guest function pointer.  To invoke one without
// recursing into the guest dispatcher from inside host_call, spin it up as a
// normal guest dispatch and return to this in-range trampoline address when
// the callback's `blr` retires.  The trampoline is intercepted by the host
// hook only while a callback is active; it is an address in the recompiled
// text that is never called by the game after initialization.
#define CPK_CALLBACK_TRAMPOLINE 0x80553C5Cu
#define CPK_CRI_UPDATE 0x805546D4u

typedef struct
{
  bool active;
  bool saved_valid;
  bool skip_update_once;
  u32 gpr[13];
  u32 lr;
  u32 ctr;
  u32 cr;
  u32 xer;
  u32 msr;
  u32 fpscr;
  f64 fpr[32];
  f64 ps1[32];
} CallbackContext;

static binder_slot_t g_binders[CPK_MAX_BINDERS];
static bind_slot_t g_binds[CPK_MAX_BINDS];
static loader_slot_t g_loaders[CPK_MAX_LOADERS];
static u32 g_next_binder_handle = 0x4B000001u;
static u32 g_next_bind_id = 1;
static u32 g_next_loader_handle = 0x4C000001u;
static CallbackContext g_cb;

static void cpk_job_cancel(loader_slot_t* l);

static binder_slot_t* find_binder(u32 handle)
{
  if (!handle)
    return NULL;
  for (size_t i = 0; i < CPK_MAX_BINDERS; ++i)
  {
    if (g_binders[i].used && g_binders[i].handle == handle)
      return &g_binders[i];
  }
  return NULL;
}

static bind_slot_t* find_bind(u32 id)
{
  if (!id)
    return NULL;
  for (size_t i = 0; i < CPK_MAX_BINDS; ++i)
  {
    if (g_binds[i].used && g_binds[i].id == id)
      return &g_binds[i];
  }
  return NULL;
}

static loader_slot_t* find_loader(u32 handle)
{
  if (!handle)
    return NULL;
  for (size_t i = 0; i < CPK_MAX_LOADERS; ++i)
  {
    if (g_loaders[i].used && g_loaders[i].handle == handle)
      return &g_loaders[i];
  }
  return NULL;
}

static bind_slot_t* alloc_bind(void)
{
  for (size_t i = 0; i < CPK_MAX_BINDS; ++i)
  {
    if (!g_binds[i].used)
    {
      memset(&g_binds[i], 0, sizeof(g_binds[i]));
      g_binds[i].used = true;
      g_binds[i].id = g_next_bind_id++;
      if (g_next_bind_id == 0)
        g_next_bind_id = 1;
      return &g_binds[i];
    }
  }
  return NULL;
}

static void free_bind(bind_slot_t* b)
{
  if (!b)
    return;
  if (b->archive)
    cpk_archive_free(b->archive);
  memset(b, 0, sizeof(*b));
}

// ---------------------------------------------------------------------------
// Guest-memory file loading.
// ---------------------------------------------------------------------------

typedef struct
{
  bind_slot_t* bind;
  cpk_archive_t* archive;
  cpk_entry_t* entry;
  char host_path[CPK_MAX_HOST_PATH];
  u64 size;
} FileLocation;

static bool locate_file(u32 binder, const char* path, FileLocation* loc)
{
  memset(loc, 0, sizeof(*loc));
  if (!path || !*path)
    return false;

  char q[CPK_MAX_PATH];
  normalize_path(path, q, sizeof(q), true);
  if (!q[0])
    return false;

  // CPK binds attached to the requested binder, then any bound CPK.
  for (int pass = 0; pass < 2; ++pass)
  {
    for (size_t i = 0; i < CPK_MAX_BINDS; ++i)
    {
      bind_slot_t* b = &g_binds[i];
      if (!b->used || b->kind != BIND_KIND_CPK ||
          b->status != CRI_BINDER_STATUS_COMPLETE || !b->archive)
        continue;
      if (pass == 0 && b->binder != binder)
        continue;
      cpk_entry_t* e = cpk_find_entry_key(b->archive, q);
      if (!e)
        continue;
      loc->bind = b;
      loc->archive = b->archive;
      loc->entry = e;
      loc->size = e->extract_size;
      return true;
    }
  }

  // Loose files bound to the requested binder (or any binder).
  for (int pass = 0; pass < 2; ++pass)
  {
    for (size_t i = 0; i < CPK_MAX_BINDS; ++i)
    {
      bind_slot_t* b = &g_binds[i];
      if (!b->used || b->kind != BIND_KIND_FILE ||
          b->status != CRI_BINDER_STATUS_COMPLETE)
        continue;
      if (pass == 0 && b->binder != binder)
        continue;
      if (strcmp(b->path_key, q) != 0)
        continue;
      u64 sz = 0;
      if (host_file_size(b->host_path, &sz))
      {
        loc->bind = b;
        snprintf(loc->host_path, sizeof(loc->host_path), "%s", b->host_path);
        loc->size = sz;
        return true;
      }
    }
  }

  // Loose filesystem fallback (game/files/<path>, game/<path>, ...).
  char host[CPK_MAX_HOST_PATH];
  if (resolve_host_path(path, host, sizeof(host)))
  {
    u64 sz = 0;
    if (host_file_size(host, &sz))
    {
      snprintf(loc->host_path, sizeof(loc->host_path), "%s", host);
      loc->size = sz;
      return true;
    }
  }
  return false;
}

static bool load_stream_to_guest(CPUState* cpu, FILE* f, u64 host_offset, u64 req, u32 buffer)
{
  if (req == 0)
    return true;
  if (!cpu || !f || !buffer)
    return false;
  if (CPK_FSEEK(f, host_offset) != 0)
    return false;
  u8 chunk[65536];
  u64 done = 0;
  while (done < req)
  {
    size_t want = sizeof(chunk);
    if ((u64)want > req - done)
      want = (size_t)(req - done);
    const size_t got = fread(chunk, 1, want, f);
    if (got == 0)
      return false;
    if (!guest_write_bytes(cpu, buffer + (u32)done, chunk, got))
      return false;
    done += got;
  }
  return true;
}

static int load_loose_file(const char* host_path, u64 offset, u64 load_size, u64 buffer_size,
                           CPUState* cpu, u32 buffer)
{
  FILE* f = fopen(host_path, "rb");
  if (!f)
    return CRI_ERR_NG;
  u64 file_size = 0;
  if (!host_file_size(host_path, &file_size))
  {
    fclose(f);
    return CRI_ERR_NG;
  }
  u64 avail = file_size > offset ? file_size - offset : 0;
  u64 req = load_size;
  if (req == 0)
    req = avail;
  if (buffer_size && req > buffer_size)
    req = buffer_size;
  if (req > avail)
    req = avail;
  bool ok = load_stream_to_guest(cpu, f, offset, req, buffer);
  fclose(f);
  return ok ? CRI_OK : CRI_ERR_NG;
}

static u32 cpk_entry_index(const cpk_archive_t* cpk, const cpk_entry_t* e)
{
  if (!cpk || !cpk->entries || !e || e < cpk->entries || e >= cpk->entries + cpk->count)
    return UINT32_MAX;
  return (u32)(e - cpk->entries);
}

static bool cpk_copy_decoded_to_guest(CPUState* cpu, const u8* decoded, u64 decoded_len,
                                      u64 offset, u64 req, u32 buffer)
{
  if (req == 0 || offset >= decoded_len)
    return true;
  u64 n = req;
  if (n > decoded_len - offset)
    n = decoded_len - offset;
  return guest_write_bytes(cpu, buffer, decoded + offset, (size_t)n);
}

static bool cpk_archive_slice_to_guest(CPUState* cpu, cpk_archive_t* cpk, u64 host_offset,
                                       u64 req, u32 buffer)
{
  if (req == 0)
    return true;
  if (req <= (u64)SIZE_MAX)
  {
    const u8* p = cpk_archive_ptr(cpk, host_offset, (size_t)req);
    if (p)
      return guest_write_bytes(cpu, buffer, p, (size_t)req);
  }
  if (!cpk || !cpk->fp)
    return false;
  return load_stream_to_guest(cpu, cpk->fp, host_offset, req, buffer);
}

static int cpk_entry_load(cpk_archive_t* cpk, const cpk_entry_t* e, u64 offset, u64 load_size,
                          u64 buffer_size, CPUState* cpu, u32 buffer)
{
  if (!cpk || (!cpk->fp && !cpk->map) || !e)
    return CRI_ERR_NG;
  const u64 actual = e->actual_offset;
  if (actual >= cpk->host_size)
    return CRI_ERR_NG;

  u64 avail = e->extract_size > offset ? e->extract_size - offset : 0;
  u64 req = load_size;
  if (req == 0)
    req = avail;
  if (buffer_size && req > buffer_size)
    req = buffer_size;
  if (req > avail)
    req = avail;
  if (req > 0 && !buffer)
    return CRI_ERR_NG;

  const u32 idx = cpk_entry_index(cpk, e);
  if (idx != UINT32_MAX)
  {
    u32 cached_len = 0;
    const u8* cached = cpk_decode_cache_find(cpk, idx, &cached_len);
    if (cached)
    {
      const bool ok = cpk_copy_decoded_to_guest(cpu, cached, cached_len, offset, req, buffer);
      return ok ? CRI_OK : CRI_ERR_NG;
    }
  }

  u8 magic[8];
  const u64 file_size = e->file_size;
  if (file_size < 8)
    return CRI_ERR_NG;
  const u8* magic_ptr = cpk_archive_ptr(cpk, actual, 8u);
  if (magic_ptr)
    memcpy(magic, magic_ptr, 8);
  else if (!cpk_archive_read_at(cpk, actual, magic, 8))
    return CRI_ERR_NG;

  if (memcmp(magic, "CRILAYLA", 8) == 0)
  {
    if (file_size > CPK_MAX_RAW_ALLOC)
      return CRI_ERR_NG;
    const u8* raw_ptr = cpk_archive_ptr(cpk, actual, (size_t)file_size);
    u8* raw_owned = NULL;
    if (!raw_ptr)
    {
      if (!cpk->fp)
        return CRI_ERR_NG;
      raw_owned = (u8*)malloc((size_t)file_size);
      if (!raw_owned)
        return CRI_ERR_NG;
      if (!cpk_archive_read_at(cpk, actual, raw_owned, (size_t)file_size))
      {
        free(raw_owned);
        return CRI_ERR_NG;
      }
      raw_ptr = raw_owned;
    }
    u64 out_len = 0;
    u8* decoded = crilayla_decompress(raw_ptr, (size_t)file_size, e->extract_size, &out_len);
    free(raw_owned);
    if (!decoded)
      return CRI_ERR_NG;
    bool ok = cpk_copy_decoded_to_guest(cpu, decoded, out_len, offset, req, buffer);
    if (idx != UINT32_MAX && out_len <= 0xffffffffull)
      cpk_decode_cache_add(cpk, idx, decoded, (u32)out_len);
    else
      free(decoded);
    return ok ? CRI_OK : CRI_ERR_NG;
  }

  // Raw (uncompressed) entry: read the requested slice directly.
  u64 raw_avail = file_size > offset ? file_size - offset : 0;
  if (req > raw_avail)
    req = raw_avail;
  if (req == 0)
    return CRI_OK;
  return cpk_archive_slice_to_guest(cpu, cpk, actual + offset, req, buffer) ? CRI_OK : CRI_ERR_NG;
}

// ---------------------------------------------------------------------------
// CRI FS API handlers.
// ---------------------------------------------------------------------------

static bool hle_binder_create(CPUState* cpu)
{
  const u32 out_ptr = cpu->gpr[3];
  if (!out_ptr)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  binder_slot_t* slot = NULL;
  for (size_t i = 0; i < CPK_MAX_BINDERS; ++i)
  {
    if (!g_binders[i].used)
    {
      slot = &g_binders[i];
      break;
    }
  }
  if (!slot)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  slot->used = true;
  slot->handle = g_next_binder_handle++;
  if (g_next_binder_handle == 0)
    g_next_binder_handle = 0x4B000001u;
  if (!guest_write32(cpu, out_ptr, slot->handle))
  {
    slot->used = false;
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_binder_set_priority(CPUState* cpu)
{
  (void)cpu;
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_binder_get_status(CPUState* cpu)
{
  const u32 id = cpu->gpr[3];
  const u32 out_ptr = cpu->gpr[4];
  bind_slot_t* b = find_bind(id);
  u32 status = CRI_BINDER_STATUS_ERROR;
  if (b)
    status = b->status;
  if (out_ptr)
    guest_write32(cpu, out_ptr, status);
  cpu->gpr[3] = b ? 0u : (u32)(s32)CRI_ERR_NG;
  return true;
}

static bool hle_binder_unbind(CPUState* cpu)
{
  bind_slot_t* b = find_bind(cpu->gpr[3]);
  if (b)
  {
    free_bind(b);
    cpu->gpr[3] = 0;
  }
  else
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
  }
  return true;
}

static bool hle_binder_bind_file(CPUState* cpu, bool is_cpk)
{
  const u32 binder = cpu->gpr[3];
  const u32 path_ptr = cpu->gpr[5];
  const u32 work_ptr = cpu->gpr[6];
  const u32 work_size = cpu->gpr[7];
  const u32 out_ptr = cpu->gpr[8];
  (void)work_ptr;
  (void)work_size;
  if (out_ptr)
    guest_write32(cpu, out_ptr, 0);
  if (!find_binder(binder) || !path_ptr)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  char path[CPK_MAX_PATH];
  if (!guest_read_string(cpu, path_ptr, path, sizeof(path)))
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  bind_slot_t* b = alloc_bind();
  if (!b)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  b->binder = binder;
  normalize_path(path, b->path_key, sizeof(b->path_key), true);
  char host[CPK_MAX_HOST_PATH];
  const bool resolved = resolve_host_path(path, host, sizeof(host));
  if (resolved)
    snprintf(b->host_path, sizeof(b->host_path), "%s", host);
  if (!resolved)
  {
    b->status = CRI_BINDER_STATUS_ERROR;
  }
  else if (is_cpk)
  {
    b->kind = BIND_KIND_CPK;
    b->archive = cpk_archive_open(host);
    b->status = b->archive ? CRI_BINDER_STATUS_COMPLETE : CRI_BINDER_STATUS_ERROR;
  }
  else
  {
    b->kind = BIND_KIND_FILE;
    b->status = CRI_BINDER_STATUS_COMPLETE;
  }
  if (out_ptr)
    guest_write32(cpu, out_ptr, b->id);
  cpu->gpr[3] = 0;
  return true;
}

static bool lookup_cpk_for_loader(const bind_slot_t* b, const char* query, cpk_entry_t** out_e)
{
  if (!b || b->kind != BIND_KIND_CPK || !b->archive)
    return false;
  cpk_entry_t* e = cpk_find_entry(b->archive, query);
  if (!e)
    return false;
  *out_e = e;
  return true;
}

static bool hle_binder_get_file_size(CPUState* cpu)
{
  const u32 binder = cpu->gpr[3];
  const u32 path_ptr = cpu->gpr[4];
  const u32 out_ptr = cpu->gpr[5];
  if (!path_ptr || !out_ptr)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  char path[CPK_MAX_PATH];
  if (!guest_read_string(cpu, path_ptr, path, sizeof(path)))
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  FileLocation loc;
  if (!locate_file(binder, path, &loc))
  {
    // Leave *out_ptr untouched on failure; the game initializes it to its
    // not-found sentinel and tests that sentinel after this call.
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  guest_write64(cpu, out_ptr, loc.size);
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_loader_create(CPUState* cpu)
{
  const u32 out_ptr = cpu->gpr[3];
  if (!out_ptr)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  loader_slot_t* slot = NULL;
  for (size_t i = 0; i < CPK_MAX_LOADERS; ++i)
  {
    if (!g_loaders[i].used)
    {
      slot = &g_loaders[i];
      break;
    }
  }
  if (!slot)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  memset(slot, 0, sizeof(*slot));
  slot->used = true;
  slot->handle = g_next_loader_handle++;
  if (g_next_loader_handle == 0)
    g_next_loader_handle = 0x4C000001u;
  slot->status = CRI_LOADER_STATUS_STOP;
  if (!guest_write32(cpu, out_ptr, slot->handle))
  {
    slot->used = false;
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_loader_destroy(CPUState* cpu)
{
  loader_slot_t* l = find_loader(cpu->gpr[3]);
  if (l)
  {
    cpk_job_cancel(l);
    memset(l, 0, sizeof(*l));
    cpu->gpr[3] = 0;
  }
  else
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
  }
  return true;
}

static bool hle_loader_config(CPUState* cpu)
{
  loader_slot_t* l = find_loader(cpu->gpr[3]);
  if (!l)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  l->config = cpu->gpr[4];
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_loader_callback(CPUState* cpu)
{
  loader_slot_t* l = find_loader(cpu->gpr[3]);
  if (!l)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  l->cb_fn = cpu->gpr[4];
  l->cb_arg = cpu->gpr[5];
  l->cb_pending = false;
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_loader_set_flag(CPUState* cpu)
{
  // 0x80547248 stores a byte flag on the loader; the game only uses it as
  // configuration state, so track acceptance without guest writes.
  loader_slot_t* l = find_loader(cpu->gpr[3]);
  if (!l)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_loader_stop(CPUState* cpu)
{
  loader_slot_t* l = find_loader(cpu->gpr[3]);
  if (!l)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  if (l->status != CRI_LOADER_STATUS_COMPLETE && l->status != CRI_LOADER_STATUS_ERROR)
  {
    cpk_job_cancel(l);
    l->cancel = true;
    l->status = CRI_LOADER_STATUS_STOP;
  }
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_loader_get_status(CPUState* cpu)
{
  const u32 handle = cpu->gpr[3];
  const u32 out_ptr = cpu->gpr[4];
  loader_slot_t* l = find_loader(handle);
  if (!l)
  {
    if (out_ptr)
      guest_write32(cpu, out_ptr, CRI_LOADER_STATUS_ERROR);
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  u32 status = l->status;
  if (l->cancel && status != CRI_LOADER_STATUS_COMPLETE && status != CRI_LOADER_STATUS_ERROR)
    status = CRI_LOADER_STATUS_STOP;
  if (out_ptr)
    guest_write32(cpu, out_ptr, status);
  cpu->gpr[3] = 0;
  return true;
}

// ---------------------------------------------------------------------------
// Asynchronous CRI loader jobs.
//
// criFsLoader_Load is asynchronous in CRI FS: the guest polls GetStatus or
// waits for the completion callback while other work continues.  Reading and
// CRILAYLA decompression happen on a host worker thread; copying into guest
// RAM and all CPK archive/cache mutation stay on the CPU thread.  The archive
// is retained for the lifetime of the job so unbinding a binder cannot pull a
// mapped archive out from under the worker.
// ---------------------------------------------------------------------------

enum
{
  CPK_JOB_KIND_COMPRESSED = 1,
  CPK_JOB_KIND_RAW = 2,
};

enum
{
  CPK_JOB_STATE_QUEUED = 1,
  CPK_JOB_STATE_RUNNING = 2,
  CPK_JOB_STATE_DONE = 3,
};

#define CPK_MAX_JOBS 32

typedef struct
{
  bool used;
  bool cancelled;
  u8 state;
  u32 id;
  u32 loader_handle;
  int kind;
  char host_path[CPK_MAX_HOST_PATH];
  u64 read_offset;
  u64 read_len;
  u64 extract_size;
  u64 slice_offset;
  u64 slice_req;
  u32 buffer;
  u32 entry_index;
  cpk_archive_t* archive;
  const u8* map_ptr;
  int result;
  u8* data;
  u64 data_len;
} cpk_job_t;

static void cpk_job_execute(cpk_job_t* j)
{
  j->result = CRI_ERR_NG;
  j->data = NULL;
  j->data_len = 0;
  if (j->kind == CPK_JOB_KIND_COMPRESSED)
  {
    if (!j->map_ptr && j->read_len > 0)
    {
      if (j->read_len > (u64)SIZE_MAX || j->read_len > CPK_MAX_RAW_ALLOC)
        return;
      FILE* f = fopen(j->host_path, "rb");
      if (!f)
        return;
      u8* raw = NULL;
      if (CPK_FSEEK(f, j->read_offset) == 0)
      {
        raw = (u8*)malloc((size_t)j->read_len);
        if (raw && fread(raw, 1, (size_t)j->read_len, f) != (size_t)j->read_len)
        {
          free(raw);
          raw = NULL;
        }
      }
      fclose(f);
      if (!raw)
        return;
      u64 out_len = 0;
      u8* decoded = crilayla_decompress(raw, (size_t)j->read_len, j->extract_size, &out_len);
      free(raw);
      if (!decoded)
        return;
      j->data = decoded;
      j->data_len = out_len;
      j->result = CRI_OK;
      return;
    }
    if (!j->map_ptr || j->read_len < 8 || j->read_len > CPK_MAX_RAW_ALLOC)
      return;
    u64 out_len = 0;
    u8* decoded = crilayla_decompress(j->map_ptr, (size_t)j->read_len, j->extract_size, &out_len);
    if (!decoded)
      return;
    j->data = decoded;
    j->data_len = out_len;
    j->result = CRI_OK;
    return;
  }

  if (j->slice_req == 0)
  {
    j->result = CRI_OK;
    return;
  }
  if (j->slice_req > (u64)SIZE_MAX || j->slice_req > CPK_MAX_RAW_ALLOC)
    return;
  const size_t req = (size_t)j->slice_req;
  u8* buf = (u8*)malloc(req);
  if (!buf)
    return;
  bool ok = false;
  if (j->map_ptr)
  {
    memcpy(buf, j->map_ptr, req);
    ok = true;
  }
  else
  {
    FILE* f = fopen(j->host_path, "rb");
    if (f)
    {
      if (CPK_FSEEK(f, j->read_offset) == 0 && fread(buf, 1, req, f) == req)
        ok = true;
      fclose(f);
    }
  }
  if (!ok)
  {
    free(buf);
    return;
  }
  j->data = buf;
  j->data_len = (u64)req;
  j->result = CRI_OK;
}

static void cpk_job_release(cpk_job_t* j)
{
  if (!j)
    return;
  free(j->data);
  j->data = NULL;
  if (j->archive)
  {
    cpk_archive_free(j->archive);
    j->archive = NULL;
  }
}

static void cpk_job_apply_result(CPUState* cpu, loader_slot_t* l, cpk_job_t* j)
{
  if (j->result == CRI_OK)
  {
    if (j->kind == CPK_JOB_KIND_COMPRESSED)
    {
      if (j->slice_req && j->slice_offset < j->data_len)
      {
        u64 n = j->slice_req;
        if (n > j->data_len - j->slice_offset)
          n = j->data_len - j->slice_offset;
        if (!j->data || !guest_write_bytes(cpu, j->buffer, j->data + j->slice_offset, (size_t)n))
          j->result = CRI_ERR_NG;
      }
      if (j->result == CRI_OK && j->archive && j->entry_index != UINT32_MAX &&
          j->data && j->data_len > 0 && j->data_len <= 0xffffffffull)
      {
        cpk_decode_cache_add(j->archive, j->entry_index, j->data, (u32)j->data_len);
        j->data = NULL; // ownership transferred to the decode cache
      }
    }
    else if (j->slice_req && j->buffer)
    {
      if (!j->data || !guest_write_bytes(cpu, j->buffer, j->data, (size_t)j->data_len))
        j->result = CRI_ERR_NG;
    }
  }
  if (l)
  {
    l->status = j->result == CRI_OK ? CRI_LOADER_STATUS_COMPLETE : CRI_LOADER_STATUS_ERROR;
    if (l->cb_fn != 0)
      l->cb_pending = true;
  }
  cpk_job_release(j);
}

#if !defined(_WIN32)
static pthread_mutex_t g_cpk_job_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cpk_job_cond = PTHREAD_COND_INITIALIZER;
#define CPK_WORKER_MAX 8
static pthread_t g_cpk_worker_threads[CPK_WORKER_MAX];
static u32 g_cpk_worker_count;
static bool g_cpk_worker_started;
static cpk_job_t g_cpk_jobs[CPK_MAX_JOBS];
static u32 g_next_job_id = 1;

static void* cpk_worker_main(void* arg)
{
  (void)arg;
  for (;;)
  {
    cpk_job_t* job = NULL;
    pthread_mutex_lock(&g_cpk_job_mutex);
    for (;;)
    {
      for (u32 i = 0; i < CPK_MAX_JOBS; ++i)
      {
        cpk_job_t* j = &g_cpk_jobs[i];
        if (j->used && j->state == CPK_JOB_STATE_QUEUED)
        {
          job = j;
          job->state = CPK_JOB_STATE_RUNNING;
          break;
        }
      }
      if (job)
        break;
      pthread_cond_wait(&g_cpk_job_cond, &g_cpk_job_mutex);
    }
    pthread_mutex_unlock(&g_cpk_job_mutex);
    cpk_job_execute(job);
    pthread_mutex_lock(&g_cpk_job_mutex);
    job->state = CPK_JOB_STATE_DONE;
    pthread_mutex_unlock(&g_cpk_job_mutex);
  }
  return NULL;
}

static bool cpk_async_worker_ensure(void)
{
  if (g_cpk_worker_started)
    return true;
  u32 workers = 4;
  const char* env = getenv("COLORS_CPK_WORKERS");
  if (env && *env)
  {
    char* end = NULL;
    long v = strtol(env, &end, 0);
    if (end != env && v >= 1 && v <= CPK_WORKER_MAX)
      workers = (u32)v;
  }
  u32 started = 0;
  for (u32 i = 0; i < workers; ++i)
  {
    if (pthread_create(&g_cpk_worker_threads[i], NULL, cpk_worker_main, NULL) != 0)
      break;
    pthread_detach(g_cpk_worker_threads[i]);
    ++started;
  }
  if (started == 0)
    return false;
  g_cpk_worker_count = started;
  g_cpk_worker_started = true;
  return true;
}

static bool cpk_job_submit(loader_slot_t* l, cpk_job_t* src)
{
  if (!cpk_async_worker_ensure())
    return false;
  pthread_mutex_lock(&g_cpk_job_mutex);
  cpk_job_t* slot = NULL;
  for (u32 i = 0; i < CPK_MAX_JOBS; ++i)
  {
    if (!g_cpk_jobs[i].used)
    {
      slot = &g_cpk_jobs[i];
      break;
    }
  }
  if (!slot)
  {
    pthread_mutex_unlock(&g_cpk_job_mutex);
    return false;
  }
  u32 id = g_next_job_id++;
  if (id == 0)
    id = g_next_job_id++;
  *slot = *src;
  slot->used = true;
  slot->cancelled = false;
  slot->state = CPK_JOB_STATE_QUEUED;
  slot->id = id;
  slot->loader_handle = l->handle;
  slot->result = CRI_ERR_NG;
  slot->data = NULL;
  slot->data_len = 0;
  l->async_job_id = id;
  if (g_cpk_worker_count > 1)
    pthread_cond_broadcast(&g_cpk_job_cond);
  else
    pthread_cond_signal(&g_cpk_job_cond);
  pthread_mutex_unlock(&g_cpk_job_mutex);
  return true;
}

static void cpk_job_cancel(loader_slot_t* l)
{
  if (!l || l->async_job_id == 0)
    return;
  pthread_mutex_lock(&g_cpk_job_mutex);
  for (u32 i = 0; i < CPK_MAX_JOBS; ++i)
  {
    if (g_cpk_jobs[i].used && g_cpk_jobs[i].id == l->async_job_id)
    {
      g_cpk_jobs[i].cancelled = true;
      break;
    }
  }
  pthread_mutex_unlock(&g_cpk_job_mutex);
  l->async_job_id = 0;
}

static void cpk_jobs_poll(CPUState* cpu)
{
  for (;;)
  {
    cpk_job_t job;
    bool found = false;
    pthread_mutex_lock(&g_cpk_job_mutex);
    for (u32 i = 0; i < CPK_MAX_JOBS; ++i)
    {
      if (g_cpk_jobs[i].used && g_cpk_jobs[i].state == CPK_JOB_STATE_DONE)
      {
        job = g_cpk_jobs[i];
        memset(&g_cpk_jobs[i], 0, sizeof(g_cpk_jobs[i]));
        found = true;
        break;
      }
    }
    pthread_mutex_unlock(&g_cpk_job_mutex);
    if (!found)
      break;
    loader_slot_t* l = find_loader(job.loader_handle);
    const bool current = l && l->used && l->async_job_id == job.id && !job.cancelled;
    if (current && cpu)
    {
      l->async_job_id = 0;
      cpk_job_apply_result(cpu, l, &job);
    }
    else
    {
      cpk_job_release(&job);
    }
  }
}
#else
static bool cpk_job_submit(loader_slot_t* l, cpk_job_t* src)
{
  (void)l;
  (void)src;
  return false;
}
static void cpk_job_cancel(loader_slot_t* l)
{
  if (l)
    l->async_job_id = 0;
}
static void cpk_jobs_poll(CPUState* cpu)
{
  (void)cpu;
}
#endif

static void loader_complete_sync(CPUState* cpu, loader_slot_t* l, int result)
{
  if (result == CRI_OK)
  {
    l->status = CRI_LOADER_STATUS_COMPLETE;
    cpu->gpr[3] = 0;
  }
  else
  {
    l->status = CRI_LOADER_STATUS_ERROR;
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
  }
  if (l->cb_fn != 0)
    l->cb_pending = true;
}

static bool loader_execute(CPUState* cpu, loader_slot_t* l, u32 binder, const char* path,
                           u64 offset, u64 load_size, u64 buffer_size, u32 buffer, bool query_only)
{
  cpk_job_cancel(l);
  l->cancel = false;
  if (!l->used || !path || !*path)
  {
    l->status = CRI_LOADER_STATUS_ERROR;
    return false;
  }

  FileLocation loc;
  if (!locate_file(binder, path, &loc))
  {
    loader_complete_sync(cpu, l, CRI_ERR_NG);
    return false;
  }
  if (query_only || (load_size == 0 && buffer == 0 && buffer_size == 0))
  {
    loader_complete_sync(cpu, l, CRI_OK);
    return true;
  }

  cpk_job_t job;
  memset(&job, 0, sizeof(job));
  job.entry_index = UINT32_MAX;
  job.buffer = buffer;
  job.result = CRI_ERR_NG;

  if (loc.entry && loc.archive)
  {
    cpk_archive_t* cpk = loc.archive;
    cpk_entry_t* e = loc.entry;
    if ((!cpk->fp && !cpk->map) || e->actual_offset >= cpk->host_size)
    {
      loader_complete_sync(cpu, l, CRI_ERR_NG);
      return false;
    }
    const u64 actual = e->actual_offset;
    u64 avail = e->extract_size > offset ? e->extract_size - offset : 0;
    u64 req = load_size;
    if (req == 0)
      req = avail;
    if (buffer_size && req > buffer_size)
      req = buffer_size;
    if (req > avail)
      req = avail;
    if (req > 0 && !buffer)
    {
      loader_complete_sync(cpu, l, CRI_ERR_NG);
      return false;
    }

    const u32 idx = cpk_entry_index(cpk, e);
    if (idx != UINT32_MAX)
    {
      u32 cached_len = 0;
      if (cpk_decode_cache_find(cpk, idx, &cached_len))
      {
        int result = cpk_entry_load(cpk, e, offset, load_size, buffer_size, cpu, buffer);
        loader_complete_sync(cpu, l, result);
        return result == CRI_OK;
      }
    }

    if (e->file_size < 8)
    {
      loader_complete_sync(cpu, l, CRI_ERR_NG);
      return false;
    }
    u8 magic[8];
    const u8* magic_ptr = cpk_archive_ptr(cpk, actual, 8u);
    if (magic_ptr)
      memcpy(magic, magic_ptr, 8);
    else if (!cpk_archive_read_at(cpk, actual, magic, 8))
    {
      loader_complete_sync(cpu, l, CRI_ERR_NG);
      return false;
    }

    if (memcmp(magic, "CRILAYLA", 8) == 0)
    {
      if (e->file_size > CPK_MAX_RAW_ALLOC)
      {
        loader_complete_sync(cpu, l, CRI_ERR_NG);
        return false;
      }
      job.kind = CPK_JOB_KIND_COMPRESSED;
      snprintf(job.host_path, sizeof(job.host_path), "%s", cpk->host_path);
      job.read_offset = actual;
      job.read_len = e->file_size;
      job.extract_size = e->extract_size;
      job.slice_offset = offset;
      job.slice_req = req;
      job.entry_index = idx;
      job.archive = cpk;
      ++cpk->refs;
      job.map_ptr = cpk_archive_ptr(cpk, actual, (size_t)e->file_size);
    }
    else
    {
      u64 raw_avail = e->file_size > offset ? e->file_size - offset : 0;
      u64 raw_req = req;
      if (raw_req > raw_avail)
        raw_req = raw_avail;
      if (raw_req == 0)
      {
        loader_complete_sync(cpu, l, CRI_OK);
        return true;
      }
      if (raw_req > CPK_MAX_RAW_ALLOC)
      {
        int result = cpk_entry_load(cpk, e, offset, load_size, buffer_size, cpu, buffer);
        loader_complete_sync(cpu, l, result);
        return result == CRI_OK;
      }
      job.kind = CPK_JOB_KIND_RAW;
      snprintf(job.host_path, sizeof(job.host_path), "%s", cpk->host_path);
      job.read_offset = actual + offset;
      job.slice_req = raw_req;
      job.map_ptr = cpk_archive_ptr(cpk, actual + offset, (size_t)raw_req);
      if (job.map_ptr)
      {
        job.archive = cpk;
        ++cpk->refs;
      }
    }
  }
  else
  {
    const u64 file_size = loc.size;
    u64 avail = file_size > offset ? file_size - offset : 0;
    u64 req = load_size;
    if (req == 0)
      req = avail;
    if (buffer_size && req > buffer_size)
      req = buffer_size;
    if (req > avail)
      req = avail;
    if (req > 0 && !buffer)
    {
      loader_complete_sync(cpu, l, CRI_ERR_NG);
      return false;
    }
    if (req == 0)
    {
      loader_complete_sync(cpu, l, CRI_OK);
      return true;
    }
    if (req > CPK_MAX_RAW_ALLOC)
    {
      int result = load_loose_file(loc.host_path, offset, load_size, buffer_size, cpu, buffer);
      loader_complete_sync(cpu, l, result);
      return result == CRI_OK;
    }
    job.kind = CPK_JOB_KIND_RAW;
    snprintf(job.host_path, sizeof(job.host_path), "%s", loc.host_path);
    job.read_offset = offset;
    job.slice_req = req;
  }

  if (cpk_job_submit(l, &job))
  {
    l->status = CRI_LOADER_STATUS_LOADING;
    cpu->gpr[3] = 0;
    return true;
  }

  // No worker thread (or no free job slot): complete synchronously.
  cpk_job_execute(&job);
  cpk_job_apply_result(cpu, l, &job);
  cpu->gpr[3] = job.result == CRI_OK ? 0u : (u32)(s32)CRI_ERR_NG;
  return job.result == CRI_OK;
}

static bool hle_loader_load(CPUState* cpu)
{
  const u32 handle = cpu->gpr[3];
  const u32 binder = cpu->gpr[4];
  const u32 path_ptr = cpu->gpr[5];
  const u64 offset = ((u64)cpu->gpr[7] << 32) | (u64)cpu->gpr[8];
  const u64 load_size = ((u64)cpu->gpr[9] << 32) | (u64)cpu->gpr[10];
  const u32 sp = cpu->gpr[1];
  const u32 buffer = guest_read32(cpu, sp + 8);
  const u64 buffer_size = ((u64)guest_read32(cpu, sp + 16) << 32) | (u64)guest_read32(cpu, sp + 20);

  loader_slot_t* l = find_loader(handle);
  if (!l)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  if (!path_ptr)
  {
    l->status = CRI_LOADER_STATUS_ERROR;
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  char path[CPK_MAX_PATH];
  if (!guest_read_string(cpu, path_ptr, path, sizeof(path)))
  {
    l->status = CRI_LOADER_STATUS_ERROR;
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  loader_execute(cpu, l, binder, path, offset, load_size, buffer_size, buffer, false);
  return true;
}

static bool hle_loader_register_file(CPUState* cpu)
{
  const u32 handle = cpu->gpr[3];
  const u32 binder = cpu->gpr[4];
  const u32 path_ptr = cpu->gpr[5];
  loader_slot_t* l = find_loader(handle);
  if (!l || !path_ptr)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  char path[CPK_MAX_PATH];
  if (!guest_read_string(cpu, path_ptr, path, sizeof(path)))
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  FileLocation loc;
  if (!locate_file(binder, path, &loc))
  {
    l->registered = false;
    l->status = CRI_LOADER_STATUS_ERROR;
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  l->registered = true;
  l->reg_binder = binder;
  snprintf(l->reg_path, sizeof(l->reg_path), "%s", path);
  l->reg_size = loc.size;
  l->status = CRI_LOADER_STATUS_STOP;
  l->cancel = false;
  cpu->gpr[3] = 0;
  return true;
}

static bool hle_loader_load_registered(CPUState* cpu)
{
  const u32 handle = cpu->gpr[3];
  const u64 offset = ((u64)cpu->gpr[5] << 32) | (u64)cpu->gpr[6];
  const u64 load_size = ((u64)cpu->gpr[7] << 32) | (u64)cpu->gpr[8];
  const u32 buffer = cpu->gpr[9];
  const u32 sp = cpu->gpr[1];
  const u64 buffer_size = ((u64)guest_read32(cpu, sp + 8) << 32) | (u64)guest_read32(cpu, sp + 12);

  loader_slot_t* l = find_loader(handle);
  if (!l)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  if (!l->registered)
  {
    l->status = CRI_LOADER_STATUS_ERROR;
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  const bool query_only = (load_size == 0 && buffer == 0 && buffer_size == 0);
  loader_execute(cpu, l, l->reg_binder, l->reg_path, offset, load_size, buffer_size, buffer,
                 query_only);
  return true;
}

static bool hle_loader_get_file_size(CPUState* cpu)
{
  const u32 handle = cpu->gpr[3];
  const u32 out_ptr = cpu->gpr[4];
  loader_slot_t* l = find_loader(handle);
  if (!l || !out_ptr)
  {
    cpu->gpr[3] = (u32)(s32)CRI_ERR_PARAM;
    return true;
  }
  if (!l->registered)
  {
    guest_write64(cpu, out_ptr, UINT64_MAX);
    cpu->gpr[3] = (u32)(s32)CRI_ERR_NG;
    return true;
  }
  guest_write64(cpu, out_ptr, l->reg_size);
  cpu->gpr[3] = 0;
  return true;
}

// ---------------------------------------------------------------------------
// Loader completion callback trampoline.
// ---------------------------------------------------------------------------

static loader_slot_t* take_pending_callback(void)
{
  for (size_t i = 0; i < CPK_MAX_LOADERS; ++i)
  {
    loader_slot_t* l = &g_loaders[i];
    if (l->used && l->cb_pending && l->cb_fn != 0)
    {
      l->cb_pending = false;
      return l;
    }
  }
  return NULL;
}

static bool has_pending_callback(void)
{
  for (size_t i = 0; i < CPK_MAX_LOADERS; ++i)
  {
    const loader_slot_t* l = &g_loaders[i];
    if (l->used && l->cb_pending && l->cb_fn != 0)
      return true;
  }
  return false;
}

static void save_callback_context(CPUState* cpu)
{
  memcpy(g_cb.gpr, cpu->gpr, sizeof(g_cb.gpr));
  g_cb.lr = cpu->lr;
  g_cb.ctr = cpu->ctr;
  g_cb.cr = cpu->cr;
  g_cb.xer = cpu->xer;
  g_cb.msr = cpu->msr;
  g_cb.fpscr = cpu->fpscr;
  memcpy(g_cb.fpr, cpu->fpr, sizeof(g_cb.fpr));
  memcpy(g_cb.ps1, cpu->ps1, sizeof(g_cb.ps1));
  g_cb.saved_valid = true;
}

static void restore_callback_context(CPUState* cpu)
{
  if (!g_cb.saved_valid)
    return;
  memcpy(cpu->gpr, g_cb.gpr, sizeof(g_cb.gpr));
  cpu->lr = g_cb.lr;
  cpu->ctr = g_cb.ctr;
  cpu->cr = g_cb.cr;
  cpu->xer = g_cb.xer;
  cpu->msr = g_cb.msr;
  cpu->fpscr = g_cb.fpscr;
  memcpy(cpu->fpr, g_cb.fpr, sizeof(g_cb.fpr));
  memcpy(cpu->ps1, g_cb.ps1, sizeof(g_cb.ps1));
  g_cb.saved_valid = false;
}

static bool start_pending_callback(CPUState* cpu)
{
  loader_slot_t* l = take_pending_callback();
  if (!l)
    return false;
  if (!g_cb.active)
  {
    save_callback_context(cpu);
    g_cb.active = true;
  }
  cpu->gpr[3] = l->cb_arg;
  cpu->gpr[4] = l->handle;
  cpu->lr = CPK_CALLBACK_TRAMPOLINE;
  cpu->pc = l->cb_fn & ~3u;
  return true;
}

static bool handle_callback_return(CPUState* cpu)
{
  if (has_pending_callback())
    return start_pending_callback(cpu);
  restore_callback_context(cpu);
  g_cb.active = false;
  // Let the real criFs update run once after the callbacks.  The host hook
  // recognises this address on the next dispatch and returns false once.
  cpu->pc = CPK_CRI_UPDATE;
  g_cb.skip_update_once = true;
  return true;
}


// ---------------------------------------------------------------------------
// Host-side file access for the audio HLE layer.
// ---------------------------------------------------------------------------

static cpk_archive_t* g_host_archive;

static cpk_archive_t* host_cpk_archive(void)
{
  if (g_host_archive)
    return g_host_archive;
  char host[CPK_MAX_HOST_PATH];
  if (!resolve_host_path("files/sonic2010_0.cpk", host, sizeof(host)))
    return NULL;
  g_host_archive = cpk_archive_open(host);
  return g_host_archive;
}

static bool cpk_entry_read_host(cpk_archive_t* cpk, const cpk_entry_t* e, u8** out_data,
                                u32* out_len)
{
  if (!cpk || (!cpk->fp && !cpk->map) || !e || !out_data || !out_len)
    return false;
  *out_data = NULL;
  *out_len = 0;
  if (e->actual_offset >= cpk->host_size)
    return false;

  const u32 idx = cpk_entry_index(cpk, e);
  if (idx != UINT32_MAX)
  {
    u32 cached_len = 0;
    const u8* cached = cpk_decode_cache_find(cpk, idx, &cached_len);
    if (cached && cached_len > 0)
    {
      u8* copy = (u8*)malloc(cached_len);
      if (!copy)
        return false;
      memcpy(copy, cached, cached_len);
      *out_data = copy;
      *out_len = cached_len;
      return true;
    }
  }

  const u64 file_size = e->file_size;
  if (file_size < 8 || file_size > CPK_MAX_RAW_ALLOC)
    return false;
  u8 magic[8];
  const u8* magic_ptr = cpk_archive_ptr(cpk, e->actual_offset, 8u);
  if (magic_ptr)
    memcpy(magic, magic_ptr, 8);
  else if (!cpk_archive_read_at(cpk, e->actual_offset, magic, 8))
    return false;
  if (memcmp(magic, "CRILAYLA", 8) == 0)
  {
    const u8* raw_ptr = cpk_archive_ptr(cpk, e->actual_offset, (size_t)file_size);
    u8* raw_owned = NULL;
    if (!raw_ptr)
    {
      raw_owned = (u8*)malloc((size_t)file_size);
      if (!raw_owned)
        return false;
      if (!cpk_archive_read_at(cpk, e->actual_offset, raw_owned, (size_t)file_size))
      {
        free(raw_owned);
        return false;
      }
      raw_ptr = raw_owned;
    }
    u64 decoded_len = 0;
    u8* decoded = crilayla_decompress(raw_ptr, (size_t)file_size, e->extract_size, &decoded_len);
    free(raw_owned);
    if (!decoded)
      return false;
    if (decoded_len > 0xffffffffull)
    {
      free(decoded);
      return false;
    }
    const u32 len = (u32)decoded_len;
    if (idx != UINT32_MAX && len > 0 && len <= CPK_DECODE_CACHE_MAX_ENTRY)
    {
      u8* copy = (u8*)malloc(len);
      if (copy)
      {
        memcpy(copy, decoded, len);
        cpk_decode_cache_add(cpk, idx, decoded, len);
        *out_data = copy;
        *out_len = len;
        return true;
      }
    }
    *out_data = decoded;
    *out_len = len;
    return true;
  }

  u64 n = file_size;
  if (e->extract_size && e->extract_size < n)
    n = e->extract_size;
  if (n > CPK_MAX_RAW_ALLOC)
    return false;
  u8* buf = (u8*)malloc((size_t)n);
  if (!buf)
    return false;
  if (!cpk_archive_read_at(cpk, e->actual_offset, buf, (size_t)n))
  {
    free(buf);
    return false;
  }
  *out_data = buf;
  *out_len = (u32)n;
  return true;
}

bool colors_cpk_hle_read_file(const char* path, uint8_t** out_data, uint32_t* out_len)
{
  if (!path || !out_data || !out_len)
    return false;
  *out_data = NULL;
  *out_len = 0;

  FileLocation loc;
  if (locate_file(0, path, &loc))
  {
    if (loc.entry && loc.archive)
    {
      u8* data = NULL;
      u32 len = 0;
      if (!cpk_entry_read_host(loc.archive, loc.entry, &data, &len))
        return false;
      *out_data = data;
      *out_len = len;
      return true;
    }
    if (loc.host_path[0])
    {
      FILE* f = fopen(loc.host_path, "rb");
      if (!f)
        return false;
      if (CPK_FSEEK_END(f) != 0)
      {
        fclose(f);
        return false;
      }
      const long long sz = (long long)CPK_FTELL(f);
      if (sz < 0 || (u64)sz > CPK_MAX_RAW_ALLOC)
      {
        fclose(f);
        return false;
      }
      u8* buf = (u8*)malloc((size_t)sz);
      if (!buf)
      {
        fclose(f);
        return false;
      }
      if (CPK_FSEEK(f, 0) != 0 || (sz && fread(buf, 1, (size_t)sz, f) != (size_t)sz))
      {
        free(buf);
        fclose(f);
        return false;
      }
      fclose(f);
      *out_data = buf;
      *out_len = (u32)sz;
      return true;
    }
  }

  cpk_archive_t* cpk = host_cpk_archive();
  cpk_entry_t* e = cpk_find_entry(cpk, path);
  if (!e)
    return false;
  u8* data = NULL;
  u32 len = 0;
  if (!cpk_entry_read_host(cpk, e, &data, &len))
    return false;
  *out_data = data;
  *out_len = len;
  return true;
}

uint32_t colors_cpk_hle_list_files(const char* suffix, char* out_names, uint32_t cap)
{
  if (!suffix || !out_names || cap == 0)
    return 0;
  out_names[0] = 0;
  cpk_archive_t* cpk = host_cpk_archive();
  if (!cpk)
    return 0;
  const size_t suffix_len = strlen(suffix);
  uint32_t used = 0;
  uint32_t count = 0;
  for (u32 i = 0; i < cpk->count; ++i)
  {
    const char* p = cpk->entries[i].path;
    const size_t n = strlen(p);
    if (n < suffix_len || strcmp(p + n - suffix_len, suffix) != 0)
      continue;
    ++count;
    const size_t need = n + 1;
    if (used + need < cap)
    {
      memcpy(out_names + used, p, n + 1);
      used += (u32)need;
    }
  }
  if (cap > 0)
    out_names[cap - 1] = 0;
  return count;
}

// ---------------------------------------------------------------------------
// Entry point.
// ---------------------------------------------------------------------------

bool colors_cpk_hle_handle(CPUState* cpu, u32 address)
{
  if (!cpu)
    return false;

  // Complete background loads on the CPU thread before exposing status or
  // invoking completion callbacks.
  cpk_jobs_poll(cpu);

  // Callback trampoline and CRI update rendezvous.
  if (address == CPK_CALLBACK_TRAMPOLINE && g_cb.active)
    return handle_callback_return(cpu);
  if (address == CPK_CRI_UPDATE)
  {
    if (g_cb.skip_update_once)
    {
      g_cb.skip_update_once = false;
      return false;
    }
    if (!g_cb.active && has_pending_callback())
      return start_pending_callback(cpu);
    return false;
  }

  bool handled = false;
  switch (address)
  {
  // CRI FS binder API.
  case 0x8054C504u: // criFsBinder_Create
    handled = hle_binder_create(cpu);
    break;
  case 0x8054DB90u: // criFsBinder_BindFile
    handled = hle_binder_bind_file(cpu, false);
    break;
  case 0x8054CCC4u: // criFsBinder_BindCpk
    handled = hle_binder_bind_file(cpu, true);
    break;
  case 0x80550A78u: // criFsBinder_SetPriority
    handled = hle_binder_set_priority(cpu);
    break;
  case 0x8054E098u: // criFsBinder_GetStatus
    handled = hle_binder_get_status(cpu);
    break;
  case 0x8054F1D8u: // criFsBinder_Unbind
    handled = hle_binder_unbind(cpu);
    break;
  case 0x80550768u: // criFsBinder_GetFileSize
    handled = hle_binder_get_file_size(cpu);
    break;

  // CRI FS loader API.
  case 0x80545BD4u: // criFsLoader_Create
    handled = hle_loader_create(cpu);
    break;
  case 0x80545E34u: // criFsLoader_Destroy
    handled = hle_loader_destroy(cpu);
    break;
  case 0x805472FCu: // loader configuration
    handled = hle_loader_config(cpu);
    break;
  case 0x80547248u: // loader flag
    handled = hle_loader_set_flag(cpu);
    break;
  case 0x80546040u: // loader callback
    handled = hle_loader_callback(cpu);
    break;
  case 0x80546090u: // criFsLoader_Load
    handled = hle_loader_load(cpu);
    break;
  case 0x80546298u: // criFsLoader_RegisterFile
    handled = hle_loader_register_file(cpu);
    break;
  case 0x80546360u: // criFsLoader_LoadRegisteredFile
    handled = hle_loader_load_registered(cpu);
    break;
  case 0x805463B8u: // registered-file size query
  case 0x805471BCu: // loader file-size query
    handled = hle_loader_get_file_size(cpu);
    break;
  case 0x80547150u: // criFsLoader_GetStatus
    handled = hle_loader_get_status(cpu);
    break;
  case 0x8054704Cu: // criFsLoader_Stop
    handled = hle_loader_stop(cpu);
    break;

  default:
    return false;
  }
  if (handled)
    cpu->pc = cpu->lr & ~3u;
  return handled;
}
