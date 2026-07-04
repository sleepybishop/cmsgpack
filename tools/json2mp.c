#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <float.h>
#include <limits.h>
#include <math.h>

#include "cJSON.h"
#include "cmsgpack.h"

static cmsgpack *to_mp(cJSON *item, int recurse) {
  cmsgpack *newitem = NULL, *newchild, *nptr = 0;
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

int main(int argc, char *argv[]) {
  char *buf = NULL, tmp[4096];
  size_t len = 0;
  cJSON *json = NULL;
  FILE *st = open_memstream(&buf, &len);

  while (!feof(stdin)) {
    len += fread(tmp, 1, sizeof(tmp), stdin);
    fwrite(tmp, 1, len, st);
  }
  fclose(st);

  json = cJSON_Parse(buf);
  if (json) {
    cmsgpack *mp = to_mp(json, 1);
    if (mp) {
      cmsgpack_encode(mp, stdout);
      cmsgpack_delete(mp);
    }
    cJSON_Delete(json);
  }
  if (buf)
    free(buf);

  return 0;
}
