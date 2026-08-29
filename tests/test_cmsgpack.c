#define _GNU_SOURCE
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cmsgpack.h"

static unsigned char *encode(cmsgpack *item, size_t *length) {
  char *buffer = NULL;
  FILE *stream = open_memstream(&buffer, length);
  assert(stream != NULL);
  assert(cmsgpack_encode_checked(item, stream));
  assert(fclose(stream) == 0);
  return (unsigned char *)buffer;
}

static void assert_roundtrip(const unsigned char *input, size_t length) {
  const unsigned char *end = NULL;
  cmsgpack *item = cmsgpack_parse2(input, length, &end);
  assert(item != NULL);
  assert(end == input + length);

  size_t encoded_length = 0;
  unsigned char *encoded = encode(item, &encoded_length);
  cmsgpack *copy = cmsgpack_parse(encoded, encoded_length);
  assert(copy != NULL);
  cmsgpack_delete(copy);
  free(encoded);
  cmsgpack_delete(item);
}

static void test_wire_types(void) {
  static const unsigned char nil[] = {0xc0};
  static const unsigned char boolean[] = {0xc3};
  static const unsigned char negative[] = {0xd3, 0x80, 0, 0, 0, 0, 0, 0, 0};
  static const unsigned char uint64_max[] = {0xcf, 0xff, 0xff, 0xff, 0xff,
                                             0xff, 0xff, 0xff, 0xff};
  static const unsigned char float32[] = {0xca, 0x3f, 0xc0, 0, 0};
  static const unsigned char float64[] = {0xcb, 0x3f, 0xf1, 0x99, 0x99,
                                          0x99, 0x99, 0x99, 0x9a};
  static const unsigned char string[] = {0xa3, 'a', 0, 'b'};
  static const unsigned char binary[] = {0xc4, 3, 0, 1, 2};
  static const unsigned char empty_binary[] = {0xc4, 0};
  static const unsigned char extension[] = {0xd4, 0xff, 0x42};
  static const unsigned char empty_extension[] = {0xc7, 0, 0x7f};
  static const unsigned char array[] = {0x93, 1, 2, 3};
  static const unsigned char map[] = {0x81, 0xa1, 'k', 0xa1, 'v'};

  assert_roundtrip(nil, sizeof(nil));
  assert_roundtrip(boolean, sizeof(boolean));
  assert_roundtrip(negative, sizeof(negative));
  assert_roundtrip(uint64_max, sizeof(uint64_max));
  assert_roundtrip(float32, sizeof(float32));
  assert_roundtrip(float64, sizeof(float64));
  assert_roundtrip(string, sizeof(string));
  assert_roundtrip(binary, sizeof(binary));
  assert_roundtrip(empty_binary, sizeof(empty_binary));
  assert_roundtrip(extension, sizeof(extension));
  assert_roundtrip(empty_extension, sizeof(empty_extension));
  assert_roundtrip(array, sizeof(array));
  assert_roundtrip(map, sizeof(map));

  cmsgpack *large = cmsgpack_parse(uint64_max, sizeof(uint64_max));
  assert(large && (large->type & CMSGPACK_UINT));
  char *printed = cmsgpack_print_unformatted(large);
  assert(printed && strcmp(printed, "18446744073709551615") == 0);
  cmsgpack_free(printed);
  cmsgpack_delete(large);

  cmsgpack *nul_string = cmsgpack_parse(string, sizeof(string));
  size_t encoded_length = 0;
  unsigned char *encoded = encode(nul_string, &encoded_length);
  assert(encoded_length == sizeof(string));
  assert(memcmp(encoded, string, sizeof(string)) == 0);
  free(encoded);
  printed = cmsgpack_print_unformatted(nul_string);
  assert(printed && strcmp(printed, "\"a\\u0000b\"") == 0);
  cmsgpack_free(printed);
  cmsgpack_delete(nul_string);

  cmsgpack *binary_item = cmsgpack_parse(binary, sizeof(binary));
  printed = cmsgpack_print_unformatted(binary_item);
  assert(printed && strcmp(printed, "\"000102\"") == 0);
  cmsgpack_free(printed);
  cmsgpack_delete(binary_item);

  cmsgpack *ext_item = cmsgpack_parse(extension, sizeof(extension));
  printed = cmsgpack_print_unformatted(ext_item);
  assert(printed && strcmp(printed, "{\"etype\":-1,\"data\":\"42\"}") == 0);
  cmsgpack_free(printed);
  cmsgpack_delete(ext_item);
}

static void test_truncation(void) {
  static const unsigned char values[][9] = {
      {0xdc, 0, 1, 0},          {0xdd, 0, 0, 0, 1, 0}, {0xde, 0, 1, 0, 0},
      {0xdf, 0, 0, 0, 1, 0, 0}, {0xc6, 0, 0, 0, 1, 0}, {0xc9, 0, 0, 0, 1, 0, 0},
  };
  static const size_t lengths[] = {4, 6, 5, 7, 6, 7};

  for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
    for (size_t prefix = 0; prefix < lengths[i]; ++prefix)
      assert(cmsgpack_parse(values[i], prefix) == NULL);
  }
}

