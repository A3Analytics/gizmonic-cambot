/* Where esp-dl puts its memory.
 *
 * esp-dl allocates model parameters, module objects and tensors through
 * dl::tool::malloc_aligned() and dl::tool::calloc_aligned(), mostly with
 * MALLOC_CAP_DEFAULT. On the ESP32-S3 the allocator serves DEFAULT from
 * internal RAM until it is full and only then from PSRAM, so a model larger
 * than the small msr+mnp pair takes all internal RAM; SD DMA and Wi-Fi then
 * fail and the firmware aborts.
 *
 * The linker wraps both functions (see CMakeLists.txt) so a request that does
 * not ask for internal or DMA memory is served from PSRAM first, falling back
 * to the original caps. Requests that name MALLOC_CAP_INTERNAL or
 * MALLOC_CAP_DMA pass through unchanged. No esp-dl source is modified, so the
 * managed component still matches its published checksum.
 */

#include <stddef.h>
#include <stdint.h>

#include "esp_heap_caps.h"

/* dl::tool::malloc_aligned(size_t, uint32_t) and
 * dl::tool::calloc_aligned(size_t, size_t, uint32_t), by mangled name. */
void *__real__ZN2dl4tool14malloc_alignedEjm(size_t size, uint32_t caps);
void *__real__ZN2dl4tool14calloc_alignedEjjm(size_t n, size_t size, uint32_t caps);

static uint32_t prefer_psram(uint32_t caps) {
    if (caps & (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_SPIRAM)) {
        return 0; /* the caller chose; respect it */
    }
    return (caps & ~MALLOC_CAP_DEFAULT) | MALLOC_CAP_SPIRAM;
}

void *__wrap__ZN2dl4tool14malloc_alignedEjm(size_t size, uint32_t caps) {
    uint32_t psram = prefer_psram(caps);
    void *p = psram && heap_caps_get_largest_free_block(psram) >= size
                  ? __real__ZN2dl4tool14malloc_alignedEjm(size, psram)
                  : NULL;
    return p ? p : __real__ZN2dl4tool14malloc_alignedEjm(size, caps);
}

void *__wrap__ZN2dl4tool14calloc_alignedEjjm(size_t n, size_t size, uint32_t caps) {
    uint32_t psram = prefer_psram(caps);
    void *p = psram && heap_caps_get_largest_free_block(psram) >= n * size
                  ? __real__ZN2dl4tool14calloc_alignedEjjm(n, size, psram)
                  : NULL;
    return p ? p : __real__ZN2dl4tool14calloc_alignedEjjm(n, size, caps);
}
