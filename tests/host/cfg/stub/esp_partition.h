#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef struct { uint32_t size; } esp_partition_t;
#define ESP_PARTITION_TYPE_DATA 1
#define ESP_PARTITION_SUBTYPE_ANY 0xff
/* No shared settings partition on the host. */
#define esp_partition_find_first(t, s, l) ((const esp_partition_t *)NULL)
#define esp_partition_read(p, o, d, n) ((void)(p), (void)(o), (void)(d), (void)(n), ESP_FAIL)
