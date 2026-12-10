// nv_update internals shared between nv_update.c and nv_release.c.
// Copyright 2026 NuVoxel LLC. Licensed under the Apache License, Version 2.0.
#pragma once
#include "nv_update.h"

extern nv_update_config_t g_nvu_cfg;

void nvu_status(nv_update_state_t st, int pct, const char *msg);
void nvu_fail(nv_update_err_t *err, const char *code, const char *fmt, const char *arg);

// Verify a DER ECDSA P-256 signature over data with a PEM public key.
bool nvu_sig_verify(const char *pem, const uint8_t *data, size_t n, const uint8_t *sig, size_t sig_n);
