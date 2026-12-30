#ifndef CMSGPACK_H
#define CMSGPACK_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Types: */
#define CMSGPACK_INT 0
#define CMSGPACK_NIL 1
#define CMSGPACK_BOOL 2
#define CMSGPACK_FLOAT 3
#define CMSGPACK_STRING 4
#define CMSGPACK_BINARY 5
#define CMSGPACK_ARRAY 6
#define CMSGPACK_MAP 7
#define CMSGPACK_EXT 8

#define CMSGPACK_REF 256
/* Integer payload is stored in valueuint rather than valueint. */
#define CMSGPACK_UINT 512

typedef struct cmsgpack_arena cmsgpack_arena_t;

/* node structure: */
typedef struct cmsgpack {
  struct cmsgpack *next,
      *prev; /* next/prev allow you to walk array/map chains. Alternatively, use
                get_array_size/get_array_item/get_map_item */
  struct cmsgpack
      *child; /* An array or map item will have a child pointer pointing to a
                 chain of the items in the array/map. */
  struct cmsgpack *key; /* The item's key when this item belongs to a map. */

  int type; /* Base type plus flags such as CMSGPACK_REF/CMSGPACK_UINT. */
  int8_t ext_type; /* Extension type when type==CMSGPACK_EXT. */

  char *valuestring; /* UTF-8 bytes plus a convenience trailing NUL. */
  void *valuebinary; /* Binary or extension payload. */

  int64_t valueint;
  uint64_t valueuint; /* Unsigned integer, or string/binary/ext byte length. */
  double valuedouble; /* The item's number, if type==CMSGPACK_FLOAT */
} cmsgpack;

typedef struct cmsgpack_hooks {
  void *(*malloc_fn)(size_t sz);
  void (*free_fn)(void *ptr);
} cmsgpack_hooks;

/* hooks for custom allocators */
extern void cmsgpack_init_hooks(cmsgpack_hooks *hooks);
/* Release memory returned by cmsgpack_print or other allocator-backed APIs. */
extern void cmsgpack_free(void *ptr);

/* Arena Allocator API */
extern cmsgpack_arena_t *cmsgpack_arena_create(size_t default_block_capacity);
extern void cmsgpack_arena_destroy(cmsgpack_arena_t *arena);
/* Selects the arena used by subsequent allocations in the calling thread.
 * Objects allocated from an arena become invalid when that arena is destroyed.
 * cmsgpack_delete may be called before destruction, but individual arena
 * allocations are reclaimed only by cmsgpack_arena_destroy. */
extern void cmsgpack_use_arena(cmsgpack_arena_t *arena);

/* Supply a block of msgpack, and this returns a cmsgpack object you can
 * interrogate. Call cmsgpack_delete when finished. */
extern cmsgpack *cmsgpack_parse(const unsigned char *value, size_t len);
/* Render a cmsgpack entity to text for transfer/storage. Release the result
 * with cmsgpack_free when finished. */
extern char *cmsgpack_print(cmsgpack *item);
extern char *cmsgpack_print_unformatted(cmsgpack *item);
extern const unsigned char *cmsgpack_get_error_ptr(void);
/* Encode an entity to a stream. This compatibility entry point ignores write
 * failures; new code should use cmsgpack_encode_checked. */
extern void cmsgpack_encode(cmsgpack *item, FILE *stream);
/* Checked encoder variant. Returns non-zero only when the complete value was
 * written successfully. */
extern int cmsgpack_encode_checked(const cmsgpack *item, FILE *stream);
/* compute encoded byte length of item, or 0 if invalid or overflowing */
extern size_t cmsgpack_encode_size(const cmsgpack *item);
/* encode item directly into dst; returns bytes written, or 0 on invalid item or
 * insufficient capacity (dst may be partially written on failure) */
extern size_t cmsgpack_encode_buffer(const cmsgpack *item, unsigned char *dst,
                                     size_t cap);

/* Delete a cmsgpack entity and all subentities. */
extern void cmsgpack_delete(cmsgpack *c);

/* Returns the number of items in an array (or map). */
extern int cmsgpack_get_array_size(cmsgpack *array);
/* Retrieve item number "item" from array "array". Returns NULL if unsuccessful.
 */
extern cmsgpack *cmsgpack_get_array_item(cmsgpack *array, int item);
/* Get item "string" from map. Case insensitive. */
extern cmsgpack *cmsgpack_get_map_item(cmsgpack *map, const char *string);
/* Get item "string" from map. Case sensitive. */
extern cmsgpack *cmsgpack_get_map_item_case_sensitive(cmsgpack *map,
                                                      const char *string);

/* These calls create a cmsgpack item of the appropriate type. */
extern cmsgpack *cmsgpack_create_nil(void);
extern cmsgpack *cmsgpack_create_true(void);
extern cmsgpack *cmsgpack_create_false(void);
extern cmsgpack *cmsgpack_create_bool(int b);
extern cmsgpack *cmsgpack_create_number(double num);
extern cmsgpack *cmsgpack_create_int(int64_t num);
extern cmsgpack *cmsgpack_create_uint(uint64_t num);
extern cmsgpack *cmsgpack_create_float(double num);
extern cmsgpack *cmsgpack_create_string(const char *string);
extern cmsgpack *cmsgpack_create_binary(const void *data, size_t len);
extern cmsgpack *cmsgpack_create_ext(int8_t type, const void *data, size_t len);
extern cmsgpack *cmsgpack_create_array(void);
extern cmsgpack *cmsgpack_create_map(void);

