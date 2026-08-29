#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <float.h>
#include <limits.h>
#include <math.h>

#include "cJSON.h"
#include "cmsgpack.h"

static cmsgpack *to_mp(cJSON *item, int recurse) {
  cmsgpack *newitem = NULL, *newchild;
  cJSON *cptr;

  if (!item)
    return 0;

  switch (item->type & (~cJSON_IsReference)) {
  case cJSON_NULL: {
    newitem = cmsgpack_create_nil();
    break;
  }
  case cJSON_False: {
    newitem = cmsgpack_create_false();
    break;
  }
  case cJSON_True: {
    newitem = cmsgpack_create_true();
    break;
  }
  case cJSON_Number: {
    newitem = cmsgpack_create_number(item->valuedouble);
    break;
  }
  case cJSON_String: {
    newitem = cmsgpack_create_string(item->valuestring);
    break;
  }
  case cJSON_Array: {
    newitem = cmsgpack_create_array();
    break;
  }
  case cJSON_Object: {
    newitem = cmsgpack_create_map();
    break;
  }
  default: {
    newitem = cmsgpack_create_nil();
    break;
  }
  }

  if (!newitem)
    return 0;

  if (item->string) {
    newitem->key = cmsgpack_create_string(item->string);
    if (!newitem->key) {
      cmsgpack_delete(newitem);
      return 0;
    }
  }

  if (!recurse)
    return newitem;

  cptr = item->child;
  while (cptr) {
    newchild = to_mp(cptr, 1);
    if (!newchild) {
      cmsgpack_delete(newitem);
      return 0;
    }
    if (!cmsgpack_add_item_to_array(newitem, newchild)) {
      cmsgpack_delete(newchild);
      cmsgpack_delete(newitem);
      return NULL;
    }
    cptr = cptr->next;
  }
  return newitem;
}

int main(int argc, char *argv[]) {
  (void)argc;
  (void)argv;
  char *buf = NULL, tmp[4096];
  size_t len = 0;
  cJSON *json = NULL;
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

  json = cJSON_Parse(buf);
  if (!json) {
    free(buf);
    return 1;
  }
  cmsgpack *mp = to_mp(json, 1);
  if (!mp || !cmsgpack_encode_checked(mp, stdout)) {
    cmsgpack_delete(mp);
    cJSON_Delete(json);
    free(buf);
    return 1;
  }
  cmsgpack_delete(mp);
  cJSON_Delete(json);
  if (buf)
    free(buf);

  return 0;
}
