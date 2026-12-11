#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int64_t total = 0;
    for (int32_t it = 0; it < 30000; it++) {
        size_t cap = 8, len = 0;
        int32_t *tmp = (int32_t *)malloc(cap * sizeof(int32_t));
        for (int32_t j = 0; j < 64; j++) {
            if (len == cap) {
                cap *= 2;
                tmp = (int32_t *)realloc(tmp, cap * sizeof(int32_t));
            }
            tmp[len++] = it + j;
        }
        char *tag = (char *)malloc(64);
        int n = snprintf(tag, 64, "iter=%d:last=%d", it, tmp[63]);
        total += (int64_t)tmp[0] + (int64_t)tmp[63] + (int64_t)n;
        free(tag);
        free(tmp);
    }
    printf("%lld\n", (long long)total);
    return 0;
}
