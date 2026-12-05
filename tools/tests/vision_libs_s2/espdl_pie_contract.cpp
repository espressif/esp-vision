/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "evl_espdl_pie_guard.hpp"
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <thread>

struct Fake {
    static thread_local uint32_t cfg;
    static thread_local unsigned reads, writes;
    static uint32_t read()
    {
        ++reads;
        return cfg;
    }
    static void write(uint32_t value)
    {
        ++writes;
        cfg = value;
    }
};
thread_local uint32_t Fake::cfg = 0;
thread_local unsigned Fake::reads = 0;
thread_local unsigned Fake::writes = 0;
using Scope = evl_espdl_pie_scope<Fake>;

int main()
{
    Fake::cfg = 0x53;
    {
        Scope s;
        s.restore();
        s.prepare();
    }
    Scope::before_setter();
    assert(Fake::cfg == 0x53 && Fake::reads == 0 && Fake::writes == 0);
    for (uint32_t align = 0; align < 4; ++align) {
        for (uint32_t round = 0; round < 16; ++round) {
            uint32_t initial = 0xa5000000 | (round << 4) | align;
            Fake::cfg = initial;
            {
                Scope s;
                Scope::before_setter();
                assert((Fake::cfg & 3) == 0);
                unsigned r = Fake::reads, w = Fake::writes;
                Scope::before_setter();
                assert(Fake::reads == r && Fake::writes == w);
                Fake::cfg = (Fake::cfg & ~0xf0U) | 0x60U | 0x400U;
            }
            assert((Fake::cfg & 0xf3U) == (initial & 0xf3U));
            assert(Fake::cfg & 0x400U);
        }
    }
    Fake::cfg = 0x73;
    {
        Scope outer;
        Scope::before_setter();
        Fake::cfg = 0x60;
        {
            Scope inner;
            Scope::before_setter();
            Fake::cfg = 0x20;
        }
        assert(Fake::cfg == 0x60);
        outer.restore();
        assert(Fake::cfg == 0x73);
        Fake::cfg = 0x13; // another task runs during cooperative yield
        outer.prepare();
        assert(Fake::cfg == 0x10);
    }
    assert(Fake::cfg == 0x73);
    try {
        Scope s;
        Scope::before_setter();
        Fake::cfg = 0x10;
        throw 1;
    } catch (int) { }
    assert(Fake::cfg == 0x73);
    std::atomic<unsigned> ready{0};
    auto concurrent = [&ready](uint32_t initial) {
        Fake::cfg = initial;
        Scope s;
        Scope::before_setter();
        ++ready;
        while (ready.load() != 2) {
            std::this_thread::yield();
        }
        Fake::cfg = 0x60;
        s.restore();
        assert((Fake::cfg & 0xf3) == initial);
    };
    std::thread a(concurrent, 0x33), b(concurrent, 0x73);
    a.join(); b.join();
    std::puts("ESPDL_PIE_PASS");
}
