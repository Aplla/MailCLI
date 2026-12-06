#define _POSIX_C_SOURCE 200809L
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/opensslv.h>

#include <stdio.h>
#include <time.h>

static double elapsed_seconds(const struct timespec *start, const struct timespec *end)
{
    return (double)(end->tv_sec - start->tv_sec) +
        (double)(end->tv_nsec - start->tv_nsec) / 1000000000.0;
}

static int benchmark(unsigned iterations)
{
    static const char passphrase[] = "benchmark-only-no-user-data";
    static const unsigned char salt[] = "mailcli-kdf-test";
    unsigned char key[32];
    double samples[3];
    for (size_t i = 0; i < 3; ++i) {
        struct timespec start, end;
        if (clock_gettime(CLOCK_MONOTONIC, &start) != 0 ||
            PKCS5_PBKDF2_HMAC(passphrase, (int)(sizeof(passphrase) - 1), salt,
                (int)(sizeof(salt) - 1), (int)iterations, EVP_sha256(), (int)sizeof(key), key) != 1 ||
            clock_gettime(CLOCK_MONOTONIC, &end) != 0) {
            OPENSSL_cleanse(key, sizeof(key));
            return -1;
        }
        samples[i] = elapsed_seconds(&start, &end);
    }
    if (samples[0] > samples[1]) { double tmp = samples[0]; samples[0] = samples[1]; samples[1] = tmp; }
    if (samples[1] > samples[2]) { double tmp = samples[1]; samples[1] = samples[2]; samples[2] = tmp; }
    if (samples[0] > samples[1]) { double tmp = samples[0]; samples[0] = samples[1]; samples[1] = tmp; }
    printf("PBKDF2-HMAC-SHA256 %u iterations: median %.3f s (3 runs)\n",
        iterations, samples[1]);
    OPENSSL_cleanse(key, sizeof(key));
    return 0;
}

int main(void)
{
    printf("OpenSSL %s; benchmark uses synthetic inputs only\n", OPENSSL_VERSION_TEXT);
    if (benchmark(310000U) != 0 || benchmark(600000U) != 0) {
        fputs("PBKDF2 benchmark failed\n", stderr);
        return 1;
    }
    return 0;
}
