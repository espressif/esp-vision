# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Add single-caller stage timers to generated test sources only."""
from pathlib import Path
import sys

CLOCK = """
#include "esp_timer.h"
unsigned ocr_us[6];
extern "C" void ocr_mark(unsigned stage, int start)
{
    static unsigned begin[6];
    if (stage == 0 && start) {
        for (auto &duration : ocr_us) duration = 0;
    }
    unsigned now = esp_timer_get_time();
    if (start) begin[stage] = now;
    else ocr_us[stage] += now - begin[stage];
}
"""
DECL = 'extern "C" void ocr_mark(unsigned, int);\nextern unsigned ocr_us[6];\n'


def change(src, token, new):
    if src.count(token) != 1:
        raise ValueError(f'expected one occurrence of {token}')
    return src.replace(token, new)


def wrap(src, stage, token):
    return change(src, token, f'ocr_mark({stage}, 1); {token} ocr_mark({stage}, 0);')


def report(method, firmware=False):
    printer = 'mp_printf(MP_PYTHON_PRINTER, ' if firmware else 'printf('
    return (printer + '"STAGE ' + method + ' %u %u %u %u %u %u %u\\n", '
            + ', '.join(f'ocr_us[{i}]' for i in range(6)) + ', unsigned(uxTaskGetStackHighWaterMark(nullptr)));')


def instrument(path):
    src = path.read_text()
    if path.name == 'ocr_recognizer.cpp':
        src = wrap(src, 0, 'status = ocr_rec_image_locked(model, image);')
        src = wrap(src, 1, 'status = model->backend->run(model->execution_mode);')
        src = wrap(src, 2, 'std::memcpy(outputs[0].data, model->outputs[0].data, outputs[0].required_bytes);')
        return CLOCK + src
    if path.name == 'ocr_kernel.c':
        for token, mark in (('size_t previous = 0;', 'ocr_mark(4, 1);'),
                            ('float sum = 0;', 'ocr_mark(5, 1);'),
                            ('++result->emitted;', 'ocr_mark(5, 0);'),
                            ('result->score = result->emitted', 'ocr_mark(4, 0);')):
            src = change(src, token, mark + ' ' + token)
        return 'void ocr_mark(unsigned, int);\n' + src
    if path.name == 'model.cpp':
        src = wrap(src, 0, 'status = m->backend->evl_model_backend::image(m, image);')
        src = wrap(src, 1, 'status = m->backend->run(m->execution_mode);')
        return DECL + wrap(src, 2, 'std::memcpy(outputs[i].data, m->outputs[i].data, m->outputs[i].info.size_bytes);')
    if path.name == 'main.cpp':
        for token, method in (('int64_t copied = esp_timer_get_time();', 'raw'),
                              ('int64_t decoded = esp_timer_get_time();', 'typed')):
            src = change(src, token, token + report(method))
        return DECL + src
    if path.name == 'py_espdl.cpp':
        src = wrap(src, 3, 'values[4] = mp_obj_new_bytes((const byte *)data[i].data, data[i].size_bytes);')
        token = 'return tensor_dict(self, ESP_VISION_LIBS_OUTPUT, outputs);'
        src = change(src, token, 'auto result = tensor_dict(self, ESP_VISION_LIBS_OUTPUT, outputs);'
                     + report('predict', True) + 'return result;')
        token = 'mp_obj_t items[2] = {mp_obj_new_str'
        src = change(src, token, 'ocr_mark(3, 1); ' + token)
        token = 'return mp_obj_new_tuple(2, items);'
        return DECL + '#include "freertos/FreeRTOS.h"\n#include "freertos/task.h"\n' + change(
            src, token, 'auto pair = mp_obj_new_tuple(2, items); ocr_mark(3, 0);' + report('typed', True) + 'return pair;')
    raise ValueError(path)


if __name__ == '__main__':
    original, out = map(Path, sys.argv[1:])
    if original.resolve() == out.resolve():
        raise ValueError('separate build copy required')
    out.write_text(instrument(original))
