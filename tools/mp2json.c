#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "cmsgpack.h"
#include "hexcodec.h"

static cJSON *to_json(cmsgpack *item, int recurse) {
  cJSON *newitem, *newchild, *nptr = 0;
  cmsgpack *cptr;

  if (!item)
    return 0;

  newitem = cJSON_CreateNull();
  if (!newitem)
    return 0;

  switch (item->type & 255) {
  case CMSGPACK_NIL:
    break;
  case CMSGPACK_BOOL: {
    newitem->type = (item->valueint > 0) ? cJSON_True : cJSON_False;
    break;
  }
  case CMSGPACK_FLOAT: {
    newitem->type = cJSON_Number;
    cJSON_SetNumberValue(newitem, item->valuedouble);
    break;
  }
  case CMSGPACK_INT: {
    newitem->type = cJSON_Number;
    cJSON_SetNumberValue(newitem, (double)item->valueint);
    break;
  }
  case CMSGPACK_EXT: {
    newitem->type = cJSON_Object;
    cJSON_AddNumberToObject(newitem, "etype", item->ext_type);
    cJSON *data = cJSON_CreateNull();
    if (data) {
      data->type = cJSON_String;
      data->valuestring = calloc(2, item->valueint + 1);
      if (data->valuestring) {
        hex_encode((unsigned char *)data->valuestring, item->valuebinary,
                   item->valueint);
      }
      cJSON_AddItemToObject(newitem, "data", data);
    }
    break;
  }
  case CMSGPACK_BINARY: {
    newitem->type = cJSON_String;
    newitem->valuestring = calloc(2, item->valueint + 1);
    if (newitem->valuestring) {
      hex_encode((unsigned char *)newitem->valuestring, item->valuebinary,
                 item->valueint);
    }
    break;
  }
  case CMSGPACK_STRING: {
    newitem->type = cJSON_String;
    newitem->valuestring = calloc(1, item->valueint + 1);
    if (newitem->valuestring) {
      memcpy(newitem->valuestring, item->valuestring, item->valueint);
    }
    break;
  }
  case CMSGPACK_ARRAY: {
    newitem->type = cJSON_Array;
    break;
  }
  case CMSGPACK_MAP: {
    newitem->type = cJSON_Object;
    break;
  }
  }

  if (item->key) {
    newitem->string =
        item->key->valuestring ? strdup((char *)item->key->valuestring) : NULL;
  }

  if (!recurse)
    return newitem;

  cptr = item->child;
  while (cptr) {
    newchild = to_json(cptr, 1);
    if (!newchild) {
      cJSON_Delete(newitem);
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

int cmsgpack_unpack(cmsgpack **L, const unsigned char *buf, size_t len) {
  int cnt = 0;
  const unsigned char *ptr = buf;
  const unsigned char *end = buf + len;
  cmsgpack *prev = NULL;
  cmsgpack *first = NULL;

  while (ptr < end) {
    const unsigned char *next_ptr = NULL;
    cmsgpack *item = cmsgpack_parse2(ptr, end - ptr, &next_ptr);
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
  return cnt;
}

int main(int argc, char *argv[]) {
  char *buf = NULL, tmp[4096];
  size_t len = 0;
  cmsgpack *mp = NULL;
  FILE *st = open_memstream(&buf, &len);

  while (!feof(stdin)) {
    len += fread(tmp, 1, sizeof(tmp), stdin);
    fwrite(tmp, 1, len, st);
  }
  fclose(st);

  int cnt = cmsgpack_unpack(&mp, (unsigned char *)buf, len);
  if (cnt > 1) {
    cmsgpack *root = cmsgpack_create_array();
    if (root) {
      root->child = mp;
      mp = root;
    }
  }
  if (mp) {
    cJSON *k = to_json(mp, 1);
    if (k) {
      char *p = cJSON_Print(k);
      if (p) {
        fprintf(stdout, "%s\n", p);
        free(p);
      }
      cJSON_Delete(k);
    }
    cmsgpack_delete(mp);
  }
  if (buf)
    free(buf);

  return 0;
}
