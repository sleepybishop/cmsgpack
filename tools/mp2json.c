#include <stdio.h>
#include <stdlib.h>

#include "cmsgpack.h"

static int cmsgpack_unpack(cmsgpack **L, const unsigned char *buf, size_t len) {
  if (!L || (!buf && len > 0))
    return -1;
  *L = NULL;
  if (len == 0)
    return 0;
  int cnt = 0;
  const unsigned char *ptr = buf;
  const unsigned char *end = buf + len;
  cmsgpack *prev = NULL;
  cmsgpack *first = NULL;

  while (ptr < end) {
    const unsigned char *next_ptr = NULL;
    cmsgpack *item = cmsgpack_parse2(ptr, (size_t)(end - ptr), &next_ptr);
    if (!item) {
      if (first) {
        cmsgpack_delete(first);
      }
      return -1;
    }
    if (!first) {
      first = item;
    }
    if (prev) {
      prev->next = item;
      item->prev = prev;
    }
    prev = item;
    ptr = next_ptr;
    cnt++;
  }

  *L = first;
  if (cnt > 1)
    first->prev = prev;
  return cnt;
}

int main(int argc, char *argv[]) {
  (void)argc;
  (void)argv;
  char *buf = NULL, tmp[4096];
  size_t len = 0;
  cmsgpack *mp = NULL;
  FILE *st = open_memstream(&buf, &len);
  if (!st)
    return 1;

  size_t bytes_read;
  while ((bytes_read = fread(tmp, 1, sizeof(tmp), stdin)) > 0) {
    if (fwrite(tmp, 1, bytes_read, st) != bytes_read) {
      fclose(st);
      free(buf);
      return 1;
    }
  }
  if (ferror(stdin) || fclose(st) != 0) {
    free(buf);
    return 1;
  }

  int cnt = cmsgpack_unpack(&mp, (unsigned char *)buf, len);
  if (cnt < 0) {
    free(buf);
    return 1;
  }
  if (cnt > 1) {
    cmsgpack *root = cmsgpack_create_array();
    if (root) {
      root->child = mp;
      mp = root;
    } else {
      cmsgpack_delete(mp);
      free(buf);
      return 1;
    }
  }
  if (mp) {
    char *p = cmsgpack_print(mp);
    if (p) {
      fprintf(stdout, "%s\n", p);
      cmsgpack_free(p);
    } else {
      cmsgpack_delete(mp);
      free(buf);
      return 1;
    }
    cmsgpack_delete(mp);
  }
  free(buf);
  return 0;
}
