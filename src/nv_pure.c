// nv_update — the parts with no ESP-IDF dependency, so they can be tested on a
// host: version ordering and the manifest signature check.
// Copyright 2026 NuVoxel LLC. Licensed under the Apache License, Version 2.0.
#include <ctype.h>
#include <stdio.h>
#include <strings.h>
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


bool nvu_repo_from_base(const char *base, char *out, size_t n)
{
    static const char pre[] = "https://github.com/";
    if (!base || strncasecmp(base, pre, sizeof(pre) - 1)) return false;
    const char *o = base + sizeof(pre) - 1;
    const char *s1 = strchr(o, '/');
    if (!s1 || s1 == o) return false;
    const char *s2 = strchr(s1 + 1, '/');
    size_t k = s2 ? (size_t)(s2 - o) : strlen(o);
    if (k == (size_t)(s1 - o) + 1 || k + 1 > n) return false;
    memcpy(out, o, k);
    out[k] = 0;
    return true;
}

static bool owner_is(const char *repo, const char *owner)
{
    size_t k = strlen(owner);
    return repo && !strncasecmp(repo, owner, k) && repo[k] == '/';
}

nv_signer_t nvu_decide_signer(const char *cfg_repo, const char *manifest_repo,
                              bool nuvoxel_ok, bool maker_ok, const char **why)
{
    const char *w = NULL;
    nv_signer_t s = NV_SIGNER_NONE;
    // A manifest that names another repository was copied: no signature on it counts.
    bool same = manifest_repo && cfg_repo && !strcasecmp(manifest_repo, cfg_repo);
    bool other = manifest_repo && !same;
    if (other) {
        if (nuvoxel_ok || maker_ok) w = "the signed manifest names another repository";
    } else if (nuvoxel_ok) {
        // NuVoxel's key speaks only for NuVoxel's repositories. Manifests from before
        // nuvoxel.repo existed (2026.12.10 and earlier) name none; they still count.
        if (owner_is(cfg_repo, "nuvoxel")) s = NV_SIGNER_NUVOXEL;
        else w = "NuVoxel's key does not sign this repository";
    }
    if (s == NV_SIGNER_NONE && !other && maker_ok) {
        // A maker's key counts only when the manifest says which repository it is for.
        if (same) { s = NV_SIGNER_MAKER; w = NULL; }
        else if (!w) w = "a community manifest must name its repository";
    }
    if (why) *why = w;
    return s;
}

const char *nv_update_signer_label(nv_signer_t s, const char *repo, char *buf, size_t n)
{
    if (s == NV_SIGNER_NUVOXEL) snprintf(buf, n, "NuVoxel");
    else if (s == NV_SIGNER_MAKER) snprintf(buf, n, "Community, signed by %s", repo && *repo ? repo : "its maker");
    else snprintf(buf, n, "Unsigned");
    return buf;
}

int nvu_atom_tags(const char *xml, char tags[][40], int max)
{
    static const char key[] = "/releases/tag/";
    int n = 0;
    for (const char *p = xml; n < max && (p = strstr(p, key)); ) {
        p += sizeof(key) - 1;
        size_t len = 0;
        while (p[len] && p[len] != '"' && p[len] != '<' && p[len] != '\'' && p[len] != '/' && !isspace((unsigned char)p[len])) len++;
        if (len == 0 || len >= 40) continue;
        char t[40];
        memcpy(t, p, len); t[len] = 0;
        bool dup = false;
        for (int i = 0; i < n && !dup; i++) dup = !strcmp(tags[i], t);
        if (!dup) strcpy(tags[n++], t);
    }
    return n;
}

