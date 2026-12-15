/* Minimal C library implementations for ARM Cortex-M0+ bare metal */

#include <stdint.h>
#include <stddef.h>

/* memcpy implementation */
void *memcpy(void *dest, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dest;
    const unsigned char *s = (const unsigned char *)src;
    
    while (n--) {
        *d++ = *s++;
    }
    
    return dest;
}

/* Snapshot framing may shift payload bytes in place. */
void *memmove(void *dest, const void *src, size_t n) {
    unsigned char *d = dest;
    const unsigned char *s = src;
    if ((uintptr_t)d > (uintptr_t)s) {
        while (n) {
            --n;
            d[n] = s[n];
        }
    } else if (d != s) {
        for (size_t i = 0; i < n; ++i) d[i] = s[i];
    }
    return dest;
}

/* memset implementation */
void *memset(void *s, int c, size_t n) {
    unsigned char *p = (unsigned char *)s;
    
    while (n--) {
        *p++ = (unsigned char)c;
    }
    
    return s;
}

/* memcmp implementation */
int memcmp(const void *s1, const void *s2, size_t n) {
    const unsigned char *p1 = (const unsigned char *)s1;
    const unsigned char *p2 = (const unsigned char *)s2;
    
    while (n--) {
        if (*p1 != *p2) {
            return *p1 - *p2;
        }
        p1++;
        p2++;
    }
    
    return 0;
}

/* strlen implementation */
size_t strlen(const char *s) {
    size_t len = 0;
    
    while (*s++) {
        len++;
    }
    
    return len;
}

/* strcpy implementation */
char *strcpy(char *dest, const char *src) {
    char *d = dest;
    
    while ((*d++ = *src++)) {
        ;
    }
    
    return dest;
}

/* strncpy implementation */
char *strncpy(char *dest, const char *src, size_t n) {
    char *d = dest;
    
    while (n && *src) { *d++ = *src++; --n; }
    while (n) { *d++ = '\0'; --n; }

    return dest;
}

/* strcmp implementation */
int strcmp(const char *s1, const char *s2) {
    while (*s1 && (*s1 == *s2)) {
        s1++;
        s2++;
    }
    
    return (unsigned char)*s1 - (unsigned char)*s2;
}

/* strncmp implementation */
int strncmp(const char *s1, const char *s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) { ++s1; ++s2; --n; }
    return n ? (unsigned char)*s1 - (unsigned char)*s2 : 0;
}
