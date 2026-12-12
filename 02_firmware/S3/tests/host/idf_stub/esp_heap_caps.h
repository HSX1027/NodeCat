#pragma once
/*
 * Host shim for esp_heap_caps.h.
 *
 * WHY. hal_bridge.cpp allocates the UI canvas (about 402 KB) and the JPEG scratch
 * buffer from PSRAM with heap_caps_malloc(..., MALLOC_CAP_SPIRAM). The host has no
 * PSRAM and no IDF heap, so those headers do not exist here.
 *
 * WHAT THIS DOES, AND THE ONE THING IT MUST NOT DO. On the host the caps are
 * ignored and plain calloc/malloc is used, which keeps the ALLOCATION semantics
 * (a non-null pointer on success, NULL on failure) identical. That matters:
 * hal_ui_begin() treats a NULL result as "PSRAM is unavailable" and refuses to
 * start the UI -- so a shim that always succeeded would silently turn a real
 * failure path into an untestable one, and a shim that always failed would make
 * every canvas-dependent test vacuous.
 *
 * ⚠️ What it does NOT verify: whether the real device actually gets its
 *    allocation from PSRAM. That is a linker/config fact (CONFIG_SPIRAM_*), not
 *    something a host shim can answer. See 00_charter/真机首次上电runbook.md
 *    section 1.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#define MALLOC_CAP_SPIRAM    (1 << 10)
#define MALLOC_CAP_INTERNAL  (1 << 11)
#define MALLOC_CAP_8BIT      (1 << 2)
#define MALLOC_CAP_DEFAULT   (1 << 12)

#ifdef __cplusplus
extern "C" {
#endif

static inline void* heap_caps_malloc(size_t size, uint32_t caps) {
  (void)caps;
  /* calloc, not malloc: the product relies on the canvas starting zeroed
   * (hal_ui_begin clears it), and the real heap_caps_malloc also returns
   * zeroed PSRAM on this target. Matching that avoids a class of
   * "works on host, garbage on device" differences. */
  return calloc(1, size ? size : 1);
}

static inline void* heap_caps_calloc(size_t n, size_t size, uint32_t caps) {
  (void)caps;
  return calloc(n ? n : 1, size ? size : 1);
}

static inline void heap_caps_free(void* p) { free(p); }

static inline size_t heap_caps_get_free_size(uint32_t caps) {
  (void)caps;
  return 4u * 1024u * 1024u;   /* 4 MB: a plausible PSRAM figure, and non-zero so
                                * "no PSRAM" checks do not trip on the host. */
}

static inline size_t heap_caps_get_largest_free_block(uint32_t caps) {
  (void)caps;
  return 4u * 1024u * 1024u;
}

static inline void* heap_caps_realloc(void* p, size_t size, uint32_t caps) {
  (void)caps;
  return realloc(p, size ? size : 1);
}

#ifdef __cplusplus
}
#endif
