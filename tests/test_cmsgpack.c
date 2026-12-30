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

static void test_buffer_encode_helpers_and_bounds(void) {
  cmsgpack *root = cmsgpack_create_map();
  assert(root);
  assert(cmsgpack_add_int_to_map(root, "neg", -42));
  assert(cmsgpack_add_uint_to_map(root, "big", UINT64_MAX));
  assert(cmsgpack_add_uint_to_map(root, "small", 7));
  const unsigned char bin[] = {0xde, 0xad, 0xbe, 0xef};
  assert(cmsgpack_add_binary_to_map(root, "bin", bin, sizeof(bin)));
  cmsgpack *arr = cmsgpack_add_array_to_map(root, "arr");
  assert(arr && cmsgpack_add_item_to_array(arr, cmsgpack_create_string("ok")));
  cmsgpack *sub = cmsgpack_add_map_to_map(root, "sub");
  assert(sub && cmsgpack_add_bool_to_map(sub, "flag", 1));

  size_t need = cmsgpack_encode_size(root);
  assert(need > 0);
  unsigned char buf[256];
  assert(need <= sizeof(buf));
  assert(cmsgpack_encode_size(NULL) == 0);
  assert(cmsgpack_encode_buffer(NULL, buf, sizeof(buf)) == 0);
  assert(cmsgpack_encode_buffer(root, NULL, sizeof(buf)) == 0);
  assert(cmsgpack_encode_buffer(root, buf, 0) == 0);
  assert(cmsgpack_encode_buffer(root, buf, need - 1) == 0);
  size_t written = cmsgpack_encode_buffer(root, buf, need);
  assert(written == need);

  /* invalid item rejected by size and buffer encoders */
  cmsgpack *invalid = cmsgpack_create_binary(NULL, 0);
  assert(invalid);
  invalid->valueuint = 1;
  assert(cmsgpack_encode_size(invalid) == 0);
  assert(cmsgpack_encode_buffer(invalid, buf, sizeof(buf)) == 0);
  invalid->valueuint = 0;
  cmsgpack_delete(invalid);

  /* compare byte-for-byte with FILE* encoder */
  size_t stream_len = 0;
  unsigned char *stream_buf = encode(root, &stream_len);
  assert(stream_len == written && memcmp(stream_buf, buf, written) == 0);
  free(stream_buf);

  /* roundtrip + exact node budget (1 root + 12 entries + 1 arr item + 2 sub) */
  const unsigned char *end = NULL;
  assert(cmsgpack_parse_bounded(buf, written, 15, NULL) == NULL);
  cmsgpack *parsed = cmsgpack_parse_bounded(buf, written, 16, &end);
  assert(parsed && end == buf + written);
  int64_t si = 0;
  uint64_t ui = 0;
  assert(cmsgpack_get_int(cmsgpack_get_map_item(parsed, "neg"), &si) &&
         si == -42);
  assert(!cmsgpack_get_uint(cmsgpack_get_map_item(parsed, "neg"), &ui));
  assert(cmsgpack_get_uint(cmsgpack_get_map_item(parsed, "big"), &ui) &&
         ui == UINT64_MAX);
  assert(!cmsgpack_get_int(cmsgpack_get_map_item(parsed, "big"), &si));
  assert(cmsgpack_get_uint(cmsgpack_get_map_item(parsed, "small"), &ui) &&
         ui == 7);
  assert(cmsgpack_get_int(cmsgpack_get_map_item(parsed, "small"), &si) &&
         si == 7);
  cmsgpack_delete(parsed);
  cmsgpack_delete(root);

  /* integer getter boundary and type checks */
  assert(!cmsgpack_get_int(NULL, &si));
  assert(!cmsgpack_get_uint(NULL, &ui));
  cmsgpack *v_min = cmsgpack_create_int(INT64_MIN);
  cmsgpack *v_zero = cmsgpack_create_int(0);
  cmsgpack *v_max = cmsgpack_create_uint((uint64_t)INT64_MAX);
  cmsgpack *v_over = cmsgpack_create_uint((uint64_t)INT64_MAX + 1);
  cmsgpack *v_flt = cmsgpack_create_float(1.5);
  assert(v_min && v_zero && v_max && v_over && v_flt);
  assert(!cmsgpack_get_int(v_min, NULL) && !cmsgpack_get_uint(v_max, NULL));
  assert(cmsgpack_get_int(v_min, &si) && si == INT64_MIN);
  assert(!cmsgpack_get_uint(v_min, &ui));
  assert(cmsgpack_get_int(v_zero, &si) && si == 0);
  assert(cmsgpack_get_uint(v_zero, &ui) && ui == 0);
  assert(cmsgpack_get_int(v_max, &si) && si == INT64_MAX);
  assert(cmsgpack_get_uint(v_max, &ui) && ui == (uint64_t)INT64_MAX);
  assert(!cmsgpack_get_int(v_over, &si));
  assert(cmsgpack_get_uint(v_over, &ui) && ui == (uint64_t)INT64_MAX + 1);
  assert(!cmsgpack_get_int(v_flt, &si) && !cmsgpack_get_uint(v_flt, &ui));
  cmsgpack_delete(v_min);
  cmsgpack_delete(v_zero);
  cmsgpack_delete(v_max);
  cmsgpack_delete(v_over);
  cmsgpack_delete(v_flt);

  /* upfront node budget enforcement and early truncation guards */
  static const unsigned char scalar[] = {0xc0};
  cmsgpack *s = cmsgpack_parse_bounded(scalar, sizeof(scalar), 1, NULL);
  assert(s && cmsgpack_is_nil(s));
  cmsgpack_delete(s);

  static const unsigned char arr3[] = {0x93, 1, 2, 3};
  assert(cmsgpack_parse_bounded(arr3, sizeof(arr3), 3, NULL) == NULL);
  assert(cmsgpack_get_error_ptr() == arr3 + 1);
  cmsgpack *pa = cmsgpack_parse_bounded(arr3, sizeof(arr3), 4, NULL);
  assert(pa && cmsgpack_get_array_size(pa) == 3);
  cmsgpack_delete(pa);

  static const unsigned char map2[] = {0x82, 0xa1, 'a', 1, 0xa1, 'b', 2};
  assert(cmsgpack_parse_bounded(map2, sizeof(map2), 4, NULL) == NULL);
  assert(cmsgpack_get_error_ptr() == map2 + 1);
  cmsgpack *pm = cmsgpack_parse_bounded(map2, sizeof(map2), 5, NULL);
  assert(pm && cmsgpack_get_array_size(pm) == 2);
  cmsgpack_delete(pm);

  static const unsigned char huge_array[] = {0xdd, 0x7f, 0xff, 0xff, 0xff};
  static const unsigned char huge_map[] = {0xdf, 0x7f, 0xff, 0xff, 0xff};
  assert(cmsgpack_parse(huge_array, sizeof(huge_array)) == NULL);
  assert(cmsgpack_parse(huge_map, sizeof(huge_map)) == NULL);

  /* strict UTF-8 and 0x7f escaping in JSON output */
  static const unsigned char utf8_msg[] = {0xad, 'a',  0x7f, 0xc3, 0xa9,
                                           0xc0, 0xaf, 0xed, 0xa0, 0x80,
                                           0xf0, 0x9f, 0x98, 0x80};
  cmsgpack *u = cmsgpack_parse(utf8_msg, sizeof(utf8_msg));
  assert(u);
  char *js = cmsgpack_print_unformatted(u);
  assert(js &&
         strcmp(js, "\"a\\u007f\xc3\xa9\\ufffd\\ufffd\\ufffd\\ufffd\\ufffd"
                    "\xf0\x9f\x98\x80\"") == 0);
  cmsgpack_free(js);
  cmsgpack_delete(u);

  static const unsigned char utf8_edge[] = {
      0xb2, 0xe2, 0x82, 0xac, 0xe0, 0x80, 0x80, 0xf0, 0x80, 0x80,
      0x80, 0xf4, 0x90, 0x80, 0x80, 0x80, 0xf0, 0x9f, 0x98};
  u = cmsgpack_parse(utf8_edge, sizeof(utf8_edge));
  assert(u);
  js = cmsgpack_print_unformatted(u);
  assert(js && strcmp(js, "\"\xe2\x82\xac"
                          "\\ufffd\\ufffd\\ufffd"
                          "\\ufffd\\ufffd\\ufffd\\ufffd"
                          "\\ufffd\\ufffd\\ufffd\\ufffd"
                          "\\ufffd"
                          "\\ufffd\\ufffd\\ufffd\"") == 0);
  cmsgpack_free(js);
  cmsgpack_delete(u);

  /* empty string with NULL pointer still prints valid JSON */
  cmsgpack *null_str = cmsgpack_create_string("");
  assert(null_str);
  cmsgpack_free(null_str->valuestring);
  null_str->valuestring = NULL;
  js = cmsgpack_print_unformatted(null_str);
  assert(js && strcmp(js, "\"\"") == 0);
  cmsgpack_free(js);
  cmsgpack_delete(null_str);
}

int main(void) {
  test_wire_types();
  test_truncation();
  test_construction_and_ownership();
  test_allocators();
  test_invalid_and_numbers();
  test_buffer_encode_helpers_and_bounds();
  puts("all cmsgpack tests passed");
  return 0;
}
