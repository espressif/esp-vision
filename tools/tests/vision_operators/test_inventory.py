# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
import unittest

from inventory import TABLES, bindings, inventory


def table(entry):
    return ''.join(f'{key}[] = {{{entry}}};' for key in TABLES)


class InventoryTest(unittest.TestCase):
    def test_alias_and_placeholders(self):
        source = '''
        locals_dict_table[] = {
            {MP_ROM_QSTR(MP_QSTR_crop), MP_ROM_PTR(&py_image_crop_obj)},
            {MP_ROM_QSTR(MP_QSTR_scale), MP_ROM_PTR(&py_image_crop_obj)},
            {MP_ROM_QSTR(MP_QSTR_ccm), MP_ROM_PTR(&py_func_unavailable_obj)},
            {MP_ROM_QSTR(MP_QSTR_awb), MP_ROM_PTR(&py_func_unavailable_obj)}
        };
        py_histogram_locals_dict_table[] = {
            {MP_ROM_QSTR(MP_QSTR_bins), MP_ROM_PTR(&py_histogram_bins_obj)}
        };
        globals_dict_table[] = {
            {MP_ROM_QSTR(MP_QSTR_Image), MP_ROM_PTR(&py_image_type)}
        };'''
        rows = {row[1]: row for row in inventory(source, [{'esp_vision_libs_draw_line'}] * 2)}
        self.assertEqual(rows['img.crop'][3], 'img.scale')
        self.assertEqual(rows['img.ccm'][3], '')
        self.assertEqual(rows['img.draw_line'][2], 'absent')
        self.assertEqual(rows['esp_vision_libs_draw_line'][-2:], (1, 1))

    def test_drift(self):
        entry = '{MP_ROM_QSTR(MP_QSTR_a), MP_ROM_PTR(&fn)},'
        with self.assertRaises(ValueError):
            bindings(table(entry * 2), active=True)
        with self.assertRaises(ValueError):
            bindings(table(entry + 'MP_ROM_PTR(other)'))


if __name__ == '__main__':
    unittest.main()
