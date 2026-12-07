#include "defs.h"

void *memset(void *dst, int value, uint64 n) {
  uchar *out = dst;
  while (n--) *out++ = value;
  return dst;
}

void *memmove(void *dst, const void *src, uint64 n) {
  uchar *out = dst;
  const uchar *in = src;
  if ((uint64)out > (uint64)in && (uint64)out - (uint64)in < n) {
    while (n) {
      n--;
      out[n] = in[n];
    }
  } else {
    for (uint64 i = 0; i < n; i++) out[i] = in[i];
  }
  return dst;
}
