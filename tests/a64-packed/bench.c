#include <stdio.h>
#include <time.h>
#define KEEP __attribute__((noinline))
#define BYTE(p,i) (((p)[(i) >> 2] >> (((i) & 3) << 3)) & 255u)
static unsigned data[4096], offsets[16384];
static volatile unsigned token;

static unsigned long long now(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return t.tv_sec * 1000000000ull + t.tv_nsec;
}
KEEP unsigned gather(const unsigned *p, const unsigned *indices, unsigned n) {
    unsigned s = 0;
    for (unsigned j = 0; j < n; ++j) {
        unsigned i = indices[j];
        s += BYTE(p, i);
    }
    return s;
}
KEEP unsigned chain(const unsigned *p, unsigned i, unsigned n) {
    for (unsigned j = 0; j < n; ++j)
        i = (i * 13 + BYTE(p, i)) & 16383u;
    return i;
}
KEEP unsigned reference(const unsigned *p, const unsigned *indices, unsigned n) {
    unsigned s = 0;
    for (unsigned j = 0; j < n; ++j) s += ((const unsigned char *)p)[indices[j]];
    return s;
}

#define RUN(name, count, expr) do { \
    unsigned sum = 0; \
    unsigned long long start = now(); \
    for (unsigned r = 0; r < (count); ++r) { \
        token = r; \
        sum += (expr); \
    } \
    unsigned long long end = now(); \
    if (!start || end <= start) return 8; \
    printf("%s %llu %u\n", name, end - start, sum); \
} while(0)

int main(int argc, char **argv) {
    unsigned state = argc;
    for (unsigned j = 0; j < 4096; ++j) data[j] = state = state * 1664525u + 1013904223u;
    for (unsigned j = 0; j < 16384; ++j) {
        state = state * 1664525u + 1013904223u;
        offsets[j] = state >> 18;
    }
    if (gather(data,offsets,16384) != reference(data,offsets,16384)) return 1;
    RUN("gather", 4096, gather(data,offsets,16384 - (token & 1)));
    RUN("reference", 4096, reference(data,offsets,16384 - (token & 1)));
    RUN("chain", 1024, chain(data,token,16384));
    return 0;
}
