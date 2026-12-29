#include <stdlib.h>

#include "check.h"
#include "webptrial.h"

/* For clang's libFuzzer: anything may be read, and whatever is read has to be the same in another layout. */
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    webptrial_info info;
    if (webptrial_read_info(data, size, &info) != WEBPTRIAL_OK || (uint64_t)info.width * info.height > 1U << 18U) {
        return 0;
    }
    const webptrial_options options = {.memory = (size_t)1U << 26U};
    uint8_t *a = NULL;
    uint8_t *b = NULL;
    const webptrial_status first = webptrial_read_new(data, size, &options, WEBPTRIAL_RGBA, &a, NULL);
    const webptrial_status second = webptrial_read_new(data, size, &options, WEBPTRIAL_BGR, &b, NULL);
    CHECK(first == second);
    for (size_t i = 0; first == WEBPTRIAL_OK && i < (size_t)info.width * info.height; ++i) {
        CHECK(a[i * 4U] == b[i * 3U + 2U] && a[i * 4U + 1U] == b[i * 3U + 1U] && a[i * 4U + 2U] == b[i * 3U]);
    }
    webptrial_free(a);
    webptrial_free(b);
    return 0;
}
