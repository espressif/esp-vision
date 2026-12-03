/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 */
#include "espdl_schedule.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

struct Graph {
    size_t count; std::vector<size_t> visited; int fallback = 0;
    void run(int mode)
    {
        assert(mode == 7);
        ++fallback;
    }
    void run(int stages, int part, int mode)
    {
        assert(stages == 32 && mode == 7);
        for (size_t i = size_t(part) * count / stages; i < size_t(part + 1) * count / stages; ++i) {
            visited.push_back(i);
        }
    }
};
int main()
{
    uint64_t clock = 0; unsigned yields = 0;
    Graph graph{101, {}, 0};
    auto now = [&]() {
        clock += 100000;
        return clock;
    };
    auto yield = [&]() {
        ++yields;
    };
    evl_espdl_run_cooperative(&graph, 7, graph.count, now, yield);
    assert(graph.visited.size() == graph.count && yields > 0 && !graph.fallback);
    for (size_t i = 0; i < graph.count; ++i) {
        assert(graph.visited[i] == i);
    }
    clock = 0; yields = 0;
    Graph short_graph{3, {}, 0};
    evl_espdl_run_cooperative(&short_graph, 7, short_graph.count, [&]() {
        return clock;
    }, yield);
    assert(short_graph.visited.size() == 3 && yields == 0);
    Graph huge{size_t(INT_MAX / 32) + 1, {}, 0};
    evl_espdl_run_cooperative(&huge, 7, huge.count, now, yield);
    assert(huge.fallback == 1 && huge.visited.empty());
    std::puts("ESPDL_SCHEDULE_PASS");
}