static void test_construction_and_ownership(void) {
  const unsigned char payload[] = {0xff, 0xfe, 0xfd};
  cmsgpack *binary = cmsgpack_create_binary(payload, sizeof(payload));
  assert(binary && binary->valueuint == sizeof(payload));
  cmsgpack *copy = cmsgpack_duplicate(binary, 1);
  assert(copy && copy->valueuint == sizeof(payload));
  assert(memcmp(copy->valuebinary, payload, sizeof(payload)) == 0);
  cmsgpack_delete(copy);

  cmsgpack *array = cmsgpack_create_array();
  assert(array);
  cmsgpack_add_item_ref_to_array(array, binary);
  cmsgpack_delete(array);
  assert(memcmp(binary->valuebinary, payload, sizeof(payload)) == 0);
  cmsgpack_delete(binary);

  cmsgpack *unsigned_item = cmsgpack_create_uint(UINT64_MAX);
  assert(unsigned_item && (unsigned_item->type & CMSGPACK_UINT));
  size_t unsigned_length = 0;
  unsigned char *unsigned_encoded = encode(unsigned_item, &unsigned_length);
  assert(unsigned_length == 9 && unsigned_encoded[0] == 0xcf);
  free(unsigned_encoded);
  cmsgpack_delete(unsigned_item);

  cmsgpack *ext = cmsgpack_create_ext(-1, payload, sizeof(payload));
  assert(ext && ext->ext_type == -1 && ext->valueuint == sizeof(payload));
  cmsgpack_delete(ext);

  array = cmsgpack_create_array();
  assert(array);
  for (int i = 0; i < 10000; ++i)
    cmsgpack_add_item_to_array(array, cmsgpack_create_nil());
  assert(cmsgpack_get_array_size(array) == 10000);
  assert(array->child->prev != NULL);
  assert(array->child->prev->next == NULL);
  assert(cmsgpack_get_array_item(array, -1) == NULL);
  cmsgpack *first = cmsgpack_detach_item_from_array(array, 0);
  assert(first && first->next == NULL && first->prev == NULL);
  cmsgpack_delete(first);
  cmsgpack_delete(array);

  assert(cmsgpack_get_array_size(NULL) == 0);
  assert(cmsgpack_get_array_item(NULL, 0) == NULL);
  assert(cmsgpack_create_string(NULL) == NULL);
  assert(cmsgpack_create_binary(NULL, 1) == NULL);
}

static void *always_fail(size_t size) {
  (void)size;
  return NULL;
}

static void test_allocators(void) {
  cmsgpack_hooks hooks = {.malloc_fn = always_fail, .free_fn = free};
  cmsgpack_init_hooks(&hooks);
  assert(cmsgpack_create_true() == NULL);
  assert(cmsgpack_create_false() == NULL);
  assert(cmsgpack_create_bool(1) == NULL);
  assert(cmsgpack_create_int(1) == NULL);
  assert(cmsgpack_create_uint(1) == NULL);
  assert(cmsgpack_create_float(1.0) == NULL);
  assert(cmsgpack_create_string("x") == NULL);
  cmsgpack_init_hooks(NULL);

  cmsgpack_arena_t *arena = cmsgpack_arena_create(1024);
  assert(arena);
  cmsgpack_use_arena(arena);
  cmsgpack *item = cmsgpack_create_string("arena");
  assert(item);
  cmsgpack_use_arena(NULL);
  cmsgpack_delete(item);
  cmsgpack_arena_destroy(arena);
}

static void test_invalid_and_numbers(void) {
  cmsgpack *invalid = cmsgpack_create_binary(NULL, 0);
  assert(invalid);
  invalid->valueuint = 1;
  FILE *stream = tmpfile();
  assert(stream);
  assert(!cmsgpack_encode_checked(invalid, stream));
  fclose(stream);
  invalid->valueuint = 0;
  cmsgpack_delete(invalid);

  cmsgpack *number = cmsgpack_create_number(NAN);
  assert(number && cmsgpack_is_number(number));
  char *printed = cmsgpack_print_unformatted(number);
  assert(printed && strcmp(printed, "null") == 0);
  cmsgpack_free(printed);
  cmsgpack_delete(number);

  number = cmsgpack_create_number(-0.0);
  assert(number && (number->type & 255) == CMSGPACK_FLOAT);
  cmsgpack_delete(number);
}

int main(void) {
  test_wire_types();
  test_truncation();
  test_construction_and_ownership();
  test_allocators();
  test_invalid_and_numbers();
  puts("all cmsgpack tests passed");
  return 0;
}
