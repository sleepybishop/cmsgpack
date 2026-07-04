#include <ctype.h>
#include <endian.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmsgpack.h"

#define RANGE(a, b, c) (a >= b && a <= c)

#define CMSGPACK_NESTING_LIMIT 1000

static inline uint16_t read_uint16(const unsigned char *ptr) {
  uint16_t val;
  memcpy(&val, ptr, sizeof(uint16_t));
  return be16toh(val);
}

static inline uint32_t read_uint32(const unsigned char *ptr) {
  uint32_t val;
  memcpy(&val, ptr, sizeof(uint32_t));
  return be32toh(val);
}

static inline uint64_t read_uint64(const unsigned char *ptr) {
  uint64_t val;
  memcpy(&val, ptr, sizeof(uint64_t));
  return be64toh(val);
}

static inline int16_t read_int16(const unsigned char *ptr) {
  int16_t val;
  memcpy(&val, ptr, sizeof(int16_t));
  return (int16_t)be16toh((uint16_t)val);
}

static inline int32_t read_int32(const unsigned char *ptr) {
  int32_t val;
  memcpy(&val, ptr, sizeof(int32_t));
  return (int32_t)be32toh((uint32_t)val);
}

static inline int64_t read_int64(const unsigned char *ptr) {
  int64_t val;
  memcpy(&val, ptr, sizeof(int64_t));
  return (int64_t)be64toh((uint64_t)val);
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

static const unsigned char *ep;

const unsigned char *cmsgpack_get_error_ptr(void) { return ep; }

static int cmsgpack_strcasecmp(const char *s1, const char *s2) {
  if (!s1)
    return (s1 == s2) ? 0 : 1;
  if (!s2)
    return 1;
  for (; tolower(*s1) == tolower(*s2); ++s1, ++s2)
    if (*s1 == 0)
      return 0;
  return tolower(*(const char *)s1) - tolower(*(const char *)s2);
}

static int cmsgpack_keycmp(const cmsgpack *key, const char *str) {
  if (str && key && key->type == CMSGPACK_STRING) {
    return cmsgpack_strcasecmp(str, key->valuestring);
  }
  return 1;
}

static void *(*cmsgpack_malloc)(size_t sz) = malloc;
static void (*cmsgpack_free)(void *ptr) = free;

static char *cmsgpack_strdup(const char *str) {
  size_t len;
  char *copy;

  len = strlen(str) + 1;
  if (!(copy = (char *)cmsgpack_malloc(len)))
    return 0;
  memcpy(copy, str, len);
  return copy;
}

static unsigned char *cmsgpack_memdup(const void *data, size_t len) {
  void *copy;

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
  cmsgpack_arena_block_t *block = arena->first_block;
  while (block) {
    cmsgpack_arena_block_t *next = block->next;
    free(block);
    block = next;
  }
  free(arena);
}

static void *cmsgpack_arena_alloc(cmsgpack_arena_t *arena, size_t size) {
  size_t aligned_size = (size + 7) & ~7;
  cmsgpack_arena_block_t *block = arena->current_block;

  if (block->offset + aligned_size > block->capacity) {
    /* Allocate new block */
    size_t next_capacity = arena->default_block_capacity;
    if (aligned_size > next_capacity) {
      next_capacity = aligned_size;
    }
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

static void *arena_malloc(size_t size) {
  if (current_arena) {
    return cmsgpack_arena_alloc(current_arena, size);
  }
  return malloc(size);
}

static void arena_free(void *ptr) {
  if (!current_arena) {
    free(ptr);
  }
}

void cmsgpack_use_arena(cmsgpack_arena_t *arena) {
  current_arena = arena;
  if (arena) {
    cmsgpack_hooks hooks = {.malloc_fn = arena_malloc, .free_fn = arena_free};
    cmsgpack_init_hooks(&hooks);
  } else {
    cmsgpack_init_hooks(NULL);
  }
}

void cmsgpack_init_hooks(cmsgpack_hooks *hooks) {
  if (!hooks) { /* Reset hooks */
    cmsgpack_malloc = malloc;
    cmsgpack_free = free;
    return;
  }

  cmsgpack_malloc = (hooks->malloc_fn) ? hooks->malloc_fn : malloc;
  cmsgpack_free = (hooks->free_fn) ? hooks->free_fn : free;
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
    if (!(c->type & CMSGPACK_REF) && c->key)
      cmsgpack_delete(c->key);
    if (!(c->type & CMSGPACK_REF) && c->child)
      cmsgpack_delete(c->child);
    if (!(c->type & CMSGPACK_REF) && c->valuestring)
      cmsgpack_free(c->valuestring);
    cmsgpack_free(c);
    c = next;
  }
}

/* Render the number nicely from the given item into a string. */
static char *print_number(cmsgpack *item) {
  char *str;
  double d;

  d = item->type == CMSGPACK_INT ? item->valueint * 1.0 : item->valuedouble;

  if (fabs(((double)item->valueint) - d) <= DBL_EPSILON && d <= INT_MAX &&
      d >= INT_MIN) {
    str = (char *)cmsgpack_malloc(
        21); /* 2^64+1 can be represented in 21 chars. */
    if (str)
      sprintf(str, "%d", (int)item->valueint);
  } else {
    str = (char *)cmsgpack_malloc(64); /* This is a nice tradeoff. */
    if (str) {
      if (fabs(floor(d) - d) <= DBL_EPSILON && fabs(d) < 1.0e60)
        sprintf(str, "%.0f", d);
      else if (fabs(d) < 1.0e-6 || fabs(d) > 1.0e9)
        sprintf(str, "%e", d);
      else
        sprintf(str, "%f", d);
    }
  }
  return str;
}

/* Render blob into printable output */
static char *print_binary(cmsgpack *item) {
  char *str = (char *)cmsgpack_malloc(64);
  if (str) {
    sprintf(str, "\"bin_%lld\"", (long long)item->valueint);
  }
  return str;
}

/* Render extended data into printable output */
static char *print_extended(cmsgpack *item) {
  char *str = (char *)cmsgpack_malloc(64);
  if (str) {
    sprintf(str, "\"ext%03d_%lld\"", item->ext_type, (long long)item->valueint);
  }
  return str;
}

/* Render number into binary */
static void encode_number(cmsgpack *item, FILE *stream) {
  if (item->type == CMSGPACK_INT) {
    int64_t val = item->valueint;
    if (val >= 0) {
      if (val <= 127) { // positive fixint
        uint8_t onum = (uint8_t)val;
        fwrite(&onum, 1, 1, stream);
      } else if (val <= UINT8_MAX) { // uint 8
        uint8_t onum = (uint8_t)val;
        fwrite("\xcc", 1, 1, stream);
        fwrite(&onum, 1, 1, stream);
      } else if (val <= UINT16_MAX) { // uint 16
        uint16_t onum = htobe16((uint16_t)val);
        fwrite("\xcd", 1, 1, stream);
        fwrite(&onum, sizeof(uint16_t), 1, stream);
      } else if (val <= UINT32_MAX) { // uint 32
        uint32_t onum = htobe32((uint32_t)val);
        fwrite("\xce", 1, 1, stream);
        fwrite(&onum, sizeof(uint32_t), 1, stream);
      } else { // uint 64
        uint64_t onum = htobe64((uint64_t)val);
        fwrite("\xcf", 1, 1, stream);
        fwrite(&onum, sizeof(uint64_t), 1, stream);
      }
    } else {
      if (val >= -32) { // negative fixint
        int8_t onum = (int8_t)(0xe0 | (val & 0x1f));
        fwrite(&onum, 1, 1, stream);
      } else if (val >= INT8_MIN) { // int 8
        int8_t onum = (int8_t)val;
        fwrite("\xd0", 1, 1, stream);
        fwrite(&onum, 1, 1, stream);
      } else if (val >= INT16_MIN) { // int 16
        int16_t onum = (int16_t)htobe16((uint16_t)val);
        fwrite("\xd1", 1, 1, stream);
        fwrite(&onum, sizeof(int16_t), 1, stream);
      } else if (val >= INT32_MIN) { // int 32
        int32_t onum = (int32_t)htobe32((uint32_t)val);
        fwrite("\xd2", 1, 1, stream);
        fwrite(&onum, sizeof(int32_t), 1, stream);
      } else { // int 64
        int64_t onum = (int64_t)htobe64((uint64_t)val);
        fwrite("\xd3", 1, 1, stream);
        fwrite(&onum, sizeof(int64_t), 1, stream);
      }
    }
  } else if (item->type == CMSGPACK_FLOAT) {
    float fval = (float)item->valuedouble;
    if ((double)fval ==
        item->valuedouble) { // float32 (lossless representation possible)
      uint32_t onum;
      memcpy(&onum, &fval, sizeof(uint32_t));
      onum = htobe32(onum);
      fwrite("\xca", sizeof(uint8_t), 1, stream);
      fwrite(&onum, sizeof(uint32_t), 1, stream);
    } else { // float64
      double num = item->valuedouble;
      uint64_t onum;
      memcpy(&onum, &num, sizeof(uint64_t));
      onum = htobe64(onum);
      fwrite("\xcb", sizeof(uint8_t), 1, stream);
      fwrite(&onum, sizeof(uint64_t), 1, stream);
    }
  }
}

/* Render blob into binary */
static void encode_binary(cmsgpack *item, FILE *stream) {
  size_t num = item->valueuint;
  if (num <= UINT8_MAX) { // bin8
    uint8_t onum = num;
    fwrite("\xc4", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    fwrite(item->valuebinary, num, 1, stream);
  } else if (num <= UINT16_MAX) { // bin16
    uint16_t onum = htobe16((uint16_t)num);
    fwrite("\xc5", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
    fwrite(item->valuebinary, num, 1, stream);
  } else { // bin32
    uint32_t onum = htobe32((uint32_t)num);
    fwrite("\xc6", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
    fwrite(item->valuebinary, num, 1, stream);
  }
}

static void encode_extended(cmsgpack *item, FILE *stream) {
  size_t num = item->valueuint;
  if (num <= 16 && __builtin_popcount(num) == 1) { // fixext[1,2,4,8,16]
    uint8_t onum = 0xd4 + __builtin_ctz(num);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    fwrite(item->valuebinary, num, 1, stream);
  } else if (num <= UINT8_MAX) { // ext8
    uint8_t onum = num;
    fwrite("\xc7", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    fwrite(item->valuebinary, num, 1, stream);
  } else if (num <= UINT16_MAX) { // ext16
    uint16_t onum = htobe16((uint16_t)num);
    fwrite("\xc8", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    fwrite(item->valuebinary, num, 1, stream);
  } else { // ext32
    uint32_t onum = htobe32((uint32_t)num);
    fwrite("\xc9", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
    fwrite(&item->ext_type, sizeof(uint8_t), 1, stream);
    fwrite(item->valuebinary, num, 1, stream);
  }
}

/* Render string into binary */
static void encode_string(cmsgpack *item, FILE *stream) {
  size_t num = strlen(item->valuestring);
  if (num < 32) { // fixstr
    uint8_t onum = 0xa0 | num;
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    fwrite(item->valuestring, num, 1, stream);
  } else if (num <= UINT8_MAX) { // str8
    uint8_t onum = num;
    fwrite("\xd9", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint8_t), 1, stream);
    fwrite(item->valuestring, num, 1, stream);
  } else if (num <= UINT16_MAX) { // str16
    uint16_t onum = htobe16((uint16_t)num);
    fwrite("\xda", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
    fwrite(item->valuestring, num, 1, stream);
  } else { // str32
    uint32_t onum = htobe32((uint32_t)num);
    fwrite("\xdb", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint32_t), 1, stream);
    fwrite(item->valuestring, num, 1, stream);
  }
}

/* Parse the input text into an unescaped cstring, and populate item. */
static const unsigned char *parse_string(cmsgpack *item,
                                         const unsigned char *str, size_t count,
                                         size_t len) {
  char *out = NULL;

  if (len < count)
    return 0;
  out = (char *)cmsgpack_malloc(
      count + 1); /* This is how long we need for the string. */
  if (!out)
    return 0;
  memset(out, 0, count + 1);

  item->type = CMSGPACK_STRING;
  strncpy(out, (const char *)str, count);
  item->valuestring = out;
  item->valueint = count;

  return str + count;
}

/* Parse the input text into a binary blob, and populate item. */
static const unsigned char *parse_binary(cmsgpack *item,
                                         const unsigned char *str, size_t count,
                                         size_t len) {
  unsigned char *out = NULL;

  if (len < count)
    return 0;
  out = (unsigned char *)cmsgpack_malloc(
      count); /* This is how long we need for the blob. */
  if (!out)
    return 0;

  item->type = CMSGPACK_BINARY;
  memcpy(out, str, count);
  item->valuebinary = out;
  item->valueint = count;

  return str + count;
}

/* Parse the input text into extended data, and populate item. NOT IMPLEMENTED
 */
static const unsigned char *parse_extended(cmsgpack *item,
                                           const unsigned char *str,
                                           size_t count, size_t len) {
  unsigned char *out = NULL;

  if (len < count + 1)
    return 0;
  out = (unsigned char *)cmsgpack_malloc(
      count); /* This is how long we need for the blob. */
  if (!out)
    return 0;

  item->type = CMSGPACK_EXT;
  item->ext_type = (uint8_t)*str;
  str++;
  memcpy(out, str, count);
  item->valuebinary = out;
  item->valueint = count;

  return str + count;
}

/* Render the cstring provided to an escaped version that can be printed. */
static char *print_string_ptr(const char *str) {
  const char *ptr;
  char *ptr2, *out;
  size_t len = 0;
  unsigned char token;

  if (!str)
    return cmsgpack_strdup("");
  ptr = str;
  while ((token = *ptr)) {
    if (len >= SIZE_MAX - 10) {
      return 0; /* overflow protection */
    }
    len++;
    if (strchr("\"\\\b\f\n\r\t", token))
      len++;
    else if (token < 32)
      len += 5;
    ptr++;
  }

  if (len > SIZE_MAX - 3) {
    return 0;
  }
  out = (char *)cmsgpack_malloc(len + 3);
  if (!out)
    return 0;

  ptr2 = out;
  ptr = str;
  *ptr2++ = '\"';
  while (*ptr) {
    if ((unsigned char)*ptr > 31 && *ptr != '\"' && *ptr != '\\')
      *ptr2++ = *ptr++;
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
        sprintf(ptr2, "u%04x", token);
        ptr2 += 5;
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
  return print_string_ptr(item->valuestring);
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
char *cmsgpack_print(cmsgpack *item) { return print_value(item, 0, 1); }
char *cmsgpack_print_unformatted(cmsgpack *item) {
  return print_value(item, 0, 0);
}
void cmsgpack_encode(cmsgpack *item, FILE *stream) {
  encode_value(item, stream);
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
    if (len > 2) {
      return parse_binary(item, value + 2, ((uint8_t)*(value + 1)), len - 2);
    }
    break;
  case 0xc5:
    if (len > 3) {
      return parse_binary(item, value + 3, read_uint16(value + 1), len - 3);
    }
    break;
  case 0xc6:
    if (len > 5) {
      return parse_binary(item, value + 5, read_uint32(value + 1), len - 5);
    }
    break;

  case 0xc7:
    if (len > 3) {
      return parse_extended(item, value + 2, ((uint8_t)*(value + 1)), len - 2);
    }
    break;
  case 0xc8:
    if (len > 4) {
      return parse_extended(item, value + 3, read_uint16(value + 1), len - 3);
    }
    break;
  case 0xc9:
    if (len > 6) {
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
      item->valueuint = ((uint8_t)*(value + 1));
      return value + 2;
    }
    break;
  case 0xcd:
    if (len > 2) {
      item->type = CMSGPACK_INT;
      item->valueuint = read_uint16(value + 1);
      return value + 3;
    }
    break;
  case 0xce:
    if (len > 4) {
      item->type = CMSGPACK_INT;
      item->valueuint = read_uint32(value + 1);
      return value + 5;
    }
    break;
  case 0xcf:
    if (len > 8) {
      item->type = CMSGPACK_INT;
      item->valueuint = read_uint64(value + 1);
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
    if (len > 2) {
      return parse_string(item, value + 2, *((uint8_t *)(value + 1)), len - 2);
    }
    break;
  case 0xda:
    if (len > 3) {
      return parse_string(item, value + 3, read_uint16(value + 1), len - 3);
    }
    break;
  case 0xdb:
    if (len > 5) {
      return parse_string(item, value + 5, read_uint32(value + 1), len - 5);
    }
    break;

  case 0xdc: {
    return parse_array(item, value + 3, read_uint16(value + 1), len - 3, depth);
  }
  case 0xdd: {
    return parse_array(item, value + 5, read_uint32(value + 1), len - 5, depth);
  }
  case 0xde: {
    return parse_map(item, value + 3, read_uint16(value + 1), len - 3, depth);
  }
  case 0xdf: {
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
  size_t num = cmsgpack_get_array_size(item);
  if (num < 16) { // fixarray
    uint8_t onum = 0x90 | num;
    fwrite(&onum, sizeof(uint8_t), 1, stream);
  } else if (num <= UINT16_MAX) { // array 16
    uint16_t onum = htobe16((uint16_t)num);
    fwrite("\xdc", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
  } else { // array32
    uint32_t onum = htobe32((uint32_t)num);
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
  size_t num = cmsgpack_get_array_size(item);
  if (num < 16) { // fixmap
    uint8_t onum = 0x80 | num;
    fwrite(&onum, sizeof(uint8_t), 1, stream);
  } else if (num <= UINT16_MAX) { // map16
    uint16_t onum = htobe16((uint16_t)num);
    fwrite("\xde", sizeof(uint8_t), 1, stream);
    fwrite(&onum, sizeof(uint16_t), 1, stream);
  } else { // map32
    uint32_t onum = htobe32((uint32_t)num);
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
    value = parse_value(child, value, len - (value - start), depth + 1);
    if (!value)
      return 0; /* memory fail */
    num++;
  }

  if (num == count)
    return value; /* end of array */
  ep = value;
  return 0; /* malformed. */
}

/* Render an array to text */
static char *print_array(cmsgpack *item, int depth, int fmt) {
  char **entries;
  char *out = 0, *ptr, *ret;
  int len = 5;
  cmsgpack *child = item->child;
  int numentries = 0, i = 0, fail = 0;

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
  entries = (char **)cmsgpack_malloc(numentries * sizeof(char *));
  if (!entries)
    return 0;
  memset(entries, 0, numentries * sizeof(char *));
  /* Retrieve all the results: */
  child = item->child;
  while (child && !fail) {
    ret = print_value(child, depth + 1, fmt);
    entries[i++] = ret;
    if (ret)
      len += strlen(ret) + 2 + (fmt ? 1 : 0);
    else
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
  item->child->key = key = cmsgpack_new_item();
  if (!item->child || !item->child->key)
    return 0;
  value = parse_value(key, value, len, depth + 1);
  if (!value)
    return 0;
  value = parse_value(child, value, len - (value - start),
                      depth + 1); /* get the value. */
  if (!value)
    return 0;
  num++;

  while (num < count) {
    cmsgpack *new_item, *new_key;
    if (!(new_item = cmsgpack_new_item()))
      return 0; /* memory fail */
    if (!(new_key = cmsgpack_new_item()))
      return 0; /* memory fail */
    child->next = new_item;
    new_item->prev = child;
    child = new_item;
    value = parse_value(new_key, value, len - (value - start), depth + 1);
    if (!value)
      return 0;
    value = parse_value(child, value, len - (value - start),
                        depth + 1); /* get the value. */
    child->key = new_key;
    if (!value)
      return 0;
    num++;
  }

  if (count == num)
    return value; /* end of array */
  ep = value;
  return 0; /* malformed. */
}

/* Render an map to text. */
static char *print_map(cmsgpack *item, int depth, int fmt) {
  char **entries = 0, **names = 0;
  char *out = 0, *ptr, *ret, *str;
  int len = 7, i = 0, j;
  cmsgpack *child = item->child;
  int numentries = 0, fail = 0;
  /* Count the number of entries. */
  while (child)
    numentries++, child = child->next;
  /* Explicitly handle empty map case */
  if (!numentries) {
    out = (char *)cmsgpack_malloc(fmt ? depth + 4 : 3);
    if (!out)
      return 0;
    ptr = out;
    *ptr++ = '{';
    if (fmt) {
      *ptr++ = '\n';
      for (i = 0; i < depth - 1; i++)
        *ptr++ = '\t';
    }
    *ptr++ = '}';
    *ptr++ = 0;
    return out;
  }
  /* Allocate space for the names and the values */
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
    len += depth;
  while (child) {
    names[i] = str = print_value(child->key, depth, fmt);
    entries[i++] = ret = print_value(child, depth, fmt);
    if (str && ret)
      len += strlen(ret) + strlen(str) + 2 + (fmt ? 2 + depth : 0);
    else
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
      for (j = 0; j < depth; j++)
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
    for (i = 0; i < depth - 1; i++)
      *ptr++ = '\t';
  *ptr++ = '}';
  *ptr++ = 0;
  return out;
}

/* Get Array size/item / object item. */
int cmsgpack_get_array_size(cmsgpack *array) {
  cmsgpack *c = array->child;
  int i = 0;
  while (c)
    i++, c = c->next;
  return i;
}
cmsgpack *cmsgpack_get_array_item(cmsgpack *array, int item) {
  cmsgpack *c = array->child;
  while (c && item > 0)
    item--, c = c->next;
  return c;
}
static int cmsgpack_keycmp_case(const cmsgpack *key, const char *str) {
  if (str && key && key->type == CMSGPACK_STRING) {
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

/* Utility for array list handling. */
static void suffix_object(cmsgpack *prev, cmsgpack *item) {
  prev->next = item;
  item->prev = prev;
}
/* Utility for handling references. */
static cmsgpack *create_reference(cmsgpack *item) {
  cmsgpack *ref = cmsgpack_new_item();
  if (!ref)
    return 0;
  memcpy(ref, item, sizeof(cmsgpack));
  ref->type |= CMSGPACK_REF;
  ref->next = ref->prev = 0;
  return ref;
}

/* Add item to array/object. */
void cmsgpack_add_item_to_array(cmsgpack *array, cmsgpack *item) {
  cmsgpack *c = array->child;
  if (!item)
    return;
  if (!c) {
    array->child = item;
  } else {
    while (c && c->next)
      c = c->next;
    suffix_object(c, item);
  }
}
void cmsgpack_add_item_to_map(cmsgpack *object, const char *string,
                              cmsgpack *item) {
  if (!item)
    return;
  if (item->key)
    cmsgpack_delete(item->key);
  item->key = cmsgpack_create_string(string);
  cmsgpack_add_item_to_array(object, item);
}
void cmsgpack_add_item_reference_to_array(cmsgpack *array, cmsgpack *item) {
  cmsgpack_add_item_to_array(array, create_reference(item));
}
void cmsgpack_add_item_reference_to_map(cmsgpack *object, const char *string,
                                        cmsgpack *item) {
  cmsgpack_add_item_to_map(object, string, create_reference(item));
}

cmsgpack *cmsgpack_detach_item_from_array(cmsgpack *array, int which) {
  cmsgpack *c = array->child;
  while (c && which > 0)
    c = c->next, which--;
  if (!c)
    return 0;
  if (c->prev)
    c->prev->next = c->next;
  if (c->next)
    c->next->prev = c->prev;
  if (c == array->child)
    array->child = c->next;
  c->prev = c->next = 0;
  return c;
}
void cmsgpack_delete_item_from_array(cmsgpack *array, int which) {
  cmsgpack_delete(cmsgpack_detach_item_from_array(array, which));
}
cmsgpack *cmsgpack_detach_item_from_map(cmsgpack *object, const char *string) {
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
void cmsgpack_replace_item_in_array(cmsgpack *array, int which,
                                    cmsgpack *newitem) {
  cmsgpack *c = array->child;
  while (c && which > 0)
    c = c->next, which--;
  if (!c)
    return;
  newitem->next = c->next;
  newitem->prev = c->prev;
  if (newitem->next)
    newitem->next->prev = newitem;
  if (c == array->child)
    array->child = newitem;
  else
    newitem->prev->next = newitem;
  c->next = c->prev = 0;
  cmsgpack_delete(c);
}
void cmsgpack_replace_item_in_map(cmsgpack *object, const char *string,
                                  cmsgpack *newitem) {
  int i = 0;
  cmsgpack *c = object->child;
  while (c && cmsgpack_keycmp(c->key, string))
    i++, c = c->next;
  if (c) {
    newitem->key = cmsgpack_create_string(string);
    cmsgpack_replace_item_in_array(object, i, newitem);
  }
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
  if (item)
    item->type = CMSGPACK_BOOL;
  item->valueint = 1;
  return item;
}
cmsgpack *cmsgpack_create_false(void) {
  cmsgpack *item = cmsgpack_new_item();
  if (item)
    item->type = CMSGPACK_BOOL;
  item->valueint = 0;
  return item;
}
cmsgpack *cmsgpack_create_bool(int b) {
  cmsgpack *item = cmsgpack_new_item();
  if (item)
    item->type = CMSGPACK_BOOL;
  item->valueint = (b > 0);
  return item;
}
cmsgpack *cmsgpack_create_number(double num) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    if (num == (double)(int64_t)num) {
      item->type = CMSGPACK_INT;
      item->valueint = (int64_t)num;
    } else {
      item->type = CMSGPACK_FLOAT;
      item->valuedouble = num;
    }
  }
  return item;
}
cmsgpack *cmsgpack_create_string(const char *string) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_STRING;
    item->valuestring = cmsgpack_strdup(string);
  }
  return item;
}
cmsgpack *cmsgpack_create_binary(const void *data, size_t len) {
  cmsgpack *item = cmsgpack_new_item();
  if (item) {
    item->type = CMSGPACK_BINARY;
    item->valuebinary = cmsgpack_memdup(data, len);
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
  cmsgpack *n = 0, *p = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_number(numbers[i]);
    if (!i)
      a->child = n;
    else
      suffix_object(p, n);
    p = n;
  }
  return a;
}
cmsgpack *cmsgpack_create_float_array(const float *numbers, int count) {
  int i;
  cmsgpack *n = 0, *p = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_number(numbers[i]);
    if (!i)
      a->child = n;
    else
      suffix_object(p, n);
    p = n;
  }
  return a;
}
cmsgpack *cmsgpack_create_double_array(const double *numbers, int count) {
  int i;
  cmsgpack *n = 0, *p = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_number(numbers[i]);
    if (!i)
      a->child = n;
    else
      suffix_object(p, n);
    p = n;
  }
  return a;
}
cmsgpack *cmsgpack_create_string_array(const char **strings, int count) {
  int i;
  cmsgpack *n = 0, *p = 0, *a = cmsgpack_create_array();
  for (i = 0; a && i < count; i++) {
    n = cmsgpack_create_string(strings[i]);
    if (!i)
      a->child = n;
    else
      suffix_object(p, n);
    p = n;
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
  newitem->valueint = item->valueint;
  newitem->valuedouble = item->valuedouble;
  if (item->valuestring) {
    newitem->valuestring = cmsgpack_strdup(item->valuestring);
    if (!newitem->valuestring) {
      cmsgpack_delete(newitem);
      return 0;
    }
  }
  if (item->valuebinary) {
    newitem->valuebinary = cmsgpack_memdup(item->valuebinary, item->valueint);
    if (!newitem->valuebinary) {
      cmsgpack_delete(newitem);
      return 0;
    }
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
  return newitem;
}

cmsgpack *cmsgpack_duplicate(cmsgpack *item, int recurse) {
  return cmsgpack_duplicate_internal(item, recurse, 0);
}
