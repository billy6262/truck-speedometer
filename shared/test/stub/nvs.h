/* Fake NVS, implemented in sim.h. */
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef uint32_t nvs_handle_t;
enum
{
    NVS_READONLY,
    NVS_READWRITE
};
#define ESP_ERR_NVS_NOT_FOUND 0x1102

int nvs_open(const char *ns, int mode, nvs_handle_t *h);
int nvs_get_blob(nvs_handle_t h, const char *key, void *buf, size_t *len);
int nvs_set_blob(nvs_handle_t h, const char *key, const void *buf, size_t len);
int nvs_commit(nvs_handle_t h);
void nvs_close(nvs_handle_t h);
