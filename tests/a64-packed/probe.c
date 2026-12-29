/* Compile with -O2 and -O3, run, and inspect with -S --emit-ir. */
#define KEEP __attribute__((noinline))
#define BYTE(p,i) (((p)[(i) >> 2] >> (((i) & 3) << 3)) & 255u)

KEEP unsigned packed32(const unsigned *p, unsigned i) { return BYTE(p, i); }
KEEP unsigned packed64(const unsigned *p, unsigned long i) { return BYTE(p, i); }
KEEP unsigned device(const volatile unsigned *p, unsigned i) { return BYTE(p, i); }
KEEP unsigned atomic_word(unsigned *p, unsigned i) {
    unsigned v = __atomic_load_n(p + (i >> 2), __ATOMIC_RELAXED);
    return (v >> ((i & 3) * 8)) & 255u;
}
KEEP unsigned shared(unsigned *p, unsigned i) {
    unsigned v = p[i >> 2];
    return v ^ ((v >> ((i & 3) * 8)) & 255u);
}
KEEP unsigned mismatch(unsigned *p, unsigned i, unsigned j) {
    return (p[i >> 2] >> ((j & 3) * 8)) & 255u;
}
KEEP unsigned shared_shift(const unsigned *p, unsigned i) {
    unsigned v = p[i >> 2] >> ((i & 3) * 8);
    return (v & 255u) + (v >> 8);
}
KEEP unsigned wrong_scale(const unsigned *p, unsigned i) {
    return (p[i >> 2] >> ((i & 3) * 4)) & 255u;
}
KEEP unsigned old_value(unsigned *p, unsigned i, unsigned *out) {
    unsigned v = p[i >> 2];
    *out = 0;
    return (v >> ((i & 3) * 8)) & 255u;
}

int main(int argc, char **argv) {
    unsigned words[1024], state = argc;
    unsigned char *p = (unsigned char *)words;
    for (unsigned j = 0; j < 1024; ++j) {
        state = state * 1664525u + 1013904223u;
        words[j] = state;
    }
    for (unsigned i = 0; i < sizeof(words); ++i) {
        unsigned expected = p[i], value = words[i >> 2];
        if (packed32(words, i) != expected || packed64(words, i) != expected) return 1;
        if (device(words, i) != expected || atomic_word(words, i) != expected) return 2;
        if (shared(words, i) != (value ^ expected)) return 3;
        if (mismatch(words, i, i ^ 3) != p[i ^ 3]) return 4;
        unsigned shifted = value >> ((i & 3) * 8);
        if (shared_shift(words, i) != expected + (shifted >> 8)) return 6;
        if (wrong_scale(words, i) != ((value >> ((i & 3) * 4)) & 255u)) return 7;
        if (old_value(words, i, words + (i >> 2)) != expected || words[i >> 2]) return 5;
        words[i >> 2] = value;
    }
    return 0;
}
