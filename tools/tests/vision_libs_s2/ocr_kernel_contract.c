/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "ocr_kernel.h"
#include "evl_utf8.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned regions;
static void region(void *user, float x0, float y0, float x1, float y1, float score)
{
    (void)user;
    ++regions;
    /* A 3x3 square [2,5)x[2,5), expansion 1: 9/(2*(3+3))=.75 pixels. */
    assert(fabsf(x0 - 1.25f / 8) < 0.000001f && fabsf(y0 - 1.25f / 8) < 0.000001f);
    assert(fabsf(x1 - 5.75f / 8) < 0.000001f && fabsf(y1 - 5.75f / 8) < 0.000001f);
    assert(fabsf(score - 0.75f) < 0.000001f);
}
typedef struct {
    unsigned count;
    float left[4], top[4], right[4], bottom[4], score[4];
} region_list;
static void capture_region(void *user, float x0, float y0, float x1, float y1, float score)
{
    region_list *list = user;
    assert(list->count < 4);
    const unsigned index = list->count++;
    list->left[index] = x0; list->top[index] = y0; list->right[index] = x1; list->bottom[index] = y1; list->score[index] = score;
}
int main(void)
{
    /* Blank, A, A, blank, A, B → AAB. Each winning logit exceeds the
     * other two by 4, so confidence is exp(4)/(exp(4)+2). */
    const int8_t logits[][3] = {{4, 0, 0}, {0, 4, 0}, {0, 4, 0}, {4, 0, 0}, {0, 4, 0}, {0, 0, 4}};
    const uint8_t dictionary[12] = {0, 0, 0, 0, 'A', 0, 0, 0, 'B', 0, 0, 0};
    assert(evl_ocr_dictionary_valid(dictionary, sizeof(dictionary), 3));
    uint8_t text[5] = {0xa5, 0xa5, 0xa5, 0xa5, 0xa5};
    evl_ocr_text_result result;
    assert(evl_ocr_text(&logits[0][0], 6, 3, 1, dictionary, sizeof(dictionary), text + 1, 3, &result));
    assert(result.bytes == 3 && result.required_bytes == 3 && result.emitted == 3);
    assert(memcmp(text + 1, "AAB", 3) == 0 && text[0] == 0xa5 && text[4] == 0xa5);
    assert(fabsf(result.score - expf(4) / (expf(4) + 2)) < 0.000001f);
    assert(evl_ocr_text(&logits[0][0], 6, 3, 1, dictionary, sizeof(dictionary), NULL, 0, &result));
    assert(result.bytes == 0 && result.required_bytes == 3);
    const uint8_t invalid[][4] = {{0xc0, 0xaf, 0, 0}, {0xed, 0xa0, 0x80, 0}, {0xf4, 0x90, 0x80, 0x80}, {0x80, 0, 0, 0}};
    const size_t sizes[] = {2, 3, 4, 1};
    for (size_t i = 0; i < 4; ++i) {
        assert(!evl_utf8_valid(invalid[i], sizes[i]));
    }
    const uint8_t valid[] = {0xe4, 0xb8, 0xad, 0xf0, 0x9f, 0x91, 0x81};
    assert(evl_utf8_valid(valid, sizeof(valid)));
    int8_t probability[64] = {0};
    for (size_t y = 2; y < 5; ++y) {
        for (size_t x = 2; x < 5; ++x) {
            probability[y * 8 + x] = 96;
        }
    }
    void *scratch = malloc(evl_ocr_scratch_size(8));
    assert(scratch);
    assert(!evl_ocr_regions(probability, UINT32_MAX, 2, 1, 0, 0, 1, scratch, region, NULL));
    assert(!evl_ocr_regions(probability, 1, UINT32_MAX, 1, 0, 0, 1, scratch, region, NULL));
    assert(evl_ocr_regions(probability, 8, 8, 1.0f / 128, 0.5f, 0.5f, 1, scratch, region, NULL));
    assert(regions == 1);
    free(scratch);
    /* Equal-score components finish in bottom-edge order, which differs
     * from flood-fill first-pixel order. This is the stable top-k input order. */
    int8_t separated[100] = {0};
    for (size_t y = 0; y < 8; ++y) {
        for (size_t x = 1; x < 4; ++x) {
            separated[y * 10 + x] = 96;
        }
    }
    for (size_t y = 0; y < 3; ++y) {
        for (size_t x = 6; x < 9; ++x) {
            separated[y * 10 + x] = 96;
        }
    }
    scratch = malloc(evl_ocr_scratch_size(10));
    assert(scratch);
    region_list list = {0};
    assert(evl_ocr_regions(separated, 10, 10, 1.0f / 128, 0.5f, 0.5f, 0, scratch, capture_region, &list));
    assert(list.count == 2 && list.score[0] == 0.75f && list.score[1] == 0.75f);
    assert(fabsf(list.left[0] - 0.6f) < 0.000001f && fabsf(list.bottom[0] - 0.3f) < 0.000001f);
    assert(fabsf(list.left[1] - 0.1f) < 0.000001f && fabsf(list.bottom[1] - 0.8f) < 0.000001f);
    /* A later bridge joins two labels into one component without losing
     * the earlier pixels or double-counting their score. */
    for (size_t x = 1; x < 9; ++x) {
        separated[2 * 10 + x] = 96;
    }
    memset(&list, 0, sizeof(list));
    assert(evl_ocr_regions(separated, 10, 10, 1.0f / 128, 0.5f, 0.5f, 0, scratch, capture_region, &list));
    assert(list.count == 1 && list.score[0] == 0.75f);
    assert(fabsf(list.left[0] - 0.1f) < 0.000001f && fabsf(list.right[0] - 0.9f) < 0.000001f);
    free(scratch);
    puts("VISION_LIBS_S2_OCR_KERNEL_PASS");
    return 0;
}
