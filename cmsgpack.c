#include <ctype.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmsgpack.h"

#define RANGE(a, b, c) (a >= b && a <= c)

#define CMSGPACK_NESTING_LIMIT 1000

static inline uint16_t read_uint16(const unsigned char *ptr) {
  return (uint16_t)((uint16_t)ptr[0] << 8 | (uint16_t)ptr[1]);
}

static inline uint32_t read_uint32(const unsigned char *ptr) {
  return (uint32_t)ptr[0] << 24 | (uint32_t)ptr[1] << 16 |
         (uint32_t)ptr[2] << 8 | (uint32_t)ptr[3];
}

static inline uint64_t read_uint64(const unsigned char *ptr) {
  return (uint64_t)ptr[0] << 56 | (uint64_t)ptr[1] << 48 |
         (uint64_t)ptr[2] << 40 | (uint64_t)ptr[3] << 32 |
         (uint64_t)ptr[4] << 24 | (uint64_t)ptr[5] << 16 |
         (uint64_t)ptr[6] << 8 | (uint64_t)ptr[7];
}

static inline int16_t read_int16(const unsigned char *ptr) {
  return (int16_t)read_uint16(ptr);
}

static inline int32_t read_int32(const unsigned char *ptr) {
  return (int32_t)read_uint32(ptr);
}

static inline int64_t read_int64(const unsigned char *ptr) {
  return (int64_t)read_uint64(ptr);
}

static inline uint16_t uint16_to_be(uint16_t value) {
  const unsigned char bytes[2] = {(unsigned char)(value >> 8),
                                  (unsigned char)value};
  uint16_t result;
  memcpy(&result, bytes, sizeof(result));
  return result;
}

static inline uint32_t uint32_to_be(uint32_t value) {
  const unsigned char bytes[4] = {
      (unsigned char)(value >> 24), (unsigned char)(value >> 16),
      (unsigned char)(value >> 8), (unsigned char)value};
  uint32_t result;
  memcpy(&result, bytes, sizeof(result));
  return result;
}

static inline uint64_t uint64_to_be(uint64_t value) {
  const unsigned char bytes[8] = {
      (unsigned char)(value >> 56), (unsigned char)(value >> 48),
      (unsigned char)(value >> 40), (unsigned char)(value >> 32),
      (unsigned char)(value >> 24), (unsigned char)(value >> 16),
      (unsigned char)(value >> 8),  (unsigned char)value};
  uint64_t result;
  memcpy(&result, bytes, sizeof(result));
  return result;
}

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define CMSGPACK_THREAD_LOCAL _Thread_local
#elif defined(__GNUC__) || defined(__clang__)
#define CMSGPACK_THREAD_LOCAL __thread
#else
#define CMSGPACK_THREAD_LOCAL
#endif

typedef struct cmsgpack_arena_block {
  struct cmsgpack_arena_block *next;
  size_t capacity;
  size_t offset;
  uint8_t data[];
} cmsgpack_arena_block_t;

struct cmsgpack_arena {
  cmsgpack_arena_block_t *first_block;
  cmsgpack_arena_block_t *current_block;
  size_t default_block_capacity;
};

static CMSGPACK_THREAD_LOCAL cmsgpack_arena_t *current_arena = NULL;

static CMSGPACK_THREAD_LOCAL const unsigned char *ep;

static void *(*hook_malloc)(size_t sz) = malloc;
static void (*hook_free)(void *ptr) = free;
static void *cmsgpack_malloc(size_t size);
void cmsgpack_free(void *ptr);

const unsigned char *cmsgpack_get_error_ptr(void) { return ep; }

static int cmsgpack_strcasecmp(const char *s1, const char *s2) {
  if (!s1)
    return (s1 == s2) ? 0 : 1;
  if (!s2)
    return 1;
  for (; tolower((unsigned char)*s1) == tolower((unsigned char)*s2); ++s1, ++s2)
    if (*s1 == 0)
      return 0;
  return tolower((unsigned char)*s1) - tolower((unsigned char)*s2);
}

static int cmsgpack_keycmp(const cmsgpack *key, const char *str) {
  if (str && key && (key->type & 255) == CMSGPACK_STRING && key->valuestring &&
      strlen(str) == key->valueuint) {
    return cmsgpack_strcasecmp(str, key->valuestring);
  }
  return 1;
}

static char *cmsgpack_strdup(const char *str) {
  size_t len;
  char *copy;

  if (!str)
    return NULL;
  size_t string_length = strlen(str);
  if (string_length == SIZE_MAX)
    return NULL;
  len = string_length + 1;
  if (!(copy = (char *)cmsgpack_malloc(len)))
    return 0;
  memcpy(copy, str, len);
  return copy;
}

static unsigned char *cmsgpack_memdup(const void *data, size_t len) {
  void *copy;

  if (len == 0)
    return NULL;
  if (!data)
    return NULL;
  if (!(copy = (unsigned char *)cmsgpack_malloc(len)))
    return 0;
  memcpy(copy, data, len);
  return copy;
}

cmsgpack_arena_t *cmsgpack_arena_create(size_t default_block_capacity) {
  cmsgpack_arena_t *arena = malloc(sizeof(cmsgpack_arena_t));
  if (!arena)
    return NULL;

  if (default_block_capacity < 1024)
    default_block_capacity = 1024;
  arena->default_block_capacity = default_block_capacity;

  if (default_block_capacity > SIZE_MAX - sizeof(cmsgpack_arena_block_t)) {
    free(arena);
    return NULL;
  }

  cmsgpack_arena_block_t *block =
      malloc(sizeof(cmsgpack_arena_block_t) + default_block_capacity);
  if (!block) {
    free(arena);
    return NULL;
  }
  block->next = NULL;
  block->capacity = default_block_capacity;
  block->offset = 0;

  arena->first_block = block;
  arena->current_block = block;
  return arena;
}

void cmsgpack_arena_destroy(cmsgpack_arena_t *arena) {
  if (!arena)
    return;
  if (current_arena == arena)
    current_arena = NULL;
  cmsgpack_arena_block_t *block = arena->first_block;
  while (block) {
    cmsgpack_arena_block_t *next = block->next;
    free(block);
    block = next;
  }
  free(arena);
}

static void *cmsgpack_arena_alloc(cmsgpack_arena_t *arena, size_t size) {
  if (!arena || size > SIZE_MAX - 7)
    return NULL;
  size_t aligned_size = (size + 7) & ~(size_t)7;
  cmsgpack_arena_block_t *block = arena->current_block;

  if (aligned_size > block->capacity - block->offset) {
    /* Allocate new block */
    size_t next_capacity = arena->default_block_capacity;
    if (aligned_size > next_capacity) {
      next_capacity = aligned_size;
    }
    if (next_capacity > SIZE_MAX - sizeof(cmsgpack_arena_block_t))
      return NULL;
    cmsgpack_arena_block_t *new_block =
        malloc(sizeof(cmsgpack_arena_block_t) + next_capacity);
    if (!new_block)
      return NULL;

    new_block->next = NULL;
    new_block->capacity = next_capacity;
    new_block->offset = 0;

    block->next = new_block;
    arena->current_block = new_block;
    block = new_block;
  }

  void *ptr = block->data + block->offset;
  block->offset += aligned_size;
  memset(ptr, 0, size);
  return ptr;
}

typedef struct cmsgpack_allocation_header {
  uint64_t magic;
  cmsgpack_arena_t *arena;
  void (*free_fn)(void *);
} cmsgpack_allocation_header_t;

#define CMSGPACK_ALLOCATION_MAGIC UINT64_C(0x434d53475041434b)

