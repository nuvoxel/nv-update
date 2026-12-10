#!/bin/sh
# Build Mbed TLS from ESP-IDF's copy, then run test/host_test.c against it with
# a throwaway key and a manifest signed by tools/nv-release.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
: "${IDF_PATH:?set IDF_PATH (source esp-idf/export.sh)}"
work=${TMPDIR:-/tmp}/nv-update-host-test
rm -rf "$work"; mkdir -p "$work"
cp -R "$IDF_PATH/components/mbedtls/mbedtls" "$work/mbedtls"
make -s -C "$work/mbedtls/library" -j8 libmbedcrypto.a >/dev/null
cc -std=c11 -Wall -Wextra -Werror -I"$root/include" -I"$root/src" -I"$work/mbedtls/include" \
   "$here/host_test.c" "$root/src/nv_pure.c" "$work/mbedtls/library/libmbedcrypto.a" -o "$work/host_test"
cd "$work"
head -c 4096 /dev/urandom > app.bin
"$root/tools/nv-release" keygen k1 >/dev/null
"$root/tools/nv-release" keygen k2 >/dev/null
"$root/tools/nv-release" make --out rel --name Test --version 2026.12.10.001 \
    --build image=test-image,chip=ESP32-S3,ota=app.bin >/dev/null
"$root/tools/nv-release" sign --key k1/private.pem rel >/dev/null
"$root/tools/nv-release" verify --pubkey k1/public.pem rel
"$root/tools/nv-release" make --out rel2 --name Test --version 2026.12.10.002 --repo jane/scale \
    --build image=test-image,chip=ESP32-S3,ota=app.bin >/dev/null
"$root/tools/nv-release" sign --key k2/private.pem rel2 >/dev/null
"$root/tools/nv-release" verify --pubkey k2/public.pem --repo jane/scale rel2
if "$root/tools/nv-release" verify --repo bob/scale rel2 >/dev/null; then echo "repo check FAILED"; exit 1; fi
./host_test k1/public.pem rel/manifest.json rel/manifest.json.sig k2/public.pem
