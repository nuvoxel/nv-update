# nv_update — ESP-IDF component. Add this directory to EXTRA_COMPONENT_DIRS,
# or depend on it through the IDF Component Manager (idf_component.yml).
idf_component_register(
    SRCS "src/nv_update.c" "src/nv_release.c" "src/nv_pure.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES app_update esp_app_format
    PRIV_REQUIRES esp_http_client esp-tls mbedtls json esp_timer)