static void *cmsgpack_malloc(size_t size) {
  if (size > SIZE_MAX - sizeof(cmsgpack_allocation_header_t))
    return NULL;

  size_t total = sizeof(cmsgpack_allocation_header_t) + size;
  cmsgpack_allocation_header_t *header =
      current_arena ? cmsgpack_arena_alloc(current_arena, total)
                    : hook_malloc(total);
  if (!header)
    return NULL;

  header->magic = CMSGPACK_ALLOCATION_MAGIC;
  header->arena = current_arena;
  header->free_fn = current_arena ? NULL : hook_free;
  return header + 1;
}

void cmsgpack_free(void *ptr) {
  if (!ptr)
    return;
  cmsgpack_allocation_header_t *header =
      ((cmsgpack_allocation_header_t *)ptr) - 1;
  if (header->magic != CMSGPACK_ALLOCATION_MAGIC)
    return;
  if (!header->arena && header->free_fn)
    header->free_fn(header);
}

void cmsgpack_use_arena(cmsgpack_arena_t *arena) { current_arena = arena; }

void cmsgpack_init_hooks(cmsgpack_hooks *hooks) {
  if (!hooks) { /* Reset hooks */
    hook_malloc = malloc;
    hook_free = free;
    return;
  }

  hook_malloc = (hooks->malloc_fn) ? hooks->malloc_fn : malloc;
  hook_free = (hooks->free_fn) ? hooks->free_fn : free;
}

/* Internal constructor. */
static cmsgpack *cmsgpack_new_item(void) {
  cmsgpack *node = (cmsgpack *)cmsgpack_malloc(sizeof(cmsgpack));
  if (node)
    memset(node, 0, sizeof(cmsgpack));
  return node;
}

/* Delete a msgpack structure. */
void cmsgpack_delete(cmsgpack *c) {
  cmsgpack *next;
  while (c) {
    next = c->next;
    if (c->key)
      cmsgpack_delete(c->key);
    if (!(c->type & CMSGPACK_REF) && c->child)
      cmsgpack_delete(c->child);
    if (!(c->type & CMSGPACK_REF)) {
      if ((c->type & 255) == CMSGPACK_STRING)
        cmsgpack_free(c->valuestring);
      else if ((c->type & 255) == CMSGPACK_BINARY ||
               (c->type & 255) == CMSGPACK_EXT)
        cmsgpack_free(c->valuebinary);
    }
    cmsgpack_free(c);
    c = next;
  }
}

/* Render the number nicely from the given item into a string. */
static char *print_number(cmsgpack *item) {
  char *str = (char *)cmsgpack_malloc(32);
  if (!str)
    return NULL;

  if ((item->type & 255) == CMSGPACK_INT) {
    if (item->type & CMSGPACK_UINT)
      snprintf(str, 32, "%" PRIu64, item->valueuint);
    else
      snprintf(str, 32, "%" PRId64, item->valueint);
  } else if (!isfinite(item->valuedouble)) {
    memcpy(str, "null", sizeof("null"));
  } else {
    snprintf(str, 32, "%.17g", item->valuedouble);
  }
  return str;
}

/* Render blob into printable output */
static char *print_binary(cmsgpack *item) {
  if (item->valueuint > (SIZE_MAX - 3) / 2)
    return NULL;
  size_t length = (size_t)item->valueuint;
  char *str = (char *)cmsgpack_malloc(length * 2 + 3);
  if (!str)
    return NULL;
  static const char hex[] = "0123456789abcdef";
  const unsigned char *data = item->valuebinary;
  char *out = str;
  *out++ = '\"';
  for (size_t i = 0; i < length; ++i) {
    *out++ = hex[data[i] >> 4];
    *out++ = hex[data[i] & 0x0f];
  }
  *out++ = '\"';
  *out = '\0';
  return str;
}

/* Render extended data into printable output */
static char *print_extended(cmsgpack *item) {
  if (item->valueuint > (SIZE_MAX - 40) / 2)
    return NULL;
  size_t length = (size_t)item->valueuint;
  size_t capacity = length * 2 + 40;
  char *str = (char *)cmsgpack_malloc(capacity);
  if (!str)
    return NULL;
  int prefix =
      snprintf(str, capacity, "{\"etype\":%d,\"data\":\"", (int)item->ext_type);
  if (prefix < 0 || (size_t)prefix >= capacity) {
    cmsgpack_free(str);
    return NULL;
  }
  static const char hex[] = "0123456789abcdef";
  const unsigned char *data = item->valuebinary;
  char *out = str + prefix;
  for (size_t i = 0; i < length; ++i) {
    *out++ = hex[data[i] >> 4];
    *out++ = hex[data[i] & 0x0f];
  }
  memcpy(out, "\"}", sizeof("\"}"));
  return str;
}

/* Render number into binary */
static void encode_number(cmsgpack *item, FILE *stream) {
  if ((item->type & 255) == CMSGPACK_INT) {
    if (item->type & CMSGPACK_UINT) {
      uint64_t val = item->valueuint;
      if (val <= 127) {
        uint8_t onum = (uint8_t)val;
        fwrite(&onum, 1, 1, stream);
      } else if (val <= UINT8_MAX) {
        uint8_t onum = (uint8_t)val;
        fwrite("\xcc", 1, 1, stream);
        fwrite(&onum, 1, 1, stream);
      } else if (val <= UINT16_MAX) {
        uint16_t onum = uint16_to_be((uint16_t)val);
        fwrite("\xcd", 1, 1, stream);
        fwrite(&onum, sizeof(onum), 1, stream);
      } else if (val <= UINT32_MAX) {
        uint32_t onum = uint32_to_be((uint32_t)val);
        fwrite("\xce", 1, 1, stream);
        fwrite(&onum, sizeof(onum), 1, stream);
      } else {
        uint64_t onum = uint64_to_be(val);
        fwrite("\xcf", 1, 1, stream);
        fwrite(&onum, sizeof(onum), 1, stream);
      }
      return;
    }
    int64_t val = item->valueint;
    if (val >= 0) {
      if (val <= 127) { /* positive fixint */
        uint8_t onum = (uint8_t)val;
        fwrite(&onum, 1, 1, stream);
      } else if (val <= UINT8_MAX) { /* uint 8 */
        uint8_t onum = (uint8_t)val;
        fwrite("\xcc", 1, 1, stream);
        fwrite(&onum, 1, 1, stream);
      } else if (val <= UINT16_MAX) { /* uint 16 */
        uint16_t onum = uint16_to_be((uint16_t)val);
        fwrite("\xcd", 1, 1, stream);
        fwrite(&onum, sizeof(uint16_t), 1, stream);
      } else if (val <= UINT32_MAX) { /* uint 32 */
        uint32_t onum = uint32_to_be((uint32_t)val);
        fwrite("\xce", 1, 1, stream);
        fwrite(&onum, sizeof(uint32_t), 1, stream);
      } else { /* uint 64 */
        uint64_t onum = uint64_to_be((uint64_t)val);
        fwrite("\xcf", 1, 1, stream);
        fwrite(&onum, sizeof(uint64_t), 1, stream);
      }
    } else {
      if (val >= -32) { /* negative fixint */
        int8_t onum = (int8_t)(0xe0 | (val & 0x1f));
        fwrite(&onum, 1, 1, stream);
      } else if (val >= INT8_MIN) { /* int 8 */
        int8_t onum = (int8_t)val;
        fwrite("\xd0", 1, 1, stream);
        fwrite(&onum, 1, 1, stream);
      } else if (val >= INT16_MIN) { /* int 16 */
        int16_t onum = (int16_t)uint16_to_be((uint16_t)val);
        fwrite("\xd1", 1, 1, stream);
        fwrite(&onum, sizeof(int16_t), 1, stream);
      } else if (val >= INT32_MIN) { /* int 32 */
        int32_t onum = (int32_t)uint32_to_be((uint32_t)val);
        fwrite("\xd2", 1, 1, stream);
        fwrite(&onum, sizeof(int32_t), 1, stream);
      } else { /* int 64 */
        int64_t onum = (int64_t)uint64_to_be((uint64_t)val);
        fwrite("\xd3", 1, 1, stream);
        fwrite(&onum, sizeof(int64_t), 1, stream);
      }
    }
  } else if ((item->type & 255) == CMSGPACK_FLOAT) {
    float fval = (float)item->valuedouble;
    if ((double)fval ==
        item->valuedouble) { /* float32 (lossless representation possible) */
      uint32_t onum;
      memcpy(&onum, &fval, sizeof(uint32_t));
      onum = uint32_to_be(onum);
      fwrite("\xca", sizeof(uint8_t), 1, stream);
      fwrite(&onum, sizeof(uint32_t), 1, stream);
    } else { /* float64 */
      double num = item->valuedouble;
      uint64_t onum;
      memcpy(&onum, &num, sizeof(uint64_t));
      onum = uint64_to_be(onum);
      fwrite("\xcb", sizeof(uint8_t), 1, stream);
      fwrite(&onum, sizeof(uint64_t), 1, stream);
    }
  }
}

