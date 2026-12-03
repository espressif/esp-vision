/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "image_contract.h"
#include "esp_vision_libs/task/barcode.h"
#include "evl_resource.h"
#include <stdio.h>
#include <string.h>
#ifdef EVL_BARCODE_TEST_HOOKS
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

static pthread_mutex_t barcode_gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t barcode_gate_changed = PTHREAD_COND_INITIALIZER;
static atomic_uint scans;
static int barcode_gate_enabled, barcode_gate_entered, barcode_gate_release;
void evl_barcode_test_locked(void)
{
    atomic_fetch_add_explicit(&scans, 1, memory_order_relaxed);
    pthread_mutex_lock(&barcode_gate);
    if (barcode_gate_enabled) {
        barcode_gate_entered = 1;
        pthread_cond_broadcast(&barcode_gate_changed);
        while (!barcode_gate_release) {
            pthread_cond_wait(&barcode_gate_changed, &barcode_gate);
        }
    }
    pthread_mutex_unlock(&barcode_gate);
}
typedef struct {
    esp_vision_libs_context_t context;
    const esp_vision_libs_image_view_t *image;
    const esp_vision_libs_codes_config_t *config;
    esp_vision_libs_status_t status;
} barcode_thread_args_t;
static void *barcode_thread(void *data)
{
    barcode_thread_args_t *args = data;
    esp_vision_libs_barcode_t items[4];
    uint8_t bytes[64];
    esp_vision_libs_barcode_buffer_t out = {items, 4, 0, 0};
    esp_vision_libs_bytes_buffer_t payload = {bytes, sizeof(bytes), 0, 0};
    args->status = esp_vision_libs_find_barcodes(args->context, args->image, NULL, args->config, &out, &payload);
    return NULL;
}
#endif
#define CHECK(condition) do { \
    if (!(condition)) { \
        printf("S2_BARCODE_FAIL %s:%d %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)
#define OK(expression) do { esp_vision_libs_status_t check_status = (expression); if (check_status != ESP_VISION_LIBS_OK) { printf("S2_STATUS %s:%d status=%d\n", __FILE__, __LINE__, (int)check_status); } CHECK(check_status == ESP_VISION_LIBS_OK); } while (0)

/* Construct a standard EAN-13 independently from its digit codewords. The
 * 4006381333931 check digit is validated by the fixture itself. */
static const char digits[] = "4006381333931";
static const char *const left_l[] = {
    "0001101", "0011001", "0010011", "0111101", "0100011",
    "0110001", "0101111", "0111011", "0110111", "0001011"
};
static const char *const left_g[] = {
    "0100111", "0110011", "0011011", "0100001", "0011101",
    "0111001", "0000101", "0010001", "0001001", "0010111"
};
static const char *const parity[] = {
    "LLLLLL", "LLGLGG", "LLGGLG", "LLGGGL", "LGLLGG",
    "LGGLLG", "LGGGLL", "LGLGLG", "LGLGGL", "LGGLGL"
};
enum { MODULES = 95, QUIET = 12, SCALE = 3, WIDTH = (MODULES + QUIET * 2) * SCALE, HEIGHT = 64 };
static uint8_t pixels[WIDTH * HEIGHT];

typedef struct {
    esp_vision_libs_barcode_t item;
    uint8_t text[13];
    unsigned calls;
    bool fail;
} barcode_reservation_t;

static esp_vision_libs_status_t reserve_barcode(void *user, size_t items_bytes, size_t items_alignment,
                                                size_t payload_bytes, esp_vision_libs_result_storage_t *out)
{
    barcode_reservation_t *storage = user;
    ++storage->calls;
    if (items_alignment != _Alignof(esp_vision_libs_barcode_t) || items_bytes != sizeof(storage->item) || payload_bytes != sizeof(storage->text)) {
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    out->items = &storage->item;
    out->items_capacity_bytes = sizeof(storage->item);
    if (storage->fail) {
        return ESP_VISION_LIBS_CALLBACK_ERROR;
    }
    out->payload = storage->text;
    out->payload_capacity_bytes = sizeof(storage->text);
    return ESP_VISION_LIBS_OK;
}

static uint32_t fingerprint(void)
{
    uint32_t value = 2166136261U;
    for (size_t i = 0; i < sizeof(pixels); ++i) {
        value = (value ^ pixels[i]) * 16777619U;
    }
    return value;
}

int vision_libs_s2_barcode_contract(void)
{
    unsigned checksum = 0;
    for (unsigned i = 0; i < 12; ++i) {
        checksum += (unsigned)(digits[i] - '0') * (i & 1 ? 3U : 1U);
    }
    CHECK((10U - checksum % 10U) % 10U == (unsigned)(digits[12] - '0'));
    char bits[MODULES];
    size_t next = 0;
    memcpy(bits + next, "101", 3);
    next += 3;
    for (unsigned i = 1; i <= 6; ++i) {
        const unsigned digit = (unsigned)(digits[i] - '0');
        const char *code = parity[digits[0] - '0'][i - 1] == 'L' ? left_l[digit] : left_g[digit];
        memcpy(bits + next, code, 7);
        next += 7;
    }
    memcpy(bits + next, "01010", 5);
    next += 5;
    for (unsigned i = 7; i <= 12; ++i) {
        const char *code = left_l[digits[i] - '0'];
        for (unsigned bit = 0; bit < 7; ++bit) {
            bits[next++] = code[bit] == '0' ? '1' : '0';
        }
    }
    memcpy(bits + next, "101", 3);
    next += 3;
    CHECK(next == MODULES);
    memset(pixels, 255, sizeof(pixels));
    for (size_t y = 4; y < HEIGHT - 4; ++y) {
        for (size_t x = 0; x < MODULES; ++x) {
            memset(pixels + y * WIDTH + (x + QUIET) * SCALE, bits[x] == '1' ? 0 : 255, SCALE);
        }
    }
    esp_vision_libs_context_config_t config = {0};
    config.workspace_internal_bytes = 65536;
    config.persistent_internal_limit = 131072;
    config.total_peak_internal_limit = 262144;
    esp_vision_libs_context_t context = NULL;
    OK(esp_vision_libs_context_create(&config, &context));
    const esp_vision_libs_image_view_t image = {pixels, sizeof(pixels), WIDTH, HEIGHT, WIDTH, ESP_VISION_LIBS_GRAY8};
    const esp_vision_libs_codes_config_t codes = {4, 64};
    esp_vision_libs_barcode_t items[4];
    uint8_t text[64];
    memset(text, 0x5a, sizeof(text));
    esp_vision_libs_barcode_buffer_t results = {items, 4, 0, 0};
    esp_vision_libs_bytes_buffer_t payload = {text, sizeof(text), 0, 0};
    const uint32_t before = fingerprint();
    results.count = 17; results.required_count = 19;
    payload.size_bytes = 23; payload.required_bytes = 29;
    const uint8_t rgb[3] = {0};
    const esp_vision_libs_image_view_t unsupported = {rgb, sizeof(rgb), 1, 1, 3, ESP_VISION_LIBS_RGB888};
    CHECK(esp_vision_libs_find_barcodes(context, &unsupported, NULL, &codes, &results, &payload) == ESP_VISION_LIBS_UNSUPPORTED);
    CHECK(results.count == 17 && results.required_count == 19 && payload.size_bytes == 23 && payload.required_bytes == 29 && text[0] == 0x5a);
    OK(evl_context_enter(context));
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload) == ESP_VISION_LIBS_BUSY);
    evl_context_leave(context);
    CHECK(results.count == 17 && results.required_count == 19 && payload.size_bytes == 23 && payload.required_bytes == 29 && text[0] == 0x5a);
#ifdef EVL_BARCODE_TEST_HOOKS
    esp_vision_libs_context_t concurrent = NULL;
    OK(esp_vision_libs_context_create(&config, &concurrent));
    barcode_thread_args_t args = {concurrent, &image, &codes, ESP_VISION_LIBS_BACKEND_ERROR};
    pthread_t thread;
    pthread_mutex_lock(&barcode_gate);
    barcode_gate_enabled = 1; barcode_gate_entered = 0; barcode_gate_release = 0;
    pthread_mutex_unlock(&barcode_gate);
    CHECK(pthread_create(&thread, NULL, barcode_thread, &args) == 0);
    struct timespec deadline;
    CHECK(timespec_get(&deadline, TIME_UTC) == TIME_UTC);
    deadline.tv_sec += 10;
    pthread_mutex_lock(&barcode_gate);
    int wait_status = 0;
    while (!barcode_gate_entered && !wait_status) {
        wait_status = pthread_cond_timedwait(&barcode_gate_changed, &barcode_gate, &deadline);
    }
    const int entered = barcode_gate_entered;
    pthread_mutex_unlock(&barcode_gate);
    CHECK(entered);
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload) == ESP_VISION_LIBS_BUSY);
    CHECK(results.count == 17 && results.required_count == 19 && payload.size_bytes == 23 && payload.required_bytes == 29 && text[0] == 0x5a);
    pthread_mutex_lock(&barcode_gate);
    barcode_gate_release = 1; barcode_gate_enabled = 0;
    pthread_cond_broadcast(&barcode_gate_changed);
    pthread_mutex_unlock(&barcode_gate);
    CHECK(pthread_join(thread, NULL) == 0 && args.status == ESP_VISION_LIBS_OK);
    OK(esp_vision_libs_context_destroy(&concurrent));
