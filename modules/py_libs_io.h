/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#pragma once
struct image;
struct rectangle;
void py_libs_load_image(struct image *image, const char *path);
void py_libs_save_image(struct image *image, const char *path, const struct rectangle *roi, int quality);