/* Render blob into binary */
static void encode_binary(cmsgpack *item, FILE *stream) {
  size_t num = item->valueuint;
  if (num <= UINT8_MAX) { /* bin8 */
    uint8_t onum = (uint8_t)num;
    fwrite("\xc4", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    if (num > 0)
      fwrite(item->valuebinary, num, 1, stream);
  } else if (num <= UINT16_MAX) { /* bin16 */
    uint16_t onum = uint16_to_be((uint16_t)num);
    fwrite("\xc5", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
    if (num > 0)
      fwrite(item->valuebinary, num, 1, stream);
  } else { /* bin32 */
    uint32_t onum = uint32_to_be((uint32_t)num);
    fwrite("\xc6", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
    if (num > 0)
      fwrite(item->valuebinary, num, 1, stream);
  }
}

static void encode_extended(cmsgpack *item, FILE *stream) {
  size_t num = item->valueuint;
  if (num == 1 || num == 2 || num == 4 || num == 8 || num == 16) {
    uint8_t onum = num == 1   ? 0xd4
                   : num == 2 ? 0xd5
                   : num == 4 ? 0xd6
                   : num == 8 ? 0xd7
                              : 0xd8;
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    if (num > 0)
      fwrite(item->valuebinary, num, 1, stream);
  } else if (num <= UINT8_MAX) { /* ext8 */
    uint8_t onum = (uint8_t)num;
    fwrite("\xc7", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    if (num > 0)
      fwrite(item->valuebinary, num, 1, stream);
  } else if (num <= UINT16_MAX) { /* ext16 */
    uint16_t onum = uint16_to_be((uint16_t)num);
    fwrite("\xc8", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    if (num > 0)
      fwrite(item->valuebinary, num, 1, stream);
  } else { /* ext32 */
    uint32_t onum = uint32_to_be((uint32_t)num);
    fwrite("\xc9", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    if (num > 0)
      fwrite(item->valuebinary, num, 1, stream);
  }
}

/* Render string into binary */
static void encode_string(cmsgpack *item, FILE *stream) {
  size_t num = (size_t)item->valueuint;
  if (num < 32) { /* fixstr */
    uint8_t onum = (uint8_t)(0xa0u | (uint8_t)num);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    if (num > 0)
      fwrite(item->valuestring, num, 1, stream);
  } else if (num <= UINT8_MAX) { /* str8 */
    uint8_t onum = (uint8_t)num;
    fwrite("\xd9", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    if (num > 0)
      fwrite(item->valuestring, num, 1, stream);
  } else if (num <= UINT16_MAX) { /* str16 */
    uint16_t onum = uint16_to_be((uint16_t)num);
    fwrite("\xda", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
    if (num > 0)
      fwrite(item->valuestring, num, 1, stream);
  } else { /* str32 */
    uint32_t onum = uint32_to_be((uint32_t)num);
    fwrite("\xdb", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
    if (num > 0)
      fwrite(item->valuestring, num, 1, stream);
  }
}

/* Parse the input text into an unescaped cstring, and populate item. */
static const unsigned char *parse_string(cmsgpack *item,
                                         const unsigned char *str, size_t count,
                                         size_t len) {
  char *out = NULL;

  if (len < count || count == SIZE_MAX)
    return 0;
  out = (char *)cmsgpack_malloc(
      count + 1); /* This is how long we need for the string. */
  if (!out)
    return 0;
  memset(out, 0, count + 1);

  item->type = CMSGPACK_STRING;
  memcpy(out, str, count);
  item->valuestring = out;
  item->valueuint = count;

  return str + count;
}

/* Parse the input text into a binary blob, and populate item. */
static const unsigned char *parse_binary(cmsgpack *item,
                                         const unsigned char *str, size_t count,
                                         size_t len) {
  unsigned char *out = NULL;

  if (len < count)
    return 0;
  if (count > 0) {
    out = (unsigned char *)cmsgpack_malloc(count);
    if (!out)
      return 0;
    memcpy(out, str, count);
  }

  item->type = CMSGPACK_BINARY;
  item->valuebinary = out;
  item->valueuint = count;

  return str + count;
}

/* Parse extended data and populate item. */
static const unsigned char *parse_extended(cmsgpack *item,
                                           const unsigned char *str,
                                           size_t count, size_t len) {
  unsigned char *out = NULL;

  if (len < 1 || count > len - 1)
    return 0;
  if (count > 0) {
    out = (unsigned char *)cmsgpack_malloc(count);
    if (!out)
      return 0;
  }

  item->type = CMSGPACK_EXT;
  item->ext_type = (int8_t)*str;
  str++;
  if (count > 0)
    memcpy(out, str, count);
  item->valuebinary = out;
  item->valueuint = count;

  return str + count;
}

/* Render the cstring provided to an escaped version that can be printed. */
static char *print_string_ptr(const char *str, size_t string_length) {
  const unsigned char *ptr;
  char *ptr2, *out;
  size_t len = 0;
  unsigned char token;

  if (!str)
    return cmsgpack_strdup("");
  ptr = (const unsigned char *)str;
  for (size_t i = 0; i < string_length; i++, ptr++) {
    token = *ptr;
    if (len >= SIZE_MAX - 10) {
      return 0; /* overflow protection */
    }
    len++;
    if (token != 0 && strchr("\"\\\b\f\n\r\t", token))
      len++;
    else if (token < 32)
      len += 5;
  }

  if (len > SIZE_MAX - 3) {
    return 0;
  }
  out = (char *)cmsgpack_malloc(len + 3);
  if (!out)
    return 0;

  ptr2 = out;
  ptr = (const unsigned char *)str;
  *ptr2++ = '\"';
  for (size_t i = 0; i < string_length; i++) {
    if ((unsigned char)*ptr > 31 && *ptr != '\"' && *ptr != '\\')
      *ptr2++ = (char)*ptr++;
    else {
      *ptr2++ = '\\';
      switch (token = *ptr++) {
      case '\\':
        *ptr2++ = '\\';
        break;
      case '\"':
        *ptr2++ = '\"';
        break;
      case '\b':
        *ptr2++ = 'b';
        break;
      case '\f':
        *ptr2++ = 'f';
        break;
      case '\n':
        *ptr2++ = 'n';
        break;
      case '\r':
        *ptr2++ = 'r';
        break;
      case '\t':
        *ptr2++ = 't';
        break;
      default:
        *ptr2++ = 'u';
        *ptr2++ = '0';
        *ptr2++ = '0';
        static const char hex[] = "0123456789abcdef";
        *ptr2++ = hex[token >> 4];
        *ptr2++ = hex[token & 0x0f];
        break; /* escape and print */
      }
    }
  }
  *ptr2++ = '\"';
  *ptr2++ = 0;
  return out;
}
/* Invote print_string_ptr (which is useful) on an item. */
static char *print_string(cmsgpack *item) {
  return print_string_ptr(item->valuestring, (size_t)item->valueuint);
}

/* Predeclare these prototypes. */
static const unsigned char *
parse_value(cmsgpack *item, const unsigned char *value, size_t len, int depth);
static char *print_value(cmsgpack *item, int depth, int fmt);
static void encode_value(cmsgpack *item, FILE *stream);
static const unsigned char *parse_array(cmsgpack *item,
                                        const unsigned char *value,
                                        size_t count, size_t len, int depth);
static char *print_array(cmsgpack *item, int depth, int fmt);
static void encode_array(cmsgpack *item, FILE *stream);
static const unsigned char *parse_map(cmsgpack *item,
                                      const unsigned char *value, size_t count,
                                      size_t len, int depth);
static char *print_map(cmsgpack *item, int depth, int fmt);
static void encode_map(cmsgpack *item, FILE *stream);
static int validate_value(const cmsgpack *item, int depth);

/* Parse an object - create a new root, and populate. */
cmsgpack *cmsgpack_parse2(const unsigned char *data, size_t len,
                          const unsigned char **endptr) {
  const unsigned char *end = 0;
  cmsgpack *c = cmsgpack_new_item();
  ep = 0;

  if (!c)
    return 0; /* memory fail */

  end = parse_value(c, data, len, 0);

  if (!end) {
    if (!ep)
      ep = data;
    cmsgpack_delete(c);
    return 0;
  } /* parse failure. ep is set. */
  if (endptr)
    *endptr = end;
  return c;
}

/* Default options for cmsgpack_parse */
cmsgpack *cmsgpack_parse(const unsigned char *value, size_t len) {
  return cmsgpack_parse2(value, len, NULL);
}

/* Render a cmsgpack item/entity/structure to text. */
char *cmsgpack_print(cmsgpack *item) {
  return validate_value(item, 0) ? print_value(item, 0, 1) : NULL;
}
char *cmsgpack_print_unformatted(cmsgpack *item) {
  return validate_value(item, 0) ? print_value(item, 0, 0) : NULL;
}
void cmsgpack_encode(cmsgpack *item, FILE *stream) {
  (void)cmsgpack_encode_checked(item, stream);
}

int cmsgpack_encode_checked(const cmsgpack *item, FILE *stream) {
  if (!item || !stream || !validate_value(item, 0))
    return 0;
  encode_value((cmsgpack *)item, stream);
  return ferror(stream) == 0;
}

static int validate_list(const cmsgpack *first, int depth, int is_map) {
  const cmsgpack *slow = first;
  const cmsgpack *fast = first;
  uint64_t count = 0;

  while (fast && fast->next) {
    slow = slow->next;
    fast = fast->next->next;
    if (slow == fast)
      return 0;
  }

  for (const cmsgpack *child = first; child; child = child->next) {
    if (++count > UINT32_MAX)
      return 0;
    if (is_map && (!child->key || !validate_value(child->key, depth + 1)))
      return 0;
    if (!validate_value(child, depth + 1))
      return 0;
  }
  return 1;
}

static int validate_value(const cmsgpack *item, int depth) {
  if (!item || depth > CMSGPACK_NESTING_LIMIT)
    return 0;

  switch (item->type & 255) {
  case CMSGPACK_INT:
  case CMSGPACK_NIL:
  case CMSGPACK_BOOL:
  case CMSGPACK_FLOAT:
    return 1;
  case CMSGPACK_STRING:
    return item->valueuint <= UINT32_MAX &&
           (item->valueuint == 0 || item->valuestring != NULL);
  case CMSGPACK_BINARY:
  case CMSGPACK_EXT:
    return item->valueuint <= UINT32_MAX &&
           (item->valueuint == 0 || item->valuebinary != NULL);
  case CMSGPACK_ARRAY:
    return validate_list(item->child, depth, 0);
  case CMSGPACK_MAP:
    return validate_list(item->child, depth, 1);
  default:
    return 0;
  }
}

/* Parser core - when encountering text, process appropriately. */
static const unsigned char *
parse_value(cmsgpack *item, const unsigned char *value, size_t len, int depth) {
  if (depth > CMSGPACK_NESTING_LIMIT) {
    ep = value;
    return 0;
  }
  if (!value || len == 0)
    return 0; /* Fail on null. */

  if (RANGE(*value, 0x00, 0x7f)) {
    item->type = CMSGPACK_INT;
    item->valueint = (uint8_t)*value;
    return value + 1;
  }
  if (RANGE(*value, 0xe0, 0xff)) {
    item->type = CMSGPACK_INT;
    item->valueint = (int8_t)*value;
    return value + 1;
  }

  if (RANGE(*value, 0x80, 0x8f)) {
    return parse_map(item, value + 1, (uint8_t)*value & 0xf, len - 1, depth);
  }
  if (RANGE(*value, 0x90, 0x9f)) {
    return parse_array(item, value + 1, (uint8_t)*value & 0xf, len - 1, depth);
  }

  if (RANGE(*value, 0xa0, 0xbf)) {
    return parse_string(item, value + 1, (uint8_t)*(value) & 0x1f, len - 1);
  }

  switch (*value) {
  case 0xc0: {
    item->type = CMSGPACK_NIL;
    return value + 1;
  }
  case 0xc2: {
    item->type = CMSGPACK_BOOL;
    item->valueint = 0;
    return value + 1;
  }
  case 0xc3: {
    item->type = CMSGPACK_BOOL;
    item->valueint = 1;
    return value + 1;
  }

  case 0xc4:
    if (len >= 2) {
      return parse_binary(item, value + 2, ((uint8_t)*(value + 1)), len - 2);
    }
    break;
  case 0xc5:
    if (len >= 3) {
      return parse_binary(item, value + 3, read_uint16(value + 1), len - 3);
    }
    break;
  case 0xc6:
    if (len >= 5) {
      return parse_binary(item, value + 5, read_uint32(value + 1), len - 5);
    }
    break;

  case 0xc7:
    if (len >= 3) {
      return parse_extended(item, value + 2, ((uint8_t)*(value + 1)), len - 2);
    }
    break;
  case 0xc8:
    if (len >= 4) {
      return parse_extended(item, value + 3, read_uint16(value + 1), len - 3);
    }
    break;
  case 0xc9:
    if (len >= 6) {
      return parse_extended(item, value + 5, read_uint32(value + 1), len - 5);
    }
    break;

  case 0xca:
    if (len > 4) {
      item->type = CMSGPACK_FLOAT;
      float flt;
      uint32_t swap = read_uint32(value + 1);
      memcpy(&flt, &swap, sizeof(uint32_t));
      item->valuedouble = flt;
      return value + 5;
    }
    break;
  case 0xcb:
    if (len > 8) {
      item->type = CMSGPACK_FLOAT;
      double dbl;
      uint64_t swap = read_uint64(value + 1);
      memcpy(&dbl, &swap, sizeof(uint64_t));
      item->valuedouble = dbl;
      return value + 9;
    }
    break;

  case 0xcc:
    if (len > 1) {
      item->type = CMSGPACK_INT;
      item->valueint = ((uint8_t)*(value + 1));
      return value + 2;
    }
    break;
  case 0xcd:
    if (len > 2) {
      item->type = CMSGPACK_INT;
      item->valueint = read_uint16(value + 1);
      return value + 3;
    }
    break;
  case 0xce:
    if (len > 4) {
      item->type = CMSGPACK_INT;
      item->valueint = read_uint32(value + 1);
      return value + 5;
    }
    break;
  case 0xcf:
    if (len > 8) {
      uint64_t unsigned_value = read_uint64(value + 1);
      item->type = CMSGPACK_INT;
      if (unsigned_value > INT64_MAX) {
        item->valueuint = unsigned_value;
        item->type |= CMSGPACK_UINT;
      } else {
        item->valueint = (int64_t)unsigned_value;
      }
      return value + 9;
    }
    break;

  case 0xd0:
    if (len > 1) {
      item->type = CMSGPACK_INT;
      item->valueint = ((int8_t)*(value + 1));
      return value + 2;
    }
    break;
  case 0xd1:
    if (len > 2) {
      item->type = CMSGPACK_INT;
      item->valueint = read_int16(value + 1);
      return value + 3;
    }
    break;
  case 0xd2:
    if (len > 4) {
      item->type = CMSGPACK_INT;
      item->valueint = read_int32(value + 1);
      return value + 5;
    }
    break;
  case 0xd3:
    if (len > 8) {
      item->type = CMSGPACK_INT;
      item->valueint = read_int64(value + 1);
      return value + 9;
    }
    break;

  case 0xd4:
    if (len > 2) {
      return parse_extended(item, value + 1, 1, len - 1);
    }
    break;
  case 0xd5:
    if (len > 3) {
      return parse_extended(item, value + 1, 2, len - 1);
    }
    break;
  case 0xd6:
    if (len > 5) {
      return parse_extended(item, value + 1, 4, len - 1);
    }
    break;
  case 0xd7:
    if (len > 9) {
      return parse_extended(item, value + 1, 8, len - 1);
    }
    break;
  case 0xd8:
    if (len > 17) {
      return parse_extended(item, value + 1, 16, len - 1);
    }
    break;

  case 0xd9:
    if (len >= 2) {
      return parse_string(item, value + 2, *((uint8_t *)(value + 1)), len - 2);
    }
    break;
  case 0xda:
    if (len >= 3) {
      return parse_string(item, value + 3, read_uint16(value + 1), len - 3);
    }
    break;
  case 0xdb:
    if (len >= 5) {
      return parse_string(item, value + 5, read_uint32(value + 1), len - 5);
    }
    break;

  case 0xdc: {
    if (len < 3)
      break;
    return parse_array(item, value + 3, read_uint16(value + 1), len - 3, depth);
  }
  case 0xdd: {
    if (len < 5)
      break;
    return parse_array(item, value + 5, read_uint32(value + 1), len - 5, depth);
  }
  case 0xde: {
    if (len < 3)
      break;
    return parse_map(item, value + 3, read_uint16(value + 1), len - 3, depth);
  }
  case 0xdf: {
    if (len < 5)
      break;
    return parse_map(item, value + 5, read_uint32(value + 1), len - 5, depth);
  }
  }

  ep = value;
  return 0; /* failure. */
}

/* Render a value to text. */
static char *print_value(cmsgpack *item, int depth, int fmt) {
  char *out = 0;
  if (!item)
    return 0;
  if (depth > CMSGPACK_NESTING_LIMIT)
    return 0;
  switch ((item->type) & 255) {
  case CMSGPACK_NIL:
    out = cmsgpack_strdup("null");
    break;
  case CMSGPACK_BOOL:
    out = (item->valueint > 0) ? cmsgpack_strdup("true")
                               : cmsgpack_strdup("false");
    break;
  case CMSGPACK_INT:
    out = print_number(item);
    break;
  case CMSGPACK_FLOAT:
    out = print_number(item);
    break;
  case CMSGPACK_BINARY:
    out = print_binary(item);
    break;
  case CMSGPACK_STRING:
    out = print_string(item);
    break;
  case CMSGPACK_ARRAY:
    out = print_array(item, depth, fmt);
    break;
  case CMSGPACK_MAP:
    out = print_map(item, depth, fmt);
    break;
  case CMSGPACK_EXT:
    out = print_extended(item);
    break;
  }
  return out;
}

/* Render a value to binary. */
static void encode_value(cmsgpack *item, FILE *stream) {
  if (!item)
    return;
  switch ((item->type) & 255) {
  case CMSGPACK_NIL:
    fwrite("\xc0", 1, 1, stream);
    break;
  case CMSGPACK_BOOL:
    (item->valueint > 0) ? fwrite("\xc3", 1, 1, stream)
                         : fwrite("\xc2", 1, 1, stream);
    break;
  case CMSGPACK_INT:
    encode_number(item, stream);
    break;
  case CMSGPACK_FLOAT:
    encode_number(item, stream);
    break;
  case CMSGPACK_BINARY:
    encode_binary(item, stream);
    break;
  case CMSGPACK_STRING:
    encode_string(item, stream);
    break;
  case CMSGPACK_ARRAY:
    encode_array(item, stream);
    break;
  case CMSGPACK_MAP:
    encode_map(item, stream);
    break;
  case CMSGPACK_EXT:
    encode_extended(item, stream);
    break;
  }
}

/* Render array into binary */
static void encode_array(cmsgpack *item, FILE *stream) {
  size_t num = 0;
  for (cmsgpack *cursor = item->child; cursor; cursor = cursor->next)
    num++;
  if (num < 16) { /* fixarray */
    uint8_t onum = (uint8_t)(0x90u | (uint8_t)num);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
  } else if (num <= UINT16_MAX) { /* array 16 */
    uint16_t onum = uint16_to_be((uint16_t)num);
    fwrite("\xdc", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
  } else { /* array32 */
    uint32_t onum = uint32_to_be((uint32_t)num);
    fwrite("\xdd", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
  }
  cmsgpack *child = item->child;
  while (child) {
    encode_value(child, stream);
    child = child->next;
  }
}

/* Render map into binary */
static void encode_map(cmsgpack *item, FILE *stream) {
  size_t num = 0;
  for (cmsgpack *cursor = item->child; cursor; cursor = cursor->next)
    num++;
  if (num < 16) { /* fixmap */
    uint8_t onum = (uint8_t)(0x80u | (uint8_t)num);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
  } else if (num <= UINT16_MAX) { /* map16 */
    uint16_t onum = uint16_to_be((uint16_t)num);
    fwrite("\xde", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
  } else { /* map32 */
    uint32_t onum = uint32_to_be((uint32_t)num);
    fwrite("\xdf", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
  }
  cmsgpack *child = item->child;
  while (child) {
    encode_value(child->key, stream);
    encode_value(child, stream);
    child = child->next;
  }
}

/* Build an array from input text. */
static const unsigned char *parse_array(cmsgpack *item,
                                        const unsigned char *value,
                                        size_t count, size_t len, int depth) {
  cmsgpack *child;
  size_t num = 0;
  const unsigned char *start = value;

  item->type = CMSGPACK_ARRAY;

  if (count == 0)
    return value; /* empty array. */

  item->child = child = cmsgpack_new_item();
  if (!item->child)
    return 0;                                        /* memory fail */
  value = parse_value(child, value, len, depth + 1); /* get the value. */
  if (!value)
    return 0;
  num++;

  while (num < count) {
    cmsgpack *new_item;
    if (!(new_item = cmsgpack_new_item()))
      return 0; /* memory fail */
    child->next = new_item;
    new_item->prev = child;
    child = new_item;
    value = parse_value(child, value, len - (size_t)(value - start), depth + 1);
    if (!value)
      return 0; /* memory fail */
    num++;
  }

  if (num == count) {
    item->child->prev = child;
    return value; /* end of array */
  }
  ep = value;
  return 0; /* malformed. */
}

/* Render an array to text */
static char *print_array(cmsgpack *item, int depth, int fmt) {
  char **entries;
  char *out = 0, *ptr, *ret;
  size_t len = 5;
  cmsgpack *child = item->child;
  size_t numentries = 0, i = 0;
  int fail = 0;

  /* How many entries in the array? */
  while (child)
    numentries++, child = child->next;
  /* Explicitly handle numentries==0 */
  if (!numentries) {
    out = (char *)cmsgpack_malloc(3);
    if (out)
      strcpy(out, "[]");
    return out;
  }
  /* Allocate an array to hold the values for each */
  if (numentries > SIZE_MAX / sizeof(char *))
    return NULL;
  entries = (char **)cmsgpack_malloc(numentries * sizeof(char *));
  if (!entries)
    return 0;
  memset(entries, 0, numentries * sizeof(char *));
  /* Retrieve all the results: */
  child = item->child;
  while (child && !fail) {
    ret = print_value(child, depth + 1, fmt);
    entries[i++] = ret;
    if (ret) {
      size_t overhead = 2 + (fmt ? 1u : 0u);
      size_t result_length = strlen(ret);
      if (result_length > SIZE_MAX - overhead ||
          result_length + overhead > SIZE_MAX - len)
        fail = 1;
      else
        len += result_length + overhead;
    } else
      fail = 1;
    child = child->next;
  }

  /* If we didn't fail, try to malloc the output string */
  if (!fail)
    out = (char *)cmsgpack_malloc(len);
  /* If that fails, we fail. */
  if (!out)
    fail = 1;

  /* Handle failure. */
  if (fail) {
    for (i = 0; i < numentries; i++)
      if (entries[i])
        cmsgpack_free(entries[i]);
    cmsgpack_free(entries);
    return 0;
  }

  /* Compose the output array. */
  *out = '[';
  ptr = out + 1;
  *ptr = 0;
  for (i = 0; i < numentries; i++) {
    strcpy(ptr, entries[i]);
    ptr += strlen(entries[i]);
    if (i != numentries - 1) {
      *ptr++ = ',';
      if (fmt)
        *ptr++ = ' ';
      *ptr = 0;
    }
    cmsgpack_free(entries[i]);
  }
  cmsgpack_free(entries);
  *ptr++ = ']';
  *ptr++ = 0;
  return out;
}

/* Build an map from the input. */
static const unsigned char *parse_map(cmsgpack *item,
                                      const unsigned char *value, size_t count,
                                      size_t len, int depth) {
  cmsgpack *child, *key;
  size_t num = 0;
  const unsigned char *start = value;

  item->type = CMSGPACK_MAP;

  if (count == 0)
    return value; /* empty array. */

  item->child = child = cmsgpack_new_item();
  if (!child)
    return 0;
  child->key = key = cmsgpack_new_item();
  if (!key)
    return 0;
  value = parse_value(key, value, len, depth + 1);
  if (!value)
    return 0;
  value = parse_value(child, value, len - (size_t)(value - start),
                      depth + 1); /* get the value. */
  if (!value)
    return 0;
  num++;

  while (num < count) {
    cmsgpack *new_item, *new_key;
    if (!(new_item = cmsgpack_new_item()))
      return 0; /* memory fail */
    child->next = new_item;
    new_item->prev = child;
    child = new_item;
    if (!(new_key = cmsgpack_new_item()))
      return 0; /* memory fail */
    child->key = new_key;
    value =
        parse_value(new_key, value, len - (size_t)(value - start), depth + 1);
    if (!value)
      return 0;
    value = parse_value(child, value, len - (size_t)(value - start),
                        depth + 1); /* get the value. */
    if (!value)
      return 0;
    num++;
  }

  if (count == num) {
    item->child->prev = child;
    return value; /* end of array */
  }
  ep = value;
  return 0; /* malformed. */
}

/* Render an map to text. */
static char *print_map(cmsgpack *item, int depth, int fmt) {
  char **entries = 0, **names = 0;
  char *out = 0, *ptr, *ret, *str;
  size_t len = 7, i = 0, j;
  cmsgpack *child = item->child;
  size_t numentries = 0;
  int fail = 0;
  /* Count the number of entries. */
  while (child)
    numentries++, child = child->next;
  /* Explicitly handle empty map case */
  if (!numentries) {
    out = (char *)cmsgpack_malloc((size_t)(fmt ? depth + 4 : 3));
    if (!out)
      return 0;
    ptr = out;
    *ptr++ = '{';
    if (fmt) {
      *ptr++ = '\n';
      for (i = 0; i < (size_t)(depth > 0 ? depth - 1 : 0); i++)
        *ptr++ = '\t';
    }
    *ptr++ = '}';
    *ptr++ = 0;
    return out;
  }
  /* Allocate space for the names and the values */
  if (numentries > SIZE_MAX / sizeof(char *))
    return NULL;
  entries = (char **)cmsgpack_malloc(numentries * sizeof(char *));
  if (!entries)
    return 0;
  names = (char **)cmsgpack_malloc(numentries * sizeof(char *));
  if (!names) {
    cmsgpack_free(entries);
    return 0;
  }
  memset(entries, 0, sizeof(char *) * numentries);
  memset(names, 0, sizeof(char *) * numentries);

  /* Collect all the results into our arrays: */
  child = item->child;
  depth++;
  if (fmt)
    len += (size_t)depth;
  while (child && !fail) {
    if (!child->key || (child->key->type & 255) != CMSGPACK_STRING) {
      fail = 1;
      break;
    }
    names[i] = str = print_value(child->key, depth, fmt);
    entries[i++] = ret = print_value(child, depth, fmt);
    if (str && ret) {
      size_t overhead = 2 + (fmt ? (size_t)(2 + depth) : 0u);
      size_t value_length = strlen(ret);
      size_t name_length = strlen(str);
      if (value_length > SIZE_MAX - name_length ||
          value_length + name_length > SIZE_MAX - overhead ||
          value_length + name_length + overhead > SIZE_MAX - len)
        fail = 1;
      else
        len += value_length + name_length + overhead;
    } else
      fail = 1;
    child = child->next;
  }

  /* Try to allocate the output string */
  if (!fail)
    out = (char *)cmsgpack_malloc(len);
  if (!out)
    fail = 1;

  /* Handle failure */
  if (fail) {
    for (i = 0; i < numentries; i++) {
      if (names[i])
        cmsgpack_free(names[i]);
      if (entries[i])
        cmsgpack_free(entries[i]);
    }
    cmsgpack_free(names);
    cmsgpack_free(entries);
    return 0;
  }

  /* Compose the output: */
  *out = '{';
  ptr = out + 1;
  if (fmt)
    *ptr++ = '\n';
  *ptr = 0;
  for (i = 0; i < numentries; i++) {
    if (fmt)
      for (j = 0; j < (size_t)depth; j++)
        *ptr++ = '\t';
    strcpy(ptr, names[i]);
    ptr += strlen(names[i]);
    *ptr++ = ':';
    if (fmt)
      *ptr++ = '\t';
    strcpy(ptr, entries[i]);
    ptr += strlen(entries[i]);
    if (i != numentries - 1)
      *ptr++ = ',';
    if (fmt)
      *ptr++ = '\n';
    *ptr = 0;
    cmsgpack_free(names[i]);
    cmsgpack_free(entries[i]);
  }

  cmsgpack_free(names);
  cmsgpack_free(entries);
  if (fmt)
    for (i = 0; i < (size_t)(depth > 0 ? depth - 1 : 0); i++)
      *ptr++ = '\t';
  *ptr++ = '}';
  *ptr++ = 0;
  return out;
}

/* Get Array size/item / object item. */
int cmsgpack_get_array_size(cmsgpack *array) {
  cmsgpack *c = array ? array->child : NULL;
  int i = 0;
  while (c && i < INT_MAX)
    i++, c = c->next;
  return i;
}
cmsgpack *cmsgpack_get_array_item(cmsgpack *array, int item) {
  if (!array || item < 0)
    return NULL;
  cmsgpack *c = array->child;
  while (c && item > 0)
    item--, c = c->next;
  return c;
}
static int cmsgpack_keycmp_case(const cmsgpack *key, const char *str) {
  if (str && key && (key->type & 255) == CMSGPACK_STRING && key->valuestring &&
      strlen(str) == key->valueuint) {
    return strcmp(str, key->valuestring);
  }
  return 1;
}

cmsgpack *cmsgpack_get_map_item(cmsgpack *object, const char *string) {
  cmsgpack *c = object ? object->child : NULL;
  while (c && cmsgpack_keycmp(c->key, string))
    c = c->next;
  return c;
}

cmsgpack *cmsgpack_get_map_item_case_sensitive(cmsgpack *object,
                                               const char *string) {
  cmsgpack *c = object ? object->child : NULL;
  while (c && cmsgpack_keycmp_case(c->key, string))
    c = c->next;
  return c;
}

static cmsgpack *list_tail(cmsgpack *first) {
  if (!first)
    return NULL;
  if (first->prev && !first->prev->next)
    return first->prev;

  cmsgpack *tail = first;
  while (tail->next)
    tail = tail->next;
  first->prev = tail;
  return tail;
}

/* Utility for handling references. */
static cmsgpack *create_reference(cmsgpack *item) {
  if (!item)
    return NULL;
  cmsgpack *ref = cmsgpack_new_item();
  if (!ref)
    return 0;
  memcpy(ref, item, sizeof(cmsgpack));
  ref->type |= CMSGPACK_REF;
  ref->next = ref->prev = 0;
  ref->key = NULL;
  return ref;
}

/* Add item to array/object. */
int cmsgpack_add_item_to_array(cmsgpack *array, cmsgpack *item) {
  if (!array || !item || array == item || item->next || item->prev ||
      ((array->type & 255) != CMSGPACK_ARRAY &&
       (array->type & 255) != CMSGPACK_MAP))
    return 0;

  if (!array->child) {
    array->child = item;
    item->prev = item;
  } else {
    cmsgpack *tail = list_tail(array->child);
    tail->next = item;
    item->prev = tail;
    array->child->prev = item;
  }
  return 1;
}
int cmsgpack_add_item_to_map(cmsgpack *object, const char *string,
                             cmsgpack *item) {
  if (!object || object == item || (object->type & 255) != CMSGPACK_MAP ||
      !string || !item || item->next || item->prev)
    return 0;
  cmsgpack *key = cmsgpack_create_string(string);
  if (!key)
    return 0;
  if (item->key)
    cmsgpack_delete(item->key);
  item->key = key;
  return cmsgpack_add_item_to_array(object, item);
}
int cmsgpack_add_item_ref_to_array(cmsgpack *array, cmsgpack *item) {
  cmsgpack *reference = create_reference(item);
  if (!reference)
    return 0;
  if (!cmsgpack_add_item_to_array(array, reference)) {
    cmsgpack_delete(reference);
    return 0;
  }
  return 1;
}
int cmsgpack_add_item_ref_to_map(cmsgpack *object, const char *string,
                                 cmsgpack *item) {
  if (!object || (object->type & 255) != CMSGPACK_MAP || !string || !item)
    return 0;
  cmsgpack *reference = create_reference(item);
  if (!reference)
    return 0;
  cmsgpack *key = cmsgpack_create_string(string);
  if (!key) {
    cmsgpack_delete(reference);
    return 0;
  }
  reference->key = key;
  if (!cmsgpack_add_item_to_array(object, reference)) {
    cmsgpack_delete(reference);
    return 0;
  }
  return 1;
}
int cmsgpack_add_item_reference_to_array(cmsgpack *array, cmsgpack *item) {
  return cmsgpack_add_item_ref_to_array(array, item);
}
int cmsgpack_add_item_reference_to_map(cmsgpack *object, const char *string,
                                       cmsgpack *item) {
  return cmsgpack_add_item_ref_to_map(object, string, item);
}

static cmsgpack *add_created_item_to_map(cmsgpack *map, const char *name,
                                         cmsgpack *item) {
  if (!item)
    return NULL;
  if (!cmsgpack_add_item_to_map(map, name, item)) {
    cmsgpack_delete(item);
    return NULL;
  }
  return item;
}

cmsgpack *cmsgpack_add_nil_to_map(cmsgpack *map, const char *name) {
  return add_created_item_to_map(map, name, cmsgpack_create_nil());
}
cmsgpack *cmsgpack_add_true_to_map(cmsgpack *map, const char *name) {
  return add_created_item_to_map(map, name, cmsgpack_create_true());
}
cmsgpack *cmsgpack_add_false_to_map(cmsgpack *map, const char *name) {
  return add_created_item_to_map(map, name, cmsgpack_create_false());
}
cmsgpack *cmsgpack_add_bool_to_map(cmsgpack *map, const char *name, int value) {
  return add_created_item_to_map(map, name, cmsgpack_create_bool(value));
}
cmsgpack *cmsgpack_add_number_to_map(cmsgpack *map, const char *name,
                                     double value) {
  return add_created_item_to_map(map, name, cmsgpack_create_number(value));
}
cmsgpack *cmsgpack_add_string_to_map(cmsgpack *map, const char *name,
                                     const char *value) {
  return add_created_item_to_map(map, name, cmsgpack_create_string(value));
}

cmsgpack *cmsgpack_detach_item_from_array(cmsgpack *array, int which) {
  if (!array || which < 0)
    return NULL;
  cmsgpack *c = array->child;
  while (c && which > 0)
    c = c->next, which--;
  if (!c)
    return 0;
  if (c == array->child) {
    cmsgpack *tail = c->prev;
    array->child = c->next;
    if (array->child)
      array->child->prev = tail;
  } else {
    c->prev->next = c->next;
    if (c->next)
      c->next->prev = c->prev;
    else
      array->child->prev = c->prev;
  }
  c->prev = c->next = 0;
  return c;
}
void cmsgpack_delete_item_from_array(cmsgpack *array, int which) {
  cmsgpack_delete(cmsgpack_detach_item_from_array(array, which));
}
cmsgpack *cmsgpack_detach_item_from_map(cmsgpack *object, const char *string) {
  if (!object || !string)
    return NULL;
  int i = 0;
  cmsgpack *c = object->child;
  while (c && cmsgpack_keycmp(c->key, string))
    i++, c = c->next;
  if (c)
    return cmsgpack_detach_item_from_array(object, i);
  return 0;
}
void cmsgpack_delete_item_from_map(cmsgpack *object, const char *string) {
  cmsgpack_delete(cmsgpack_detach_item_from_map(object, string));
}

/* Replace array/object items with new ones. */
int cmsgpack_replace_item_in_array(cmsgpack *array, int which,
                                   cmsgpack *newitem) {
  if (!array || !newitem || which < 0 || newitem->next || newitem->prev)
    return 0;
  cmsgpack *c = array->child;
  while (c && which > 0)
    c = c->next, which--;
  if (!c)
    return 0;
  if (c == array->child) {
    cmsgpack *tail = c->prev;
    array->child = newitem;
    newitem->next = c->next;
    if (newitem->next) {
      newitem->next->prev = newitem;
      newitem->prev = tail;
    } else {
      newitem->prev = newitem;
    }
  } else {
    newitem->next = c->next;
    newitem->prev = c->prev;
    c->prev->next = newitem;
    if (newitem->next)
      newitem->next->prev = newitem;
    else
      array->child->prev = newitem;
  }
  c->next = c->prev = 0;
  cmsgpack_delete(c);
  return 1;
}
int cmsgpack_replace_item_in_map(cmsgpack *object, const char *string,
                                 cmsgpack *newitem) {
  if (!object || (object->type & 255) != CMSGPACK_MAP || !string || !newitem ||
      newitem->next || newitem->prev)
    return 0;
  int i = 0;
  cmsgpack *c = object->child;
  while (c && cmsgpack_keycmp(c->key, string))
    i++, c = c->next;
  if (c) {
    cmsgpack *key = cmsgpack_create_string(string);
    if (!key)
      return 0;
    if (newitem->key)
      cmsgpack_delete(newitem->key);
    newitem->key = key;
    return cmsgpack_replace_item_in_array(object, i, newitem);
  }
  return 0;
}

/* Create basic types: */
cmsgpack *cmsgpack_create_nil(void) {
  cmsgpack *item = cmsgpack_new_item();
  if (item)
    item->type = CMSGPACK_NIL;
  return item;
}
cmsgpack *cmsgpack_create_true(void) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_BOOL;
    item->valueint = 1;
  }
  return item;
}
cmsgpack *cmsgpack_create_false(void) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_BOOL;
    item->valueint = 0;
  }
  return item;
}
cmsgpack *cmsgpack_create_bool(int b) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_BOOL;
    item->valueint = (b != 0);
  }
  return item;
}
cmsgpack *cmsgpack_create_int(int64_t num) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_INT;
    item->valueint = num;
  }
  return item;
}
cmsgpack *cmsgpack_create_uint(uint64_t num) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_INT | CMSGPACK_UINT;
    item->valueuint = num;
  }
  return item;
}
cmsgpack *cmsgpack_create_float(double num) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_FLOAT;
    item->valuedouble = num;
  }
  return item;
}
cmsgpack *cmsgpack_create_number(double num) {
  if (isfinite(num) && !(num == 0.0 && signbit(num)) &&
      num >= -9223372036854775808.0 && num < 9223372036854775808.0 &&
      trunc(num) == num)
    return cmsgpack_create_int((int64_t)num);
  return cmsgpack_create_float(num);
}
cmsgpack *cmsgpack_create_string(const char *string) {
  if (!string)
    return NULL;
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_STRING;
    item->valuestring = cmsgpack_strdup(string);
    if (!item->valuestring) {
      cmsgpack_delete(item);
      return NULL;
    }
    item->valueuint = strlen(string);
  }
  return item;
}
cmsgpack *cmsgpack_create_binary(const void *data, size_t len) {
  if (!data && len > 0)
    return NULL;
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_BINARY;
    item->valuebinary = cmsgpack_memdup(data, len);
    if (len > 0 && !item->valuebinary) {
      cmsgpack_delete(item);
      return NULL;
    }
    item->valueuint = len;
  }
  return item;
}
cmsgpack *cmsgpack_create_ext(int8_t type, const void *data, size_t len) {
  if (!data && len > 0)
    return NULL;
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_EXT;
    item->ext_type = type;
    item->valuebinary = cmsgpack_memdup(data, len);
    if (len > 0 && !item->valuebinary) {
      cmsgpack_delete(item);
      return NULL;
    }
    item->valueuint = len;
  }
  return item;
}
cmsgpack *cmsgpack_create_array(void) {
  cmsgpack *item = cmsgpack_new_item();
  if (item)
    item->type = CMSGPACK_ARRAY;
  return item;
}
cmsgpack *cmsgpack_create_map(void) {
  cmsgpack *item = cmsgpack_new_item();
  if (item)
    item->type = CMSGPACK_MAP;
  return item;
}

