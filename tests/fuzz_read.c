#include <stdlib.h>

#include "check.h"
#include "tabella.h"

/* For clang's libFuzzer: anything may be read, and whatever is read has to be the same in another layout. */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    tabella_info info;
    tabella_extras *extras = NULL;
    if (tabella_read_extras(data, size, NULL, &extras) == TABELLA_OK) {
        CHECK(extras->icc_size + extras->exif_size + extras->xmp_size < size);
    }
    tabella_free(extras);
    if (tabella_read_info(data, size, &info) != TABELLA_OK || (uint64_t)info.width * info.height > 1U << 18U) {
        return 0;
    }
    const tabella_options options = {.memory = (size_t)1U << 26U};
    uint8_t *a = NULL;
    uint8_t *b = NULL;
    const tabella_status first = tabella_read_new(data, size, &options, TABELLA_RGBA, &a, NULL);
    const tabella_status second = tabella_read_new(data, size, &options, TABELLA_BGR, &b, NULL);
    CHECK(first == second);
    for (size_t i = 0; first == TABELLA_OK && i < (size_t)info.width * info.height; ++i) {
        CHECK(a[i * 4U] == b[i * 3U + 2U] && a[i * 4U + 1U] == b[i * 3U + 1U] && a[i * 4U + 2U] == b[i * 3U]);
    }
    tabella_free(a);
    tabella_free(b);
    return 0;
}
