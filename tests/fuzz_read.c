#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "tabella.h"

/* Plays all frames, of which the first has to be what a reader of still pictures gives. */
static void play(const uint8_t *data, size_t size, const tabella_info *info, const uint8_t *first) {
    const tabella_options options = {.memory = (size_t)1U << 26U};
    const size_t stride = (size_t)info->width * 4U;
    tabella_player *player = NULL;
    if (tabella_player_open(data, size, &options, TABELLA_RGBA, &player) != TABELLA_OK) {
        return;
    }
    uint8_t *shown = malloc(stride * info->height);
    CHECK(shown != NULL);
    tabella_shown s = {0};
    uint32_t frames = 0;
    while (tabella_player_next(player, shown, stride, &s) == TABELLA_OK && !s.is_end) {
        CHECK(s.changed.left + s.changed.width <= info->width && s.changed.top + s.changed.height <= info->height);
        CHECK(frames != 0U || (first != NULL && memcmp(shown, first, stride * info->height) == 0));
        frames += 1U;
    }
    CHECK(frames <= info->frames && (!s.is_end || frames == info->frames));
    free(shown);
    tabella_player_close(player);
}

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
    /* Only a layout with alpha needs the alpha of a lossy file to be whole. */
    CHECK(first == second || (info.is_lossy && info.has_alpha && second == TABELLA_OK));
    for (size_t i = 0; first == TABELLA_OK && i < (size_t)info.width * info.height; ++i) {
        CHECK(a[i * 4U] == b[i * 3U + 2U] && a[i * 4U + 1U] == b[i * 3U + 1U] && a[i * 4U + 2U] == b[i * 3U]);
    }
    play(data, size, &info, a);
    tabella_free(a);
    tabella_free(b);
    return 0;
}