/* Create Arrays: */
cmsgpack *cmsgpack_create_int_array(const int *numbers, int count) {
  int i;
  if ((!numbers && count > 0) || count < 0)
    return NULL;
  cmsgpack *n = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_number(numbers[i]);
    if (!n) {
      cmsgpack_delete(a);
      return NULL;
    }
    cmsgpack_add_item_to_array(a, n);
  }
  return a;
}
cmsgpack *cmsgpack_create_float_array(const float *numbers, int count) {
  int i;
  if ((!numbers && count > 0) || count < 0)
    return NULL;
  cmsgpack *n = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_number(numbers[i]);
    if (!n) {
      cmsgpack_delete(a);
      return NULL;
    }
    cmsgpack_add_item_to_array(a, n);
  }
  return a;
}
cmsgpack *cmsgpack_create_double_array(const double *numbers, int count) {
  int i;
  if ((!numbers && count > 0) || count < 0)
    return NULL;
  cmsgpack *n = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_number(numbers[i]);
    if (!n) {
      cmsgpack_delete(a);
      return NULL;
    }
    cmsgpack_add_item_to_array(a, n);
  }
  return a;
}
cmsgpack *cmsgpack_create_string_array(const char **strings, int count) {
  int i;
  if ((!strings && count > 0) || count < 0)
    return NULL;
  cmsgpack *n = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_string(strings[i]);
    if (!n) {
      cmsgpack_delete(a);
      return NULL;
    }
    cmsgpack_add_item_to_array(a, n);
  }
  return a;
}

