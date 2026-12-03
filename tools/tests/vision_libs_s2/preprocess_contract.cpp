/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "model_internal.hpp"
extern "C" {
#include "host_port.h"
}

#include <algorithm>
#include <cassert>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

class TestBackend final : public evl_model_backend {
public:
    esp_vision_libs_status_t initialize(esp_vision_libs_model_t) override
    {
        return ESP_VISION_LIBS_OK;
    }
    esp_vision_libs_status_t run(esp_vision_libs_execution_mode_t) override
    {
        ++runs;
        return ESP_VISION_LIBS_OK;
    }
    unsigned runs = 0;
};

namespace {
constexpr size_t guard = 16;
constexpr uint8_t sentinel = 0xA5;
constexpr size_t reserve_bytes = 8192;
enum class Workspace { Internal, Psram, Exhausted, None };
struct Case {
    int32_t input_width, input_height, width, height;
    esp_vision_libs_pixel_format_t format = ESP_VISION_LIBS_RGB565_LE;
    esp_vision_libs_dtype_t dtype = ESP_VISION_LIBS_I8;
    esp_vision_libs_backend_t backend = ESP_VISION_LIBS_ESPDL;
    esp_vision_libs_quant_kind_t quant = ESP_VISION_LIBS_QUANT_POWER_OF_TWO;
    esp_vision_libs_interpolation_t interpolation = ESP_VISION_LIBS_BILINEAR;
    size_t quant_count = 1;
    size_t padding = 0;
    bool unaligned = false;
    bool swap = false;
    bool letterbox = false;
    bool flat_color = false;
    uint16_t pixel = 0;
    int32_t channels = 3;
    int32_t exponent = 0;
    float mean[3] = {0, 0, 0};
    float deviation[3] = {1, 1, 1};
};

uint32_t next(uint32_t &state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

size_t element_size(esp_vision_libs_dtype_t dtype)
{
    return dtype == ESP_VISION_LIBS_F32 ? 4 : dtype == ESP_VISION_LIBS_I16 ? 2 : 1;
}

void write_word(uint32_t value)
{
    for (unsigned i = 0; i < 32; i += 8) {
        assert(std::putchar(static_cast<uint8_t>(value >> i)) != EOF);
    }
}

void write_float(float value)
{
    uint32_t bits;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    write_word(bits);
}

struct Output {
    esp_vision_libs_status_t status;
    float inverse_x, inverse_y;
    int32_t border_left, border_top;
    size_t scratch_peak;
    std::vector<uint8_t> tensor;
};

bool guarded(std::vector<uint8_t>::const_iterator begin, std::vector<uint8_t>::const_iterator end)
{
    return std::all_of(begin, end, [](uint8_t value) {
        return value == sentinel;
    });
}

Output evaluate(const Case &c, Workspace workspace, uint32_t seed)
{
    const size_t pixel_bytes = c.format == ESP_VISION_LIBS_GRAY8 ? 1 : 2;
    const size_t row_bytes = c.input_width * pixel_bytes;
    const size_t stride = row_bytes + c.padding;
    const size_t source_bytes = stride * (c.input_height - 1) + row_bytes;
    const size_t offset = c.unaligned ? 1 : 0;
    std::vector<uint8_t> source(offset + source_bytes, sentinel);
    uint8_t *pixels = source.data() + offset;
    for (int y = 0; y < c.input_height; ++y) {
        for (size_t i = 0; i < row_bytes; ++i) {
            pixels[y * stride + i] = c.flat_color
                                     ? static_cast<uint8_t>(c.pixel >>(8 * (i % pixel_bytes)))
                                     : static_cast<uint8_t>(next(seed));
        }
    }
    const std::vector<uint8_t> source_original = source;
    const esp_vision_libs_image_view_t image{pixels, source_bytes,
                                             static_cast<uint32_t>(c.input_width), static_cast<uint32_t>(c.input_height), stride, c.format};

    const int32_t dimensions[] = {1, c.height, c.width, c.channels};
    const size_t bytes = c.width * c.height * c.channels * element_size(c.dtype);
    std::vector<uint8_t> output(guard + bytes + guard, sentinel);
    const float scale = 0.37f;
    const int32_t zero_point = -3;
    evl_tensor input;
    input.info = {"input", c.dtype, 4, dimensions, bytes,
        {c.quant, -1, c.quant_count, &scale, &zero_point, &c.exponent}
    };
    input.data = output.data() + guard;

    esp_vision_libs_context_config_t config{};
    config.workspace_internal_bytes = workspace == Workspace::Internal || workspace == Workspace::Exhausted ? reserve_bytes : 0;
    config.workspace_psram_bytes = workspace == Workspace::Psram ? reserve_bytes : 0;
    config.persistent_internal_limit = config.total_peak_internal_limit = 2 * reserve_bytes;
    config.persistent_psram_limit = config.total_peak_psram_limit = 2 * reserve_bytes;
    esp_vision_libs_context_t context = nullptr;
    assert(esp_vision_libs_context_create(&config, &context) == ESP_VISION_LIBS_OK);
    assert(evl_context_enter(context) == ESP_VISION_LIBS_OK);
    const auto clean = evl_workspace_mark(context);
    void *prefix = nullptr;
    constexpr size_t occupied = reserve_bytes - 1;
    if (workspace == Workspace::Exhausted) {
        assert(evl_workspace_alloc(context, EVL_POOL_INTERNAL, occupied, 1, &prefix) == ESP_VISION_LIBS_OK);
        std::memset(prefix, sentinel, occupied);
    }
    const auto before_mark = evl_workspace_mark(context);
    const auto before_allocs = test_port_calls();
    const auto before_blocks = test_port_blocks();
    const auto before_internal = test_port_live(EVL_POOL_INTERNAL);
    const auto before_psram = test_port_live(EVL_POOL_PSRAM);

    TestBackend backend;
    esp_vision_libs_model model;
    model.context = context;
    model.backend = &backend;
    model.inputs = &input;
    model.info.backend = c.backend;
    model.info.can_run_image = true;
    auto &p = model.preprocess;
    std::copy_n(c.mean, 3, p.mean);
    std::copy_n(c.deviation, 3, p.std);
    p.interpolation = c.interpolation;
    p.rgb_swap = c.swap;
    p.letterbox = c.letterbox;
    p.pad = {17, 123, 222};
    /* Test the locked path used by detect/model_run_image, without a graph. */
    auto status = backend.evl_model_backend::image(&model, &image);
    if (status == ESP_VISION_LIBS_OK) {
        status = backend.run(ESP_VISION_LIBS_EXECUTION_SINGLE_CORE);
    }
    assert(backend.runs == (status == ESP_VISION_LIBS_OK ? 1 : 0));
    const auto after_mark = evl_workspace_mark(context);
    assert(after_mark.internal_used == before_mark.internal_used && after_mark.psram_used == before_mark.psram_used);
    assert(test_port_calls() == before_allocs && test_port_blocks() == before_blocks);
    assert(test_port_live(EVL_POOL_INTERNAL) == before_internal && test_port_live(EVL_POOL_PSRAM) == before_psram);
    if (prefix) {
        const auto *start = static_cast<const uint8_t *>(prefix);
        assert(std::all_of(start, start + occupied, [](uint8_t value) {
            return value == sentinel;
        }));
    }
    assert(evl_workspace_restore(context, clean) == ESP_VISION_LIBS_OK);
    evl_context_leave(context);
    esp_vision_libs_memory_info_t memory{};
    assert(esp_vision_libs_context_get_memory_info(context, &memory) == ESP_VISION_LIBS_OK);
    assert(esp_vision_libs_context_destroy(&context) == ESP_VISION_LIBS_OK);
    assert(test_port_blocks() == 0);
    assert(source == source_original);
    assert(guarded(output.begin(), output.begin() + guard) && guarded(output.begin() + guard + bytes, output.end()));
    return {status, model.inverse_x, model.inverse_y, model.border_left, model.border_top,
            memory.workspace_internal_high_water + memory.workspace_psram_high_water,
    {output.begin() + guard, output.begin() + guard + bytes}};
}

void hand_checked_pixels()
{
    /* RGB565 0x0020 expands to (0, 4, 0) in the ESP-DL input domain.
     * With a 1x1 source, all four taps must repeat that pixel. */
    Case c{1, 1, 23, 31};
    c.flat_color = true;
    c.pixel = 0x0020;
    c.mean[0] = 0.5f; c.mean[1] = 2.5f; c.mean[2] = 1.5f;
    const Output ties = evaluate(c, Workspace::Internal, 0);
#ifdef TEST_ROUND_HALF_UP
    constexpr int8_t tie_blue = -1;
#else
    constexpr int8_t tie_blue = -2;
#endif
    assert(ties.status == ESP_VISION_LIBS_OK);
    for (size_t i = 0; i < ties.tensor.size(); i += 3) {
        assert(ties.tensor[i] == 0 && ties.tensor[i + 1] == 2 && ties.tensor[i + 2] == static_cast<uint8_t>(tie_blue));
    }
    c.mean[0] = 256.0f; c.mean[1] = -256.0f; c.mean[2] = 0.0f;
    const Output saturated = evaluate(c, Workspace::Internal, 0);
    assert(saturated.status == ESP_VISION_LIBS_OK);
    for (size_t i = 0; i < saturated.tensor.size(); i += 3) {
        assert(saturated.tensor[i] == 128 && saturated.tensor[i + 1] == 127 && saturated.tensor[i + 2] == 0);
    }
}

size_t successful = 0, errors = 0;

void run_case(const Case &c, uint32_t seed, bool touches_workspace = false, bool expect_optimized = false)
{
    const Output primary = evaluate(c, Workspace::Internal, seed);
    const Output no_workspace = evaluate(c, Workspace::None, seed);
    assert(primary.status == no_workspace.status);
    assert(primary.inverse_x == no_workspace.inverse_x && primary.inverse_y == no_workspace.inverse_y);
    assert(primary.border_left == no_workspace.border_left && primary.border_top == no_workspace.border_top);
    assert(primary.tensor == no_workspace.tensor && no_workspace.scratch_peak == 0);
    if (touches_workspace) {
        for (auto pool : {
                    Workspace::Psram, Workspace::Exhausted
                }) {
            const Output other = evaluate(c, pool, seed);
            assert(other.status == primary.status && other.tensor == primary.tensor);
            assert(other.inverse_x == primary.inverse_x && other.inverse_y == primary.inverse_y);
            assert(other.border_left == primary.border_left && other.border_top == primary.border_top);
            if (pool == Workspace::Exhausted) {
                assert(other.scratch_peak == reserve_bytes - 1);
            } else if (expect_optimized) {
                assert(other.scratch_peak > 0 && other.scratch_peak <= reserve_bytes);
            }
        }
        if (expect_optimized) {
            assert(primary.scratch_peak > 0 && primary.scratch_peak <= reserve_bytes);
        }
    }
    (primary.status == ESP_VISION_LIBS_OK ? successful : errors)++;
    /* Only observable outputs enter the frozen result stream. Scratch
     * accounting is checked independently and may change with optimization. */
    write_word(primary.status);
    write_float(primary.inverse_x);
    write_float(primary.inverse_y);
    write_word(primary.border_left);
    write_word(primary.border_top);
    write_word(primary.tensor.size());
    const size_t size = element_size(c.dtype);
    for (size_t i = 0; i < primary.tensor.size(); i += size) {
        if (size == 4) {
            uint32_t word;
            std::memcpy(&word, primary.tensor.data() + i, size);
            write_word(word);
        } else if (size == 2) {
            uint16_t word;
            std::memcpy(&word, primary.tensor.data() + i, size);
            assert(std::putchar(static_cast<uint8_t>(word)) != EOF);
            assert(std::putchar(word >> 8) != EOF);
        } else {
            assert(std::putchar(primary.tensor[i]) != EOF);
        }
    }
}

void nearest_contract(bool expect_optimized)
{
    // For a 9x8 tensor, this 5x3 input leaves one row of letterbox above
    // and two below. RGB565 expands to (248, 4, 0) before the channel swap.
    Case ties{5, 3, 9, 8};
    ties.interpolation = ESP_VISION_LIBS_NEAREST;
    ties.letterbox = true;
    ties.padding = 3;
    ties.unaligned = ties.swap = ties.flat_color = true;
    ties.pixel = 0xf820;
    ties.mean[0] = 1.5f;
    ties.mean[1] = 2.5f;
    ties.mean[2] = 247.5f;
    const Output out = evaluate(ties, Workspace::None, 0);
    assert(out.status == ESP_VISION_LIBS_OK && out.border_left == 0 && out.border_top == 1);
#ifdef TEST_ROUND_HALF_UP
    constexpr int8_t padding[] = {127, 121, -128};
    constexpr int8_t content[] = {-1, 2, 1};
#else
    constexpr int8_t padding[] = {127, 120, -128};
    constexpr int8_t content[] = {-2, 2, 0};
#endif
    for (int y = 0; y < ties.height; ++y) {
        const auto &expected = y == 0 || y >= 6 ? padding : content;
        for (int x = 0; x < ties.width; ++x) {
            for (size_t channel = 0; channel < 3; ++channel) {
                assert(out.tensor[(y * ties.width + x) * 3 + channel] == static_cast<uint8_t>(expected[channel]));
            }
        }
    }
    run_case(ties, 0, true, expect_optimized);

    // Non-square input and target in both orientations exercise the odd
    // padding split horizontally and vertically with real, unmasked RGB pad.
    for (Case c : {
                Case{5, 3, 9, 8}, Case{3, 5, 8, 9}, Case{160, 120, 224, 224}
            }) {
        c.interpolation = ESP_VISION_LIBS_NEAREST;
        c.letterbox = true;
        c.padding = 5;
        c.unaligned = true;
        c.mean[0] = 115.75f; c.mean[1] = 110.5f; c.mean[2] = 17.25f;
        c.deviation[0] = 3.3f; c.deviation[1] = 1.25f; c.deviation[2] = 9.7f;
        c.exponent = -3;
        run_case(c, 0x77977e23u, true, expect_optimized);
        c.swap = true;
        run_case(c, 0x77977e23u, true, expect_optimized);
        c.letterbox = false;
        run_case(c, 0x77977e23u);
    }

    uint32_t state = 0xc9482ab3u;
    for (unsigned i = 0; i < 48; ++i) {
        Case c{1 + int32_t(next(state) % 37), 1 + int32_t(next(state) % 31),
               1 + int32_t(next(state) % 43), 1 + int32_t(next(state) % 41)};
        c.interpolation = ESP_VISION_LIBS_NEAREST;
        c.padding = i % 7;
        c.letterbox = i & 1;
        c.swap = i & 2;
        c.unaligned = i & 4;
        c.exponent = int32_t(next(state) % 25) - 12;
        for (size_t channel = 0; channel < 3; ++channel) {
            c.mean[channel] = (int32_t(next(state) % 1201) - 300) * 0.25f;
            c.deviation[channel] = (1 + next(state) % 199) * 0.1f;
        }
        run_case(c, next(state));
    }
    for (int32_t exponent : {
                -127, -17, -16, 16, 17, 128, 149, 150
            }) {
        Case c{13, 5, 17, 9};
        c.interpolation = ESP_VISION_LIBS_NEAREST;
        c.letterbox = true;
        c.exponent = exponent;
        run_case(c, 0x61597b34u);
    }
    assert(successful == 65 && errors == 1);
}

void bilinear_and_fallback_contract(bool expect_optimized)
{
    hand_checked_pixels();
    Case d0{320, 240, 224, 224};
    run_case(d0, 0x980a32efu, true, expect_optimized);
    d0.padding = 5; d0.unaligned = true; d0.swap = true; d0.exponent = -3;
    run_case(d0, 0xf3543c98u);
    for (Case edge : {
                Case{1, 1, 19, 23}, Case{1, 9, 17, 37}, Case{11, 1, 33, 11},
                Case{2, 2, 7, 19}, Case{17, 7, 21, 11}, Case{17, 23, 1, 1}
            }) {
        edge.padding = 3; edge.unaligned = true; edge.exponent = -2;
        edge.mean[0] = 118.5f; edge.mean[1] = 115.5f; edge.mean[2] = 123.5f;
        run_case(edge, 0x77977e23u);
    }
    uint32_t random = 0xa18d3a5eu;
    for (unsigned i = 0; i < 128; ++i) {
        Case c{1 + int32_t(next(random) % 63), 1 + int32_t(next(random) % 61),
               1 + int32_t(next(random) % 72), 1 + int32_t(next(random) % 70)};
        c.padding = i % 7;
        c.unaligned = i & 1;
        c.swap = i & 2;
        c.exponent = int32_t(next(random) % 13) - 9;
        for (int channel = 0; channel < 3; ++channel) {
            c.mean[channel] = (int32_t(next(random) % 512) - 80) * 0.5f;
            c.deviation[channel] = (1 + next(random) % 65) * 0.25f;
        }
        run_case(c, next(random));
    }
    for (float mean : {
                0.5f, 1.5f, std::nextafter(0.5f, 0.0f), std::nextafter(0.5f, 1.0f), 128.5f
            }) {
        Case ties{37, 19, 37, 19};
        std::fill_n(ties.mean, 3, mean);
        run_case(ties, 0x9c266faau);
    }
    for (int32_t exponent : {
                -127, -120, -64, -17, -16, -15, 15, 16, 17, 128, 149, 150
            }) {
        Case extreme{19, 11, 31, 27}; extreme.exponent = exponent;
        run_case(extreme, 0x19634ee3u);
    }
    for (auto dtype : {
                ESP_VISION_LIBS_I8, ESP_VISION_LIBS_U8, ESP_VISION_LIBS_I16, ESP_VISION_LIBS_F32
            }) {
        for (auto quant : {
                    ESP_VISION_LIBS_QUANT_NONE, ESP_VISION_LIBS_QUANT_AFFINE, ESP_VISION_LIBS_QUANT_POWER_OF_TWO
                }) {
            Case alternate{63, 11, 17, 23};
            alternate.dtype = dtype; alternate.quant = quant; alternate.letterbox = true;
            alternate.exponent = -4; alternate.mean[0] = 127.5f;
            run_case(alternate, 0x823a428au);
        }
    }
    Case alternate{7, 33, 25, 11};
    alternate.format = ESP_VISION_LIBS_GRAY8; alternate.letterbox = true;
    run_case(alternate, 0x312fae84u);
    alternate.backend = ESP_VISION_LIBS_TFLITE;
    run_case(alternate, 0x7f4d82c5u);
    alternate.letterbox = false; alternate.channels = 1;
    run_case(alternate, 0x77eb8606u);
    alternate.backend = ESP_VISION_LIBS_ESPDL; alternate.format = ESP_VISION_LIBS_RGB565_LE;
    run_case(alternate, 0xaf7d672cu);
    alternate.channels = 3; alternate.interpolation = ESP_VISION_LIBS_NEAREST;
    run_case(alternate, 0x14508c62u);
    alternate.quant_count = 3;
    run_case(alternate, 0x64f07c89u);
    alternate.quant_count = 1; alternate.interpolation = ESP_VISION_LIBS_BILINEAR;
    for (auto v : {
                std::numeric_limits<float>::denorm_min(), 0.0f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()
            }) {
        alternate.deviation[1] = v;
        run_case(alternate, 0x6a920474u);
    }
    assert(successful > 150 && errors >= 3);
}
}

int main(int argc, char **argv)
{
    assert(std::fesetround(FE_TONEAREST) == 0);
    test_port_reset();
    if (argc > 1 && std::strcmp(argv[1], "nearest") == 0) {
        nearest_contract(argc > 2 && std::strcmp(argv[2], "optimized") == 0);
    } else {
        bilinear_and_fallback_contract(argc > 1);
    }
    std::fprintf(stderr, "preprocess_contract PASS cases=%zu, errors=%zu\n", successful + errors, errors);
}
