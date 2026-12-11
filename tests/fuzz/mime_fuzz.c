#include "network.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size > 65536) return 0;
    char *input = malloc(size + 1);
    if (!input) return 0;
    memcpy(input, data, size); input[size] = '\0';
    char output[8192], filename[256];
    size_t used = network_extract_text_body(input, size, output, sizeof(output));
    assert(used < sizeof(output));
    used = network_html_to_text(input, size, output, sizeof(output));
    assert(used < sizeof(output));
    (void)network_decode_mime_filename(input, input, filename, sizeof(filename));
    free(input);
    return 0;
}

#ifdef MAILCLI_FUZZ_STANDALONE
/* Fixed seed permits reproducing every mutation without libFuzzer installed. */
static uint32_t rng = 0x4d434c49;
static uint32_t next_random(void)
{
    rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
    return rng;
}
int main(int argc, char **argv)
{
    unsigned char input[65536], mutated[65536];
    size_t runs = 0;
    for (int a = 1; a < argc; ++a) {
        FILE *file = fopen(argv[a], "rb");
        assert(file);
        size_t length = fread(input, 1, sizeof(input), file);
        assert(!ferror(file)); fclose(file);
        LLVMFuzzerTestOneInput(input, length); runs++;
        for (size_t i = 0; i < 2000; ++i) {
            memcpy(mutated, input, length);
            size_t n = length;
            if (i % 3 == 0) n = length ? next_random() % (length + 1) : 0;
            for (size_t j = 0; j < 1 + i % 16; ++j)
                if (n) mutated[next_random() % n] = (unsigned char)next_random();
            LLVMFuzzerTestOneInput(mutated, n); runs++;
        }
    }
    printf("MIME deterministic mutation smoke test passed: %zu inputs\n", runs);
    return argc > 1 ? 0 : 1;
}
#endif
