#include "string.h"
#include <stdint.h>

/* The few string functions FatFs and GCC's code generation need; byte loops, nothing clever, except memcpy and
 * memset. */

/* memcpy moves doublewords when the two addresses are equally aligned to 8 (sector buffers, rings), words when to
 * 4, else bytes: about 0.25, 0.5 and 2 cycles a byte, from the caches. A misaligned access doesn't fault on this
 * chip, it rounds the address down, so the head and tail go by bytes. restrict lets GCC pipeline each loop (6 cycles a
 * byte without), and counted loops are the form it pipelines. no-tree-loop-distribute-patterns keeps GCC from turning
 * the loops into a call to memcpy itself; no-unroll-loops keeps it from unrolling them instead (unrolled, the app
 * runtime's copy crashes GCC 13). */
typedef uint32_t __attribute__((may_alias)) copy_word;
typedef uint64_t __attribute__((may_alias)) copy_dword;
__attribute__((optimize("no-tree-loop-distribute-patterns", "no-unroll-loops")))
void *memcpy(void *restrict dst, const void *restrict src, size_t n)
{
    unsigned char *restrict d = dst; const unsigned char *restrict s = src;
    if (n >= 16 && !(((uintptr_t)d ^ (uintptr_t)s) & 7)) {
        while ((uintptr_t)d & 7) { *d++ = *s++; n--; }
        copy_dword *restrict dq = (copy_dword *)d; const copy_dword *restrict sq = (const copy_dword *)s;
        size_t count = n >> 3;
        for (size_t i = 0; i < count; i++) dq[i] = sq[i];
        d += count << 3; s += count << 3; n &= 7;
    } else if (n >= 8 && !(((uintptr_t)d ^ (uintptr_t)s) & 3)) {
        while ((uintptr_t)d & 3) { *d++ = *s++; n--; }
        copy_word *restrict dw = (copy_word *)d; const copy_word *restrict sw = (const copy_word *)s;
        size_t count = n >> 2;
        for (size_t i = 0; i < count; i++) dw[i] = sw[i];
        d += count << 2; s += count << 2; n &= 3;
    }
    while (n--) *d++ = *s++;
    return dst;
}
void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = dst; const unsigned char *s = src;
    if (d < s) { while (n--) *d++ = *s++; }
    else { d += n; s += n; while (n--) *--d = *--s; }
    return dst;
}
/* memset stores doublewords between a byte-wise head and tail: about 8 bytes a cycle against 1. */
typedef uint64_t __attribute__((may_alias)) fill_dword;
__attribute__((optimize("no-tree-loop-distribute-patterns", "no-unroll-loops")))
void *memset(void *dst, int value, size_t n)
{
    unsigned char *d = dst;
    const unsigned char v = (unsigned char)value;
    if (n >= 16) {
        while ((uintptr_t)d & 7) { *d++ = v; n--; }
        const uint32_t w = v * 0x01010101u;
        const uint64_t q = (uint64_t)w << 32 | w;
        fill_dword *dq = (fill_dword *)d;
        size_t count = n >> 3;
        for (size_t i = 0; i < count; i++) dq[i] = q;
        d += count << 3; n &= 7;
    }
    while (n--) *d++ = v;
    return dst;
}
int memcmp(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
void *memchr(const void *s, int c, size_t n)
{
    const unsigned char *p = s;
    for (; n; n--, p++) if (*p == (unsigned char)c) return (void *)p;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
int strncmp(const char *a, const char *b, size_t n)
{
    for (; n; n--, a++, b++) {
        if (*a != *b) return (unsigned char)*a - (unsigned char)*b;
        if (!*a) return 0;
    }
    return 0;
}
char *strchr(const char *s, int c)
{
    for (;; s++) {
        if (*s == (char)c) return (char *)s;
        if (!*s) return 0;
    }
}
char *strcpy(char *dst, const char *src) { char *d = dst; while ((*d++ = *src++)) ; return dst; }
char *strncpy(char *dst, const char *src, size_t n)
{
    char *d = dst;
    while (n && (*d++ = *src++)) n--;
    while (n--) *d++ = 0;
    return dst;
}
