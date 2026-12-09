/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "tracking_backend.hpp"
#include "model_internal.hpp"
#include "espdl_backend.hpp"
#include "nanotrack.hpp"
#include <new>
#include <cstring>
#include <cmath>
#include <algorithm>
struct esp_vision_libs_tracker {
    esp_vision_libs_model resource;
    /* Model loading has two slots; the tracker owns a third head asset. */
    evl_asset head_asset;
    dl::Model *search = nullptr, *head = nullptr;
    esp_vision::NanoTrack *active = nullptr;
    esp_vision_libs_asset_source_t source{};
    char *template_path = nullptr;
    uint32_t width = 0, height = 0;
};
static size_t tracker_arena_bytes(dl::Model *graph)
{
    const auto memory = graph->get_memory_info();
    const auto variable = memory.find("variable");
    return variable == memory.end() ? 0 : variable->second.internal + variable->second.psram;
}

static void cleanup(esp_vision_libs_tracker_t t)
{
    auto &m = t->resource;
    const auto context = m.context;
    if (t->active) {
        t->active->~NanoTrack();
        evl_free(context, t->active);
    }
    delete t->search;
    delete t->head;
    for (auto &asset : m.assets) {
        if (asset.owned) {
            evl_free(context, asset.owned);
        }
    }
    if (t->head_asset.owned) {
        evl_free(context, t->head_asset.owned);
    }
    if (t->template_path) {
        evl_free(context, t->template_path);
    }
    if (m.accounting) {
        evl_context_model_bytes_remove(context, m.info.arena_bytes, m.borrowed);
    }
    if (m.child) {
        evl_context_remove_child(context);
    }
    t->~esp_vision_libs_tracker();
    evl_free(context, t);
}
static bool tracker_alias(esp_vision_libs_tracker_t tracker, const void *data, size_t bytes)
{
    return evl_model_alias(&tracker->resource, data, bytes) ||
           evl_api_overlap(data, bytes, tracker->head_asset.data, tracker->head_asset.bytes);
}
static esp_vision_libs_status_t image_view(esp_vision_libs_context_t context, const esp_vision_libs_image_view_t *image, esp_vision_image_view_t &native)
{
    if (image->format != ESP_VISION_LIBS_GRAY8 && image->format != ESP_VISION_LIBS_RGB565_LE) {
        return ESP_VISION_LIBS_UNSUPPORTED;
    }
    const size_t bpp = image->format == ESP_VISION_LIBS_GRAY8 ? 1 : 2;
    void *pixels = const_cast<void *>(image->data);
    if (image->stride_bytes != image->width * bpp) {
        const auto status = evl_workspace_alloc(context, EVL_POOL_PSRAM, size_t(image->width) * image->height * bpp, 16, &pixels);
        if (status != ESP_VISION_LIBS_OK) {
            return status;
        }
        for (uint32_t y = 0; y < image->height; ++y) {
            std::memcpy(static_cast<uint8_t *>(pixels) + size_t(y)*image->width * bpp, static_cast<const uint8_t *>(image->data) + size_t(y)*image->stride_bytes, image->width * bpp);
        }
    }
    native = {int(image->width), int(image->height), static_cast<uint8_t *>(pixels), bpp == 1};
    return ESP_VISION_LIBS_OK;
}
esp_vision_libs_status_t evl_tracker_backend_create(esp_vision_libs_context_t context,
                                                    const esp_vision_libs_tracker_config_t *config, esp_vision_libs_tracker_t *out)
{
    const esp_vision_libs_asset_source_t *sources[] = {&config->template_model, &config->search_model, &config->head_model};
    auto status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, out, sizeof(*out))) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    void *storage = nullptr;
    status = evl_alloc(context, EVL_POOL_INTERNAL, sizeof(esp_vision_libs_tracker), alignof(esp_vision_libs_tracker), true, &storage);
    if (status != ESP_VISION_LIBS_OK) {
        evl_context_leave(context);
        return status;
    }
    auto *t = new (storage) esp_vision_libs_tracker;
    auto &m = t->resource;
    m.context = context;
    m.config.arena_limit_bytes = config->arena_limit_bytes;
    evl_context_accounting_incomplete(context);
    try {
        for (size_t i = 0; i < 3 && status == ESP_VISION_LIBS_OK; ++i) {
            if (!i && sources[i]->kind == ESP_VISION_LIBS_MEMORY_BORROW && !sources[i]->data) {
                continue;
            }
            if (!i && sources[i]->kind == ESP_VISION_LIBS_FILE) {
                const size_t bytes = std::strlen(sources[i]->path) + 1;
                status = evl_model_alloc(&m, bytes, 1, reinterpret_cast<void **>(&t->template_path));
                if (status == ESP_VISION_LIBS_OK) {
                    std::memcpy(t->template_path, sources[i]->path, bytes);
                    t->source = *sources[i];
                    t->source.path = t->template_path;
                }
            } else {
                evl_asset &asset = i == 2 ? t->head_asset : m.assets[i];
                status = evl_asset_load(&m, *sources[i], asset);
                if (status == ESP_VISION_LIBS_OK && sources[i]->kind == ESP_VISION_LIBS_MEMORY_BORROW) {
                    if (sources[i]->size_bytes > SIZE_MAX - m.borrowed) {
                        status = ESP_VISION_LIBS_INVALID_ARGUMENT;
                    } else {
                        m.borrowed += sources[i]->size_bytes;
                    }
                }
            }
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_espdl_graph(m.assets[1], config->arena_limit_bytes, &t->search);
        }
        if (status == ESP_VISION_LIBS_OK) {
            m.info.arena_bytes = tracker_arena_bytes(t->search);
            if (m.info.arena_bytes >= config->arena_limit_bytes) {
                status = ESP_VISION_LIBS_NO_MEMORY;
            } else {
                status = evl_espdl_graph(t->head_asset, config->arena_limit_bytes - m.info.arena_bytes, &t->head);
            }
        }
        if (status == ESP_VISION_LIBS_OK) {
            const size_t head = tracker_arena_bytes(t->head);
            if (head > config->arena_limit_bytes - m.info.arena_bytes) {
                status = ESP_VISION_LIBS_NO_MEMORY;
            } else {
                m.info.arena_bytes += head;
            }
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_model_alloc(&m, sizeof(esp_vision::NanoTrack), alignof(esp_vision::NanoTrack), &storage);
            if (status == ESP_VISION_LIBS_OK) {
                t->active = new (storage) esp_vision::NanoTrack(t->search, t->head);
                if (!t->active->valid()) {
                    status = ESP_VISION_LIBS_MODEL_ERROR;
                }
            }
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_context_add_child(context);
            m.child = status == ESP_VISION_LIBS_OK;
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_context_model_bytes_add(context, m.info.arena_bytes, m.borrowed);
            m.accounting = status == ESP_VISION_LIBS_OK;
        }
    } catch (const std::bad_alloc &) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        status = ESP_VISION_LIBS_MODEL_ERROR;
    }
    if (status == ESP_VISION_LIBS_OK) {
        *out = t;
    } else {
        cleanup(t);
    }
    evl_context_leave(context);
    return status;
}
esp_vision_libs_status_t evl_tracker_backend_init(esp_vision_libs_tracker_t t,
                                                  const esp_vision_libs_image_view_t *image, const esp_vision_libs_rect_t *roi,
                                                  const esp_vision_libs_asset_source_t *template_source,
                                                  size_t template_arena_limit_bytes)
{
    esp_vision_image_view_t native;
    auto &m = t->resource;
    auto status = evl_context_enter(m.context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (template_source && (evl_context_overlaps(m.context, template_source, sizeof(*template_source)) ||
                            (template_source->kind != ESP_VISION_LIBS_FILE && evl_context_overlaps(m.context, template_source->data, template_source->size_bytes)))) {
        evl_context_leave(m.context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const auto mark = evl_workspace_mark(m.context);
    void *storage = nullptr;
    evl_asset temporary;
    dl::Model *graph = nullptr;
    esp_vision::NanoTrack *trial = nullptr;
    try {
        if (m.failed) {
            status = ESP_VISION_LIBS_MODEL_ERROR;
        } else if (!template_source && !t->template_path && !m.assets[0].data) {
            status = ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_workspace_alloc(m.context, EVL_POOL_PSRAM, sizeof(esp_vision::NanoTrack), alignof(esp_vision::NanoTrack), &storage);
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = image_view(m.context, image, native);
        }
        if (status == ESP_VISION_LIBS_OK && (template_source || t->template_path)) {
            status = evl_asset_load(&m, template_source ? *template_source : t->source, temporary, false);
        }
        if (status == ESP_VISION_LIBS_OK) {
            const size_t limit = std::min(template_arena_limit_bytes, m.config.arena_limit_bytes - m.info.arena_bytes);
            status = limit ? evl_espdl_graph(template_source || t->template_path ? temporary : m.assets[0], limit, &graph) :
                     ESP_VISION_LIBS_NO_MEMORY;
        }
        if (status == ESP_VISION_LIBS_OK) {
            trial = new (storage) esp_vision::NanoTrack(t->search, t->head);
            const auto error = trial->init(&native, {roi->x, roi->y, roi->width, roi->height}, graph);
            if (error == ESP_OK) {
                *t->active = *trial;
                t->width = image->width;
                t->height = image->height;
            } else {
                status = error == ESP_ERR_INVALID_ARG ? ESP_VISION_LIBS_MODEL_ERROR : ESP_VISION_LIBS_BACKEND_ERROR;
            }
        }
    } catch (const std::bad_alloc &) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (trial) {
        trial->~NanoTrack();
    }
    delete graph;
    if (temporary.owned) {
        evl_free(m.context, temporary.owned);
    }
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        m.failed = true;
    }
    evl_workspace_restore(m.context, mark);
    evl_context_leave(m.context);
    return status;
}
esp_vision_libs_status_t evl_tracker_backend_update(esp_vision_libs_tracker_t t,
                                                    const esp_vision_libs_image_view_t *image, const esp_vision_libs_track_config_t *config, esp_vision_libs_track_result_t *out)
{
    auto &m = t->resource;
    if (evl_api_overlap(out, sizeof(*out), t, sizeof(*t)) || evl_context_overlaps_self(m.context, out, sizeof(*out))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    auto status = evl_context_enter(m.context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(m.context, out, sizeof(*out)) || tracker_alias(t, out, sizeof(*out))) {
        evl_context_leave(m.context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    esp_vision_libs_track_result_t result{};
    esp_vision_image_view_t native;
    const auto mark = evl_workspace_mark(m.context);
    void *storage = nullptr;
    esp_vision::NanoTrack *trial = nullptr;
    try {
        if (m.failed) {
            status = ESP_VISION_LIBS_MODEL_ERROR;
        } else if (!t->active->ready()) {
            status = ESP_VISION_LIBS_NOT_INITIALIZED;
        } else if (image->width != t->width || image->height != t->height) {
            status = ESP_VISION_LIBS_INVALID_ARGUMENT;
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = evl_workspace_alloc(m.context, EVL_POOL_PSRAM, sizeof(esp_vision::NanoTrack), alignof(esp_vision::NanoTrack), &storage);
        }
        if (status == ESP_VISION_LIBS_OK) {
            status = image_view(m.context, image, native);
        }
        if (status == ESP_VISION_LIBS_OK) {
            trial = new (storage) esp_vision::NanoTrack(*t->active);
            esp_vision::nanotrack::Box box{};
            bool found = false;
            const auto error = trial->track(&native, config->score_threshold, box, found);
            if (error != ESP_OK) {
                status = ESP_VISION_LIBS_BACKEND_ERROR;
            } else if (found) {
                const int x0 = std::max(0, int(std::floor(box.x))), y0 = std::max(0, int(std::floor(box.y)));
                const int x1 = std::min<int>(image->width, int(std::ceil(box.x + box.w))), y1 = std::min<int>(image->height, int(std::ceil(box.y + box.h)));
                result = {true, {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)}, box.score};
                *t->active = *trial;
            }
        }
    } catch (const std::bad_alloc &) {
        status = ESP_VISION_LIBS_NO_MEMORY;
    } catch (...) {
        status = ESP_VISION_LIBS_BACKEND_ERROR;
    }
    if (trial) {
        trial->~NanoTrack();
    }
    if (status == ESP_VISION_LIBS_BACKEND_ERROR) {
        m.failed = true;
    }
    evl_workspace_restore(m.context, mark);
    if (status == ESP_VISION_LIBS_OK) {
        *out = result;
    }
    evl_context_leave(m.context);
    return status;
}
esp_vision_libs_status_t evl_tracker_backend_destroy(esp_vision_libs_tracker_t *handle)
{
    const auto t = *handle;
    if (evl_api_overlap(handle, sizeof(*handle), t, sizeof(*t))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const auto context = t->resource.context;
    if (evl_context_overlaps_self(context, handle, sizeof(*handle))) {
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    const auto status = evl_context_enter(context);
    if (status != ESP_VISION_LIBS_OK) {
        return status;
    }
    if (evl_context_overlaps(context, handle, sizeof(*handle)) || tracker_alias(t, handle, sizeof(*handle))) {
        evl_context_leave(context);
        return ESP_VISION_LIBS_INVALID_ARGUMENT;
    }
    cleanup(t);
    *handle = nullptr;
    evl_context_leave(context);
    return ESP_VISION_LIBS_OK;
}
