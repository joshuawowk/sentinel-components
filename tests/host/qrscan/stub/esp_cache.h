#pragma once
#define ESP_CACHE_MSYNC_FLAG_DIR_C2M 0
#define ESP_CACHE_MSYNC_FLAG_UNALIGNED 0
#define esp_cache_msync(p, n, f) ((void)(p), (void)(n))
