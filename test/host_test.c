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

    // Release tags from a GitHub Atom feed: newest first, no repeats.
    {
        char t[4][40];
        const char *feed = "<feed><link href=\"https://github.com/a/b/releases\"/>"
            "<entry><link type=\"text/html\" href=\"https://github.com/a/b/releases/tag/v2026.12.10.004\"/>"
            "<id>tag:github.com,2008:Repository/1/v2026.12.10.004</id></entry>"
            "<entry><link href=\"https://github.com/a/b/releases/tag/v2026.12.10.003\"/></entry>"
            "<entry><link href=\"https://github.com/a/b/releases/tag/v2026.12.10.004\"/></entry></feed>";
        CHECK(nvu_atom_tags(feed, t, 4) == 2);
        CHECK(!strcmp(t[0], "v2026.12.10.004") && !strcmp(t[1], "v2026.12.10.003"));
        CHECK(nvu_atom_tags(feed, t, 1) == 1);
        CHECK(nvu_atom_tags("<feed/>", t, 4) == 0);
    }

    // Repository from the release base.
    char r[80];
    CHECK(nvu_repo_from_base("https://github.com/nuvoxel/panel/releases", r, sizeof(r)) && !strcmp(r, "nuvoxel/panel"));
    CHECK(nvu_repo_from_base("https://github.com/Jane-D/spool.scale/releases/", r, sizeof(r)) && !strcmp(r, "Jane-D/spool.scale"));
    CHECK(nvu_repo_from_base("https://github.com/a/b", r, sizeof(r)) && !strcmp(r, "a/b"));
    CHECK(!nvu_repo_from_base("https://example.com/a/b/releases", r, sizeof(r)));
    CHECK(!nvu_repo_from_base("https://github.com/onlyowner", r, sizeof(r)));
    CHECK(!nvu_repo_from_base("https://github.com/a//releases", r, sizeof(r)));
    CHECK(!nvu_repo_from_base(NULL, r, sizeof(r)));

    // Who signed it. (cfg_repo, manifest repo, NuVoxel key ok, maker key ok)
    const char *why;
    CHECK(nvu_decide_signer("nuvoxel/panel", NULL, true, false, &why) == NV_SIGNER_NUVOXEL && !why);       // old manifests
    CHECK(nvu_decide_signer("nuvoxel/panel", "nuvoxel/panel", true, false, &why) == NV_SIGNER_NUVOXEL);
    CHECK(nvu_decide_signer("NuVoxel/MMKeypad", "nuvoxel/mmkeypad", true, false, &why) == NV_SIGNER_NUVOXEL); // gitleaks:allow (a sample repository name)
    CHECK(nvu_decide_signer("nuvoxel/panel", "nuvoxel/MMKeypad", true, false, &why) == NV_SIGNER_NONE && why); // copied
    CHECK(nvu_decide_signer("jane/scale", NULL, true, false, &why) == NV_SIGNER_NONE && why);       // our key, their repo
    CHECK(nvu_decide_signer("jane/scale", "jane/scale", true, false, &why) == NV_SIGNER_NONE && why);
    CHECK(nvu_decide_signer("nuvoxelx/panel", NULL, true, false, &why) == NV_SIGNER_NONE);        // owner prefix only
    CHECK(nvu_decide_signer("jane/scale", "jane/scale", false, true, &why) == NV_SIGNER_MAKER && !why);
    CHECK(nvu_decide_signer("jane/scale", "Jane/Scale", false, true, &why) == NV_SIGNER_MAKER);
    CHECK(nvu_decide_signer("jane/scale", NULL, false, true, &why) == NV_SIGNER_NONE && why);       // must name its repo
    CHECK(nvu_decide_signer("jane/scale", "bob/scale", false, true, &why) == NV_SIGNER_NONE && why); // copied
    CHECK(nvu_decide_signer("nuvoxel/panel", "nuvoxel/panel", false, true, &why) == NV_SIGNER_MAKER);
    CHECK(nvu_decide_signer("jane/scale", "jane/scale", false, false, &why) == NV_SIGNER_NONE && !why);
    CHECK(nvu_decide_signer(NULL, "jane/scale", false, true, &why) == NV_SIGNER_NONE);
    char lb[112];
    CHECK(!strcmp(nv_update_signer_label(NV_SIGNER_NUVOXEL, "nuvoxel/panel", lb, sizeof(lb)), "NuVoxel"));
    CHECK(!strcmp(nv_update_signer_label(NV_SIGNER_MAKER, "jane/scale", lb, sizeof(lb)), "Community, signed by jane/scale"));
    CHECK(!strcmp(nv_update_signer_label(NV_SIGNER_NONE, "jane/scale", lb, sizeof(lb)), "Unsigned"));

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
