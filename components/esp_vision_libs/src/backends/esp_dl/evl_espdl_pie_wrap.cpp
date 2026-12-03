/* SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0 */
#include "evl_espdl_pie_guard.hpp"

extern "C" void __real_dl_esp32p4_cfg_round(round_mode_t mode);
extern "C" void __real_dl_esp32p4_cfg_misalign(misalign_mode_t store, misalign_mode_t load);

extern "C" void __wrap_dl_esp32p4_cfg_round(round_mode_t mode)
{
    evl_espdl_pie_guard::before_setter();
    __real_dl_esp32p4_cfg_round(mode);
}

extern "C" void __wrap_dl_esp32p4_cfg_misalign(misalign_mode_t store, misalign_mode_t load)
{
    evl_espdl_pie_guard::before_setter();
    __real_dl_esp32p4_cfg_misalign(store, load);
}
