#include "lossy_alpha.h"

#include <string.h>

#include "read.h"

enum {
    TELL = 16, /* rows */
};

typedef enum filter {
    FILTER_NONE = 0,
    FILTER_LEFT,
    FILTER_ABOVE,
    FILTER_SLOPE,
} filter;

static uint8_t byte_of(int32_t value) {
    return (uint8_t)((value < 0) ? 0 : (value > 255) ? 255 : value);
}

/* Adds to each value what it was guessed from. above is null for the first row. */
static void restore_row(filter how, uint32_t width, const uint8_t *above, uint8_t *row) {
    if (how == FILTER_NONE) {
        return;
    }
    if (how == FILTER_ABOVE && above != NULL) {
        for (uint32_t x = 0; x < width; ++x) {
            row[x] = (uint8_t)(row[x] + above[x]);
        }
        return;
    }
    uint32_t left = (above != NULL) ? above[0] : 0U;
    row[0] = (uint8_t)(row[0] + left);
    left = row[0];
    for (uint32_t x = 1; x < width; ++x) {
        const bool is_slope = how == FILTER_SLOPE && above != NULL;
        const uint32_t guess = is_slope ? byte_of((int32_t)left + above[x] - above[x - 1U]) : left;
        left = (row[x] + guess) & 255U;
        row[x] = (uint8_t)left;
    }
}

tab_result tab_lossy_read_alpha(const uint8_t *data, size_t size, uint32_t width, uint32_t height, size_t memory,
                                uint8_t *out, tab_rows_done tell, void *context) {
    if (size == 0U) {
        return TAB_BROKEN;
    }
    const uint32_t way = data[0] & 3U;
    const filter how = (filter)(data[0] >> 2U & 3U);
    const size_t count = (size_t)width * height;
    if (way == 0U) {
        if (size - 1U < count) {
            return TAB_BROKEN;
        }
        memcpy(out, data + 1, count);
    } else {
        const tab_result result =
            (way == 1U) ? tab_read_greens(data + 1, size - 1U, width, height, memory, out) : TAB_BROKEN;
        if (result != TAB_FINE) {
            return result;
        }
    }
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t *row = out + (size_t)y * width;
        restore_row(how, width, (y > 0U) ? row - width : NULL, row);
        if (y % TELL == TELL - 1U || y + 1U == height) {
            tell(context, y + 1U);
        }
    }
    return TAB_FINE;
}