static cmsgpack *cmsgpack_duplicate_internal(cmsgpack *item, int recurse,
                                             int depth) {
  cmsgpack *newitem, *cptr, *nptr = 0, *newchild;
  if (!item || depth > CMSGPACK_NESTING_LIMIT)
    return 0;
  newitem = cmsgpack_new_item();
  if (!newitem)
    return 0;
  newitem->type = item->type & (~CMSGPACK_REF);
  newitem->ext_type = item->ext_type;
  newitem->valueint = item->valueint;
  newitem->valueuint = item->valueuint;
  newitem->valuedouble = item->valuedouble;

  switch (item->type & 255) {
  case CMSGPACK_STRING:
    if (item->valueuint == UINT64_MAX || item->valueuint > SIZE_MAX - 1)
      goto fail;
    newitem->valuestring = cmsgpack_malloc((size_t)item->valueuint + 1);
    if (!newitem->valuestring)
      goto fail;
    if (item->valueuint > 0)
      memcpy(newitem->valuestring, item->valuestring, (size_t)item->valueuint);
    newitem->valuestring[item->valueuint] = '\0';
    break;
  case CMSGPACK_BINARY:
  case CMSGPACK_EXT:
    if (item->valueuint > SIZE_MAX)
      goto fail;
    if (item->valueuint > 0) {
      newitem->valuebinary =
          cmsgpack_memdup(item->valuebinary, (size_t)item->valueuint);
      if (!newitem->valuebinary)
        goto fail;
    }
    break;
  default:
    break;
  }
  if (item->key) {
    newitem->key = cmsgpack_duplicate_internal(item->key, 0, depth + 1);
    if (!newitem->key) {
      cmsgpack_delete(newitem);
      return 0;
    }
  }
  if (!recurse)
    return newitem;
  cptr = item->child;
  while (cptr) {
    newchild = cmsgpack_duplicate_internal(cptr, 1, depth + 1);
    if (!newchild) {
      cmsgpack_delete(newitem);
      return 0;
    }
    if (nptr) {
      nptr->next = newchild;
      newchild->prev = nptr;
      nptr = newchild;
    } else {
      newitem->child = newchild;
      nptr = newchild;
    }
    cptr = cptr->next;
  }
  if (newitem->child)
    newitem->child->prev = nptr;
  return newitem;

fail:
  cmsgpack_delete(newitem);
  return NULL;
}

cmsgpack *cmsgpack_duplicate(cmsgpack *item, int recurse) {
  return cmsgpack_duplicate_internal(item, recurse, 0);
}
