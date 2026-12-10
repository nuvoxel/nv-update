// nv_update internals shared between nv_update.c and nv_release.c.
// Copyright 2026 NuVoxel LLC. Licensed under the Apache License, Version 2.0.
#pragma once
#include "nv_update.h"

extern nv_update_config_t g_nvu_cfg;

void nvu_status(nv_update_state_t st, int pct, const char *msg);
void nvu_fail(nv_update_err_t *err, const char *code, const char *fmt, const char *arg);

// Verify a DER ECDSA P-256 signature over data with a PEM public key.
// "owner/repo" from "https://github.com/owner/repo/releases[/...]"; false if not GitHub.
bool nvu_repo_from_base(const char *base, char *out, size_t n);
// Release tags named in a GitHub releases Atom feed ("…/releases/tag/<tag>"), in
// feed order (newest first), without repeats. Returns how many were found.
int nvu_atom_tags(const char *xml, char tags[][40], int max);
// Which signature counts, given the repository the device reads from (cfg_repo),
// the repository the signed manifest names (NULL if none), and which keys
// verified. *why gets a short reason when a good signature is set aside.
nv_signer_t nvu_decide_signer(const char *cfg_repo, const char *manifest_repo,
                              bool nuvoxel_ok, bool maker_ok, const char **why);
bool nvu_sig_verify(const char *pem, const uint8_t *data, size_t n, const uint8_t *sig, size_t sig_n);
