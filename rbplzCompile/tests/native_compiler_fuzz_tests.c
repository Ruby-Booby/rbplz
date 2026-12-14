#include "rbplz_core.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t next_random(uint32_t *state) {
    uint32_t value = *state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    *state = value;
    return value;
}

int main(int argc, char **argv) {
    if (argc != 4) return 2;
    int iterations = atoi(argv[3]);
    if (iterations < 1 || iterations > 100000) return 2;
    static const char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789_()[]<>=+-*/@#$,.\n\t\";";
    static const char seed[] = "work(value) <\n    *(value >> 0) <\n        ret [value, value + 1]\n    > el <\n        ret none\n    >\n>\npr(work(3))\n";
    uint8_t data[4096];
    uint32_t random = 0x5242504cU;
    RbCompileOptions options = { argv[2], 4096, 4096, 64, 16 };
    for (int iteration = 0; iteration < iterations; iteration++) {
        size_t length;
        if ((iteration & 1) == 0) {
            length = (size_t)(next_random(&random) % sizeof(data));
            for (size_t i = 0; i < length; i++) data[i] = (uint8_t)next_random(&random);
        } else {
            length = sizeof(seed) - 1;
            memcpy(data, seed, length);
            unsigned mutations = 1U + next_random(&random) % 16U;
            for (unsigned i = 0; i < mutations; i++) {
                size_t position = next_random(&random) % length;
                data[position] = (uint8_t)alphabet[next_random(&random) % (sizeof(alphabet) - 1)];
            }
        }
        if (!rb_write_file(argv[1], data, length)) return 1;
        RbCompilation compilation = rb_compile_file_with_options(argv[1], &options);
        rb_compilation_free(&compilation);
    }
    remove(argv[1]);
    return 0;
}
