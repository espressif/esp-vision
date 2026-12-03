/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

/* Scratch for the packed staging image and baseline JPEG decoder state. */
bool evl_jpeg_decode_workspace_bound(size_t decoded_bytes, size_t *workspace_bytes);
