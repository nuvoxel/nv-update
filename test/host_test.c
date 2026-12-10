// Host test for nv_pure.c: version ordering and the manifest signature check.
// Run: test/run-host-test.sh (builds Mbed TLS from ESP-IDF's copy, makes a key
// and a signature with the openssl command, and checks this code accepts them).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nv_update_priv.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static unsigned char *slurp(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    if (!f) { perror(p); exit(2); }
    fseek(f, 0, SEEK_END); long z = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(z + 1);
    *n = fread(b, 1, z, f); b[*n] = 0; fclose(f);
    return b;
}

int main(int argc, char **argv)
{
    CHECK(nv_update_version_cmp("2026.12.10.001", "2026.12.10.002") < 0);
    CHECK(nv_update_version_cmp("2026.12.10.010", "2026.12.10.002") > 0);
    CHECK(nv_update_version_cmp("2027.01.01.001", "2026.12.31.999") > 0);
    CHECK(nv_update_version_cmp("2026.12.10.001", "2026.12.10.001") == 0);
    CHECK(nv_update_version_cmp("2026.12.10.001-dev", "2026.12.10.001") == 0);
    CHECK(nv_update_version_cmp("2026.08.24.001FW", "2026.08.24.001") == 0);
    CHECK(nv_update_version_cmp("0.2.0-dev", "2026.12.10.001") < 0);
    CHECK(nv_update_version_cmp("2026.12.10", "2026.12.10.001") < 0);
    CHECK(nv_update_version_cmp("", "2026.12.10.001") < 0);

    if (argc == 5) {   // pubkey.pem manifest.json manifest.json.sig other-pubkey.pem
        size_t kn, mn, sn, on;
        char *key = (char *)slurp(argv[1], &kn);
        unsigned char *man = slurp(argv[2], &mn), *sig = slurp(argv[3], &sn);
        char *other = (char *)slurp(argv[4], &on);
        CHECK(nvu_sig_verify(key, man, mn, sig, sn));
        CHECK(!nvu_sig_verify(other, man, mn, sig, sn));      // wrong key
        man[mn / 2] ^= 1;
        CHECK(!nvu_sig_verify(key, man, mn, sig, sn));        // tampered manifest
        man[mn / 2] ^= 1;
        sig[sn - 1] ^= 1;
        CHECK(!nvu_sig_verify(key, man, mn, sig, sn));        // tampered signature
        CHECK(!nvu_sig_verify("not a key", man, mn, sig, sn));
    } else {
        printf("signature checks skipped (no files given)\n");
    }
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
