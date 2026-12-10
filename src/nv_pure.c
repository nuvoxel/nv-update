// nv_update — the parts with no ESP-IDF dependency, so they can be tested on a
// host: version ordering and the manifest signature check.
// Copyright 2026 NuVoxel LLC. Licensed under the Apache License, Version 2.0.
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "nv_update_priv.h"

int nv_update_version_cmp(const char *a, const char *b)
{
    // Field by field, numerically; stop at the first character that is neither
    // a digit nor '.', so "2026.12.10.001-dev" compares as "2026.12.10.001".
    // Old semver-style versions ("0.2.0") sort before any date version.
    a = a ? a : ""; b = b ? b : "";
    for (;;) {
        bool ad = isdigit((unsigned char)*a), bd = isdigit((unsigned char)*b);
        if (!ad && !bd) return 0;
        if (!ad) return -1;
        if (!bd) return 1;
        unsigned long x = strtoul(a, (char **)&a, 10);
        unsigned long y = strtoul(b, (char **)&b, 10);
        if (x != y) return x < y ? -1 : 1;
        if (*a == '.') a++;
        if (*b == '.') b++;
    }
}

bool nvu_sig_verify(const char *pem, const uint8_t *data, size_t n, const uint8_t *sig, size_t sig_n)
{
    uint8_t hash[32];
    mbedtls_sha256(data, n, hash, 0);
    mbedtls_pk_context pk;
    mbedtls_pk_init(&pk);
    bool ok = mbedtls_pk_parse_public_key(&pk, (const unsigned char *)pem, strlen(pem) + 1) == 0
           && mbedtls_pk_can_do(&pk, MBEDTLS_PK_ECKEY)
           && mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA256, hash, sizeof(hash), sig, sig_n) == 0;
    mbedtls_pk_free(&pk);
    return ok;
}