/* These utilities create an array of count items. */
extern cmsgpack *cmsgpack_create_int_array(const int *numbers, int count);
extern cmsgpack *cmsgpack_create_float_array(const float *numbers, int count);
extern cmsgpack *cmsgpack_create_double_array(const double *numbers, int count);
extern cmsgpack *cmsgpack_create_string_array(const char **strings, int count);

/* Append item to the specified array/map. */
extern int cmsgpack_add_item_to_array(cmsgpack *array, cmsgpack *item);
extern int cmsgpack_add_item_to_map(cmsgpack *map, const char *string,
                                    cmsgpack *item);
/* Append reference to item to the specified array/map. Use this when you want
 * to add an existing cmsgpack to a new cmsgpack, but don't want to corrupt your
 * existing cmsgpack. */
extern int cmsgpack_add_item_ref_to_array(cmsgpack *array, cmsgpack *item);
extern int cmsgpack_add_item_ref_to_map(cmsgpack *map, const char *string,
                                        cmsgpack *item);
/* Compatibility spellings used by the initial implementation. */
extern int cmsgpack_add_item_reference_to_array(cmsgpack *array,
                                                cmsgpack *item);
extern int cmsgpack_add_item_reference_to_map(cmsgpack *map, const char *string,
                                              cmsgpack *item);

/* Remove/detach items from arrays/maps. */
extern cmsgpack *cmsgpack_detach_item_from_array(cmsgpack *array, int which);
extern void cmsgpack_delete_item_from_array(cmsgpack *array, int which);
extern cmsgpack *cmsgpack_detach_item_from_map(cmsgpack *map,
                                               const char *string);
extern void cmsgpack_delete_item_from_map(cmsgpack *map, const char *string);

/* Update array items. */
extern int cmsgpack_replace_item_in_array(cmsgpack *array, int which,
                                          cmsgpack *newitem);
extern int cmsgpack_replace_item_in_map(cmsgpack *map, const char *string,
                                        cmsgpack *newitem);

/* Duplicate a cmsgpack item */
extern cmsgpack *cmsgpack_duplicate(cmsgpack *item, int recurse);
/* Duplicate will create a new, identical cmsgpack item to the one you pass, in
new memory that will need to be released. With recurse!=0, it will duplicate any
children connected to the item. The item->next and ->prev pointers are always
zero on return from Duplicate. */

/* Parse one value and optionally return the first byte after that value. */
extern cmsgpack *cmsgpack_parse2(const unsigned char *value, size_t len,
                                 const unsigned char **endptr);
/* parse one value while bounding total allocated DOM nodes (0 = unlimited;
 * each map entry counts as two nodes for its key and value) */
extern cmsgpack *cmsgpack_parse_bounded(const unsigned char *value, size_t len,
                                        size_t max_nodes,
                                        const unsigned char **endptr);

/* extract signed/unsigned 64-bit integers regardless of CMSGPACK_UINT storage;
 * return non-zero on success, 0 on type mismatch or range overflow */
extern int cmsgpack_get_int(const cmsgpack *item, int64_t *out);
extern int cmsgpack_get_uint(const cmsgpack *item, uint64_t *out);

/* Create and add helpers. Return the new item, or NULL on failure. */
extern cmsgpack *cmsgpack_add_nil_to_map(cmsgpack *map, const char *name);
extern cmsgpack *cmsgpack_add_true_to_map(cmsgpack *map, const char *name);
extern cmsgpack *cmsgpack_add_false_to_map(cmsgpack *map, const char *name);
extern cmsgpack *cmsgpack_add_bool_to_map(cmsgpack *map, const char *name,
                                          int value);
extern cmsgpack *cmsgpack_add_int_to_map(cmsgpack *map, const char *name,
                                         int64_t value);
extern cmsgpack *cmsgpack_add_uint_to_map(cmsgpack *map, const char *name,
                                          uint64_t value);
extern cmsgpack *cmsgpack_add_number_to_map(cmsgpack *map, const char *name,
                                            double value);
extern cmsgpack *cmsgpack_add_string_to_map(cmsgpack *map, const char *name,
                                            const char *value);
extern cmsgpack *cmsgpack_add_binary_to_map(cmsgpack *map, const char *name,
                                            const void *data, size_t len);
extern cmsgpack *cmsgpack_add_array_to_map(cmsgpack *map, const char *name);
extern cmsgpack *cmsgpack_add_map_to_map(cmsgpack *map, const char *name);

/* Type checking macros/helpers for cJSON parity */
#define cmsgpack_is_invalid(item) ((item) == NULL)
#define cmsgpack_is_nil(item)                                                  \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_NIL)
#define cmsgpack_is_bool(item)                                                 \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_BOOL)
#define cmsgpack_is_number(item)                                               \
  ((item) != NULL && (((item)->type & 255) == CMSGPACK_INT ||                  \
                      ((item)->type & 255) == CMSGPACK_FLOAT))
#define cmsgpack_is_string(item)                                               \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_STRING)
#define cmsgpack_is_binary(item)                                               \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_BINARY)
#define cmsgpack_is_array(item)                                                \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_ARRAY)
#define cmsgpack_is_map(item)                                                  \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_MAP)
#define cmsgpack_is_ext(item)                                                  \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_EXT)
#define cmsgpack_is_false(item)                                                \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_BOOL &&                  \
   (item)->valueint == 0)
#define cmsgpack_is_true(item)                                                 \
  ((item) != NULL && ((item)->type & 255) == CMSGPACK_BOOL &&                  \
   (item)->valueint != 0)

/* Macro for iterating over an array or map */
#define cmsgpack_array_for_each(element, array)                                \
  for (element = (array != NULL) ? (array)->child : NULL; element != NULL;     \
       element = element->next)

#ifdef __cplusplus
}
#endif

#endif
