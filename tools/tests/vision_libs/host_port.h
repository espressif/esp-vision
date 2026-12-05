/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#ifndef VISION_LIBS_TEST_HOST_PORT_H
#define VISION_LIBS_TEST_HOST_PORT_H
#include "evl_port.h"
#include <stdbool.h>
void test_port_reset(void);
void test_port_fail_at(size_t call);
void test_port_disable_pool(evl_pool_t pool, bool disable);
size_t test_port_calls(void);
size_t test_port_live(evl_pool_t pool);
size_t test_port_blocks(void);
#ifdef EVL_FEATURE_TEST_HOOKS
unsigned test_port_feature_scans(void);
#endif
#endif
