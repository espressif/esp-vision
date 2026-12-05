/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <cstdint>
#if defined(ESP_PLATFORM)
#include "sdkconfig.h"
#endif

/* Registration is CPU-only. Actual PIE access is deferred to the first ESP-DL
 * CFG setter; this avoids pinning callers whose graphs never use PIE. */
template <typename Register>
class evl_espdl_pie_scope {
public:
    evl_espdl_pie_scope() : previous(current)
    {
        current = this;
    }
    ~evl_espdl_pie_scope()
    {
        restore();
        current = previous;
    }
    static void before_setter()
    {
        if (current && !current->active) {
            current->saved = Register::read();
            current->active = true;
            current->prepare();
        }
    }
    void restore()
    {
        if (active) {
            constexpr uint32_t fields = 0xf3U;
            Register::write((Register::read() & ~fields) | (saved & fields));
        }
    }
    void prepare()
    {
        if (active) {
            Register::write(Register::read() & ~uint32_t(3));
        }
    }
    evl_espdl_pie_scope(const evl_espdl_pie_scope &) = delete;
    evl_espdl_pie_scope &operator=(const evl_espdl_pie_scope &) = delete;
private:
    inline static thread_local evl_espdl_pie_scope *current = nullptr;
    evl_espdl_pie_scope *previous;
    uint32_t saved = 0;
    bool active = false;
};

#if CONFIG_IDF_TARGET_ESP32P4
#include "dl_tool.hpp"
struct evl_espdl_pie_register {
    static uint32_t read()
    {
        return dl_esp32p4_get_cfg();
    }
    static void write(uint32_t value)
    {
        __asm__ volatile("esp.movx.w.cfg %0" :: "r"(value) : "memory");
    }
};
using evl_espdl_pie_guard = evl_espdl_pie_scope<evl_espdl_pie_register>;
#else
class evl_espdl_pie_guard {
public:
    void prepare() {}
    void restore() {}
};
#endif
