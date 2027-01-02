#pragma once
#include <stddef.h>
#define MALLOC_CAP_SPIRAM 0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_8BIT 0
void *heap_caps_aligned_alloc(size_t align, size_t n, int caps);
void *heap_caps_calloc(size_t n, size_t size, int caps);
void heap_caps_free(void *p);
#define heap_caps_get_free_size(c) 1000000u
#define heap_caps_get_largest_free_block(c) 1000000u
