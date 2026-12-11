#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *states;
    int64_t *keys;
    int64_t *vals;
    uint64_t len;
    uint64_t cap;
} Map;

static inline uint64_t hash_u64(uint64_t x) {
    x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
    return x ^ (x >> 31);
}

static void map_set(Map *m, int64_t k, int64_t v) {
    if (m->cap == 0 || (m->len + 1) * 10 >= m->cap * 7) {
        uint64_t ncap = (m->cap == 0) ? 16 : m->cap * 2;
        uint8_t *ns = (uint8_t *)calloc(ncap, 1);
        int64_t *nk = (int64_t *)malloc(ncap * sizeof(int64_t));
        int64_t *nv = (int64_t *)malloc(ncap * sizeof(int64_t));
        for (uint64_t i = 0; i < m->cap; i++) {
            if (m->states[i] == 1) {
                uint64_t slot = hash_u64((uint64_t)m->keys[i]) & (ncap - 1);
                while (ns[slot] == 1) slot = (slot + 1) & (ncap - 1);
                ns[slot] = 1; nk[slot] = m->keys[i]; nv[slot] = m->vals[i];
            }
        }
        free(m->states); free(m->keys); free(m->vals);
        m->states = ns; m->keys = nk; m->vals = nv; m->cap = ncap;
    }
    uint64_t idx = hash_u64((uint64_t)k) & (m->cap - 1);
    for (;;) {
        if (m->states[idx] == 0) {
            m->states[idx] = 1; m->keys[idx] = k; m->vals[idx] = v; m->len++;
            return;
        }
        if (m->keys[idx] == k) { m->vals[idx] = v; return; }
        idx = (idx + 1) & (m->cap - 1);
    }
}

static int64_t map_get(const Map *m, int64_t k) {
    uint64_t idx = hash_u64((uint64_t)k) & (m->cap - 1);
    for (uint64_t step = 0; step < m->cap; step++) {
        if (m->states[idx] == 0) return 0;
        if (m->keys[idx] == k) return m->vals[idx];
        idx = (idx + 1) & (m->cap - 1);
    }
    return 0;
}

int main(void) {
    const int64_t N = 150000;
    Map m = {0};
    int64_t k = 1;
    for (int64_t i = 0; i < N; i++) {
        k = (k * 1103515245 + 12345) % 2147483647;
        map_set(&m, k % 100000, i);
    }
    int64_t sum = 0;
    k = 1;
    for (int64_t i = 0; i < N; i++) {
        k = (k * 1103515245 + 12345) % 2147483647;
        sum += map_get(&m, k % 100000);
    }
    printf("%lld\n", (long long)sum);
    free(m.states); free(m.keys); free(m.vals);
    return 0;
}
