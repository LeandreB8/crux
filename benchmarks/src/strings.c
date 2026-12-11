#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    int64_t total = 0;
    for (int32_t i = 0; i < 50000; i++) {
        const char *line = "  12,34,56,78,90  ";
        size_t start = 0, end = strlen(line);
        while (start < end && line[start] == ' ') start++;
        while (end > start && line[end - 1] == ' ') end--;
        char *buf = (char *)malloc(end - start + 1);
        memcpy(buf, line + start, end - start);
        buf[end - start] = '\0';
        char *p = buf;
        while (*p) {
            char *comma = strchr(p, ',');
            if (comma) *comma = '\0';
            total += strtol(p, NULL, 10);
            if (!comma) break;
            p = comma + 1;
        }
        free(buf);
    }
    printf("%lld\n", (long long)total);
    return 0;
}