#endif
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, (esp_vision_libs_barcode_buffer_t *)context, &payload) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, (esp_vision_libs_bytes_buffer_t *)context) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    esp_vision_libs_bytes_buffer_t self_alias = {(uint8_t *)context, 1, 23, 29};
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &self_alias) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(esp_vision_libs_find_barcodes(context, &unsupported, NULL, &codes, &results, &self_alias) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(results.count == 17 && results.required_count == 19 && self_alias.size_bytes == 23 && self_alias.required_bytes == 29);
    void *owned = NULL;
    OK(evl_context_enter(context));
    OK(evl_alloc(context, EVL_POOL_INTERNAL, sizeof(esp_vision_libs_barcode_t), 8, true, &owned));
    memset(owned, 0x5a, sizeof(esp_vision_libs_barcode_t));
    evl_context_leave(context);
    esp_vision_libs_barcode_buffer_t owned_alias = {owned, 1, 17, 19};
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &owned_alias, &payload) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(owned_alias.count == 17 && owned_alias.required_count == 19 && payload.size_bytes == 23 && payload.required_bytes == 29 && ((uint8_t *)owned)[0] == 0x5a);
    OK(evl_context_enter(context));
    OK(evl_free(context, owned));
    evl_context_leave(context);
    OK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload));
    CHECK(results.count == 1 && results.required_count == 1);
    CHECK(items[0].type == ESP_VISION_LIBS_BAR_EAN13 && items[0].payload.length == 13);
    CHECK(items[0].payload.offset <= payload.size_bytes && 13 <= payload.size_bytes - items[0].payload.offset);
    CHECK(memcmp(text + items[0].payload.offset, digits, 13) == 0);
    CHECK(payload.size_bytes == 13 && text[13] == 0x5a);
    CHECK(items[0].box.width > 0 && items[0].box.height > 0 && fingerprint() == before);
    esp_vision_libs_memory_info_t memory = {0};
    OK(esp_vision_libs_context_get_memory_info(context, &memory));
    CHECK(!memory.accounting_complete);
    results.items = NULL;
    results.capacity = 0;
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(results.count == 0 && results.required_count == 1 && payload.size_bytes == 0 && payload.required_bytes == 13);
    results.items = items;
    results.capacity = 4;
    payload.data = pixels;
    payload.capacity_bytes = sizeof(pixels);
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload) == ESP_VISION_LIBS_INVALID_ARGUMENT);
    CHECK(fingerprint() == before);
    OK(esp_vision_libs_context_destroy(&context));
    // The Python entry reads a nonpacked ROI even with no Libs workspace.
    esp_vision_libs_context_config_t no_workspace = {
        .persistent_internal_limit = 131072, .total_peak_internal_limit = 262144
    };
    OK(esp_vision_libs_context_create(&no_workspace, &context));
    const esp_vision_libs_rect_t roi = {3, 2, WIDTH - 6, HEIGHT - 4};
    esp_vision_libs_barcode_buffer_t reserved_results = {0};
    esp_vision_libs_bytes_buffer_t reserved_payload = {0};
    barcode_reservation_t storage = {0};
    const esp_vision_libs_result_allocator_t allocator = {reserve_barcode, &storage};
