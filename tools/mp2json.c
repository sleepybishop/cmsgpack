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
    cJSON_SetNumberValue(newitem, (item->type & CMSGPACK_UINT)
                                      ? (double)item->valueuint
                                      : (double)item->valueint);
    break;
  }
  case CMSGPACK_EXT: {
    newitem->type = cJSON_Object;
    if (!cJSON_AddNumberToObject(newitem, "etype", item->ext_type)) {
      cJSON_Delete(newitem);
      return NULL;
    }
    cJSON *data = cJSON_CreateNull();
    if (data) {
      data->type = cJSON_String;
      if (item->valueuint > (SIZE_MAX - 1) / 2) {
        cJSON_Delete(data);
        cJSON_Delete(newitem);
        return NULL;
      }
      data->valuestring = calloc((size_t)item->valueuint * 2 + 1, 1);
      if (data->valuestring) {
        hex_encode((unsigned char *)data->valuestring, item->valuebinary,
                   (size_t)item->valueuint);
      } else {
        cJSON_Delete(data);
        cJSON_Delete(newitem);
        return NULL;
      }
      if (!cJSON_AddItemToObject(newitem, "data", data)) {
        cJSON_Delete(data);
        cJSON_Delete(newitem);
        return NULL;
      }
    }
    break;
  }
  case CMSGPACK_BINARY: {
    newitem->type = cJSON_String;
    if (item->valueuint > (SIZE_MAX - 1) / 2) {
      cJSON_Delete(newitem);
      return NULL;
    }
    newitem->valuestring = calloc((size_t)item->valueuint * 2 + 1, 1);
    if (newitem->valuestring) {
      hex_encode((unsigned char *)newitem->valuestring, item->valuebinary,
                 (size_t)item->valueuint);
    } else {
      cJSON_Delete(newitem);
      return NULL;
    }
    break;
  }
  case CMSGPACK_STRING: {
    newitem->type = cJSON_String;
    if (item->valueuint > SIZE_MAX - 1) {
      cJSON_Delete(newitem);
      return NULL;
    }
    newitem->valuestring = calloc((size_t)item->valueuint + 1, 1);
    if (newitem->valuestring) {
      memcpy(newitem->valuestring, item->valuestring, (size_t)item->valueuint);
    } else {
      cJSON_Delete(newitem);
      return NULL;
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
    if ((item->key->type & 255) != CMSGPACK_STRING || !item->key->valuestring ||
        memchr(item->key->valuestring, '\0', (size_t)item->key->valueuint)) {
      cJSON_Delete(newitem);
      return NULL;
    }
    newitem->string = strdup(item->key->valuestring);
    if (!newitem->string) {
      cJSON_Delete(newitem);
      return NULL;
    }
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
  if (newitem->child)
    newitem->child->prev = nptr;
  return newitem;
}

int cmsgpack_unpack(cmsgpack **L, const unsigned char *buf, size_t len) {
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
    cJSON *k = to_json(mp, 1);
    if (k) {
      char *p = cJSON_Print(k);
      if (p) {
        fprintf(stdout, "%s\n", p);
        cJSON_free(p);
      }
      cJSON_Delete(k);
    } else {
      cmsgpack_delete(mp);
      free(buf);
      return 1;
    }
    cmsgpack_delete(mp);
  }
  if (buf)
    free(buf);

  return 0;
}
