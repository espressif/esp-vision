/*
 * SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include "ocr_kernel.h"
#include "evl_utf8.h"
#include <math.h>
#include <string.h>

typedef struct {
    uint32_t parent, x0, y0, x1, y1, pixels;
    float score;
    bool used, active;
} component_t;

size_t evl_ocr_scratch_size(uint32_t width)
{
    return 2 * (size_t)width * sizeof(uint32_t) + (2 * (size_t)width + 1) * sizeof(component_t);
}
bool evl_ocr_scratch_size_checked(uint32_t width, size_t *out)
{
    if (!out || !width || width > (UINT32_MAX - 1) / 2) {
        return false;
    }
    size_t twice = (size_t)width * 2;
    if (twice > SIZE_MAX / sizeof(uint32_t) || twice + 1 > SIZE_MAX / sizeof(component_t)) {
        return false;
    }
    size_t rows = twice * sizeof(uint32_t), components = (twice + 1) * sizeof(component_t);
    if (rows > SIZE_MAX - components) {
        return false;
    }
    *out = rows + components;
    return true;
}
static uint32_t root(component_t *components, uint32_t label)
{
    uint32_t current = label;
    while (components[current].parent != current) {
        current = components[current].parent;
    }
    while (label != current) {
        uint32_t next = components[label].parent;
        components[label].parent = current;
        label = next;
    }
    return current;
}
static void emit(component_t *c, uint32_t width, uint32_t height, float threshold,
                 float expansion, evl_ocr_region_fn callback, void *user)
{
    float w = c->x1 - c->x0 + 1, h = c->y1 - c->y0 + 1;
    float score = c->score / c->pixels;
    if (w < 3 || h < 3 || score < threshold) {
        return;
    }
    float pad = w * h * expansion / (2 * (w + h));
    float x0 = fmaxf(0, c->x0 - pad), y0 = fmaxf(0, c->y0 - pad);
    float x1 = fminf(width, c->x1 + 1 + pad), y1 = fminf(height, c->y1 + 1 + pad);
    callback(user, x0 / width, y0 / height, x1 / width, y1 / height, score);
}

bool evl_ocr_regions(const int8_t *data, uint32_t width, uint32_t height,
                     float scale, float threshold, float score, float expansion,
                     void *scratch, evl_ocr_region_fn callback, void *user)
{
    size_t scratch_bytes;
    if (!height || height == UINT32_MAX || (uint64_t)width * height > UINT32_MAX || !scratch ||
            !evl_ocr_scratch_size_checked(width, &scratch_bytes)) {
        return false;
    }
    memset(scratch, 0, scratch_bytes);
    uint32_t *previous = scratch, *current = previous + width;
    component_t *components = (component_t *)(current + width);
    // Streaming connected components need O(width) scratch, not an image-sized
    // flood-fill stack. Finalize a component when it leaves the current row.
    for (uint32_t y = 0; y <= height; ++y) {
        uint32_t free_label = 1;
        memset(current, 0, width * sizeof(*current));
        for (uint32_t i = 1; i <= 2 * width; ++i) {
            components[i].active = false;
        }
        for (uint32_t x = 0; y < height && x < width; ++x) {
            float value = data[(size_t)y * width + x] * scale;
            if (value <= threshold) {
                continue;
            }
            uint32_t left = x ? current[x - 1] : 0, above = previous[x];
            if (left) {
                left = root(components, left);
            }
            if (above) {
                above = root(components, above);
            }
            uint32_t label = left ? left : above;
            if (!label) {
                while (free_label <= 2 * width && components[free_label].used) {
                    ++free_label;
                }
                if (free_label > 2 * width) {
                    return false;
                }
                label = free_label++;
                components[label] = (component_t) {
                    .parent = label, .x0 = x, .y0 = y, .x1 = x, .y1 = y, .used = true
                };
            }
            if (left && above && left != above) {
                component_t *a = &components[left], *b = &components[above];
                a->x0 = a->x0 < b->x0 ? a->x0 : b->x0;
                a->y0 = a->y0 < b->y0 ? a->y0 : b->y0;
                a->x1 = a->x1 > b->x1 ? a->x1 : b->x1;
                a->y1 = a->y1 > b->y1 ? a->y1 : b->y1;
                a->pixels += b->pixels;
                a->score += b->score;
                b->parent = left;
            }
            component_t *c = &components[label];
            if (x < c->x0) {
                c->x0 = x;
            }
            if (x > c->x1) {
                c->x1 = x;
            }
            c->y1 = y;
            ++c->pixels;
            c->score += value;
            current[x] = label;
        }
        for (uint32_t x = 0; x < width; ++x) {
            if (current[x]) {
                current[x] = root(components, current[x]);
                components[current[x]].active = true;
            }
        }
        for (uint32_t i = 1; i <= 2 * width; ++i) {
            component_t *c = &components[i];
            if (!c->used) {
                continue;
            }
            if (c->parent == i && !c->active) {
                emit(c, width, height, score, expansion, callback, user);
            }
            if (c->parent != i || !c->active) {
                c->used = false;
            }
        }
        uint32_t *swap = previous;
        previous = current;
        current = swap;
    }
    return true;
}

static bool record_valid(const uint8_t *record, size_t *out_length)
{
    size_t length = 4;
    while (length && !record[length - 1]) {
        --length;
    }
    if (!length || memchr(record, 0, length) || !evl_utf8_valid(record, length)) {
        return false;
    }
    const size_t expected = record[0] < 0x80 ? 1 : record[0] < 0xe0 ? 2 : record[0] < 0xf0 ? 3 : 4;
    if (length != expected) {
        return false;
    }
    *out_length = length;
    return true;
}
bool evl_ocr_dictionary_valid(const uint8_t *data, size_t bytes, size_t classes)
{
    if (!data || bytes % 4 || bytes / 4 < classes) {
        return false;
    }
    for (size_t i = 1; i < bytes / 4; ++i) {
        size_t length;
        if (!record_valid(data + i * 4, &length)) {
            return false;
        }
    }
    return true;
}
bool evl_ocr_text(const int8_t *data, size_t steps, size_t classes, float scale,
                  const uint8_t *dictionary, size_t dictionary_bytes,
                  uint8_t *text, size_t capacity, evl_ocr_text_result *result)
{
    if (!classes || dictionary_bytes % 4 || dictionary_bytes / 4 < classes) {
        return false;
    }
    *result = (evl_ocr_text_result) {
        0
    };
    // Cache repeated INT8 logit gaps for this scale only. Tags 1..256
    // distinguish all gaps from empty slots without a 1 KiB exponent table.
    uint16_t tags[32] = {0};
    float values[32];
    size_t previous = 0;
    float score = 0;
    for (size_t t = 0; t < steps; ++t) {
        const int8_t *row = data + t * classes;
        size_t best = 0;
        for (size_t i = 1; i < classes; ++i) {
            if (row[i] > row[best]) {
                best = i;
            }
        }
        if (best && best != previous) {
            float sum = 0;
            for (size_t i = 0; i < classes; ++i) {
                const int gap = row[best] - row[i];
                const unsigned slot = gap & 31;
                if (tags[slot] != gap + 1) {
                    tags[slot] = gap + 1;
                    values[slot] = expf(-gap * scale);
                }
                // Preserve the scalar summation order and rounding.
                sum += values[slot];
            }
            score += 1.0f / sum;
            ++result->emitted;
            const uint8_t *record = dictionary + best * 4;
            size_t bytes;
            if (!record_valid(record, &bytes)) {
                return false;
            }
            if (bytes <= capacity - result->bytes && result->bytes == result->required_bytes) {
                memcpy(text + result->bytes, record, bytes);
                result->bytes += bytes;
            }
            result->required_bytes += bytes;
        }
        previous = best;
    }
    result->score = result->emitted ? score / result->emitted : 0;
    return true;
}