#ifdef EVL_BARCODE_TEST_HOOKS
    const unsigned scans_before = atomic_load_explicit(&scans, memory_order_relaxed);
#endif
    OK(esp_vision_libs_find_barcodes_with_allocator(context, &image, &roi, &codes, &allocator, &reserved_results, &reserved_payload));
#ifdef EVL_BARCODE_TEST_HOOKS
    CHECK(atomic_load_explicit(&scans, memory_order_relaxed) == scans_before + 1);
#endif
    CHECK(storage.calls == 1 && reserved_results.count == 1 && reserved_payload.size_bytes == 13);
    CHECK(reserved_results.items == &storage.item && reserved_payload.data == storage.text);
    CHECK(storage.item.type == ESP_VISION_LIBS_BAR_EAN13 && memcmp(storage.text, digits, 13) == 0);
    CHECK(storage.item.box.x == items[0].box.x && storage.item.box.width == items[0].box.width);
    reserved_results = (esp_vision_libs_barcode_buffer_t) {
        0
    };
    reserved_payload = (esp_vision_libs_bytes_buffer_t) {
        0
    };
    storage.fail = true;
    CHECK(esp_vision_libs_find_barcodes_with_allocator(context, &image, &roi, &codes, &allocator, &reserved_results, &reserved_payload) == ESP_VISION_LIBS_CALLBACK_ERROR);
    CHECK(storage.calls == 2 && !reserved_results.items && !reserved_payload.data && !reserved_results.required_count && !reserved_payload.required_bytes);
    storage.fail = false;
    OK(esp_vision_libs_find_barcodes_with_allocator(context, &image, &roi, &codes, &allocator, &reserved_results, &reserved_payload));
    CHECK(storage.calls == 3 && reserved_results.count == 1 && fingerprint() == before);
    OK(esp_vision_libs_context_destroy(&context));
    /* A reserved but undersized PSRAM workspace must obey the fallback
     * policy. No-PSRAM uses the internal reservation (already tested above). */
    config.workspace_psram_bytes = 16;
    config.persistent_psram_limit = 1024;
    config.total_peak_psram_limit = 2048;
    payload.data = text; payload.capacity_bytes = sizeof(text);
    for (unsigned fallback = 0; fallback < 2; ++fallback) {
        config.allow_psram_fallback_to_internal = fallback != 0;
        OK(esp_vision_libs_context_create(&config, &context));
        esp_vision_libs_memory_info_t initial = {0}, after = {0};
        OK(esp_vision_libs_context_get_memory_info(context, &initial));
        for (unsigned retry = 0; retry < 3; ++retry) {
            const esp_vision_libs_status_t status = esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload);
            CHECK(status == (fallback ? ESP_VISION_LIBS_OK : ESP_VISION_LIBS_NO_MEMORY));
            CHECK(results.count == fallback && (fallback || payload.size_bytes == 0));
            if (fallback) {
                CHECK(memcmp(text + items[0].payload.offset, digits, 13) == 0);
            }
            OK(esp_vision_libs_context_get_memory_info(context, &after));
            CHECK(after.owned_internal_current == initial.owned_internal_current);
            CHECK(after.owned_psram_current == initial.owned_psram_current);
            CHECK(fingerprint() == before);
        }
        OK(esp_vision_libs_context_destroy(&context));
    }
    /* A separate Code 128 B symbol for ABC; checksum is 1. */
    static const char *const code128_widths[] = {"211214", "111323", "131123", "131321", "222122", "233111"};
    memset(pixels, 255, sizeof(pixels));
    size_t xpos = QUIET * SCALE;
    for (size_t symbol = 0; symbol < sizeof(code128_widths) / sizeof(code128_widths[0]); ++symbol) {
        for (size_t run = 0; run < 6; ++run) {
            const size_t width = (size_t)(code128_widths[symbol][run] - '0') * SCALE;
            if ((run & 1U) == 0) {
                for (size_t y = 4; y < HEIGHT - 4; ++y) {
                    memset(pixels + y * WIDTH + xpos, 0, width);
                }
            }
            xpos += width;
        }
    }
    for (size_t y = 4; y < HEIGHT - 4; ++y) {
        memset(pixels + y * WIDTH + xpos, 0, 2 * SCALE);
    }
    config.workspace_psram_bytes = 0;
    config.persistent_psram_limit = 0;
    config.total_peak_psram_limit = 0;
    OK(esp_vision_libs_context_create(&config, &context));
    memset(text, 0x5a, sizeof(text));
    OK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload));
    CHECK(results.count == 1 && items[0].type == ESP_VISION_LIBS_BAR_CODE128);
    CHECK(items[0].payload.offset == 0 && items[0].payload.length == 3 && payload.size_bytes == 3);
    CHECK(memcmp(text + items[0].payload.offset, "ABC", 3) == 0 && text[3] == 0x5a);
    OK(esp_vision_libs_context_destroy(&context));

    /* GS1-128 Code Set C: FNC1 identifies GS1, and the second FNC1
     * terminates the variable-length (10) lot before fixed-length (17).
     * Codewords: start C, FNC1, 10, 95, FNC1, 17, 25, 12, 31,
     * checksum 45, stop. The weighted checksum is 1487 mod 103 = 45.
     * The HRI has parenthesized application identifiers and no separator. */
    static const unsigned gs1_codes[] = {105, 102, 10, 95, 102, 17, 25, 12, 31};
    static const char *const gs1_widths[] = {
        "211232", "411131", "221312", "114113", "411131", "123221",
        "321122", "112232", "212321", "113123", "233111"
    };
    static const char gs1_expected[] = "(10)95(17)251231";
    enum { GS1_SCALE = 2 };
    unsigned gs1_checksum = gs1_codes[0];
    for (size_t i = 1; i < sizeof(gs1_codes) / sizeof(gs1_codes[0]); ++i) {
        gs1_checksum += (unsigned)i * gs1_codes[i];
    }
    CHECK(gs1_checksum == 1487 && gs1_checksum % 103 == 45);
    CHECK((QUIET + 11 * (sizeof(gs1_widths) / sizeof(gs1_widths[0])) + 2 + QUIET) * GS1_SCALE <= WIDTH);
    memset(pixels, 255, sizeof(pixels));
    xpos = QUIET * GS1_SCALE;
    for (size_t symbol = 0; symbol < sizeof(gs1_widths) / sizeof(gs1_widths[0]); ++symbol) {
        for (size_t run = 0; run < 6; ++run) {
            const size_t width = (size_t)(gs1_widths[symbol][run] - '0') * GS1_SCALE;
            if ((run & 1U) == 0) {
                for (size_t y = 4; y < HEIGHT - 4; ++y) {
                    memset(pixels + y * WIDTH + xpos, 0, width);
                }
            }
            xpos += width;
        }
    }
    for (size_t y = 4; y < HEIGHT - 4; ++y) {
        memset(pixels + y * WIDTH + xpos, 0, 2 * GS1_SCALE);
    }
    const uint32_t gs1_before = fingerprint();
    uint8_t guarded[sizeof(gs1_expected) + 1];
    memset(guarded, 0x5a, sizeof(guarded));
    payload = (esp_vision_libs_bytes_buffer_t) {
        guarded + 1, sizeof(gs1_expected) - 2, 0, 0
    };
    OK(esp_vision_libs_context_create(&config, &context));
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &codes, &results, &payload) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(results.count == 0 && results.required_count == 1);
    CHECK(payload.size_bytes == 0 && payload.required_bytes == sizeof(gs1_expected) - 1);
    for (size_t i = 0; i < sizeof(guarded); ++i) {
        CHECK(guarded[i] == 0x5a);
    }
    payload.capacity_bytes = sizeof(gs1_expected) - 1;
    const esp_vision_libs_codes_config_t gs1_too_small = {4, sizeof(gs1_expected) - 2};
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &gs1_too_small, &results, &payload) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(results.count == 0 && results.required_count == 1);
    CHECK(payload.size_bytes == 0 && payload.required_bytes == sizeof(gs1_expected) - 1);
    results.items = NULL;
    results.capacity = 0;
    const esp_vision_libs_codes_config_t gs1_exact = {4, sizeof(gs1_expected) - 1};
    CHECK(esp_vision_libs_find_barcodes(context, &image, NULL, &gs1_exact, &results, &payload) == ESP_VISION_LIBS_BUFFER_TOO_SMALL);
    CHECK(results.count == 0 && results.required_count == 1);
    CHECK(payload.size_bytes == 0 && payload.required_bytes == sizeof(gs1_expected) - 1);
    for (size_t i = 0; i < sizeof(guarded); ++i) {
        CHECK(guarded[i] == 0x5a);
    }
    results.items = items;
    results.capacity = 4;
    OK(esp_vision_libs_find_barcodes(context, &image, NULL, &gs1_exact, &results, &payload));
    CHECK(results.count == 1 && results.required_count == 1 && items[0].type == ESP_VISION_LIBS_BAR_CODE128);
    CHECK(items[0].payload.offset == 0 && items[0].payload.length == sizeof(gs1_expected) - 1);
    CHECK(payload.size_bytes == sizeof(gs1_expected) - 1 && payload.required_bytes == sizeof(gs1_expected) - 1);
    CHECK(memcmp(payload.data, gs1_expected, sizeof(gs1_expected) - 1) == 0);
    CHECK(memchr(payload.data, 0, payload.size_bytes) == NULL);
    CHECK(guarded[0] == 0x5a && guarded[sizeof(guarded) - 1] == 0x5a && fingerprint() == gs1_before);
    OK(esp_vision_libs_context_destroy(&context));
    puts("VISION_LIBS_S2_BARCODE_PASS");
    return 0;
}
