# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Create P4 measurement hooks only in a dedicated, disposable source copy."""
import argparse
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[3]
LIB = Path('components/esp_vision_libs/src')
OPTIONS = ('IMAGE CODEC FEATURES RGB565_PIE CONVERSION_PIE MEDIAN_PIE MORPHOLOGY_PIE '
           'THRESHOLD_PIE THRESHOLD_INPLACE_PIE AREA_PIE DRAW_COMPOSITE_PIE DRAW_FILL_PIE '
           'TEMPLATE_PIE PPA_FILL PPA_BLEND PPA_SRM').split()
DECL = """
extern int evtest_enabled;
extern void evtest_record(unsigned kind);
"""
COUNTERS = """
// Single foreground task only. Count completed work, never eligibility checks.
int evtest_enabled = 1;
volatile unsigned evtest_pie;
static unsigned calls, kinds;
void evtest_record(unsigned kind) { ++calls; kinds |= kind; }
void evtest_reset(int enable) { evtest_enabled = enable; evtest_pie = calls = kinds = 0; }
unsigned evtest_hits(void) { return evtest_pie + calls; }
unsigned evtest_mask(void) { return kinds | (evtest_pie ? 1U : 0U); }
"""
PY_API = """
extern void evtest_reset(int);
extern unsigned evtest_hits(void);
extern unsigned evtest_mask(void);
static mp_obj_t py_ab(size_t n, const mp_obj_t *v) {
    if (!n) return mp_obj_new_int_from_uint(evtest_hits());
    int mode = mp_obj_get_int(v[0]);
    if (mode == 2) return mp_obj_new_int_from_uint(evtest_mask());
    evtest_reset(mode);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(py_ab_obj, 0, 1, py_ab);
"""


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError('unexpected source for ' + old)
    return text.replace(old, new)


def instrument(dest):
    if dest == ROOT or not (dest / '.git').exists():
        raise ValueError('Use a separate test checkout')

    outputs = {}

    def edit(path, changes, prefix=''):
        text = (ROOT / path).read_text()
        for old, new in changes:
            text = replace(text, old, new)
        outputs[Path(path)] = prefix + text

    edit(LIB / 'backends/riscv_pie/bitwise.c', [
        ('if (xPortInIsrContext()', 'if (!evtest_enabled || xPortInIsrContext()'),
    ], COUNTERS)
    # t0 and t1 are caller-saved and no return value is held in them.
    for path in (ROOT / LIB / 'backends/riscv_pie').glob('*.S'):
        asm, hits = re.subn(r'(?m)^    ret[ \t]*$', '''    la t0, evtest_pie
    lw t1, 0(t0)
    addi t1, t1, 1
    sw t1, 0(t0)
    ret''', path.read_text())
        if not hits:
            raise ValueError(path)
        outputs[path.relative_to(ROOT)] = asm
    edit(LIB / 'backends/ppa/evl_ppa.c', [
        ('#if CONFIG_IDF_TARGET_ESP32P4\n    return true;', '#if CONFIG_IDF_TARGET_ESP32P4\n    return evtest_enabled != 3;'),
        ('return !atomic_load_explicit(&s_users', 'return evtest_enabled && !atomic_load_explicit(&s_users'),
        ('    ppa_release();\n    return status;', '    if (status == ESP_VISION_LIBS_OK) evtest_record(2);\n    ppa_release();\n    return status;'),
    ], DECL)
    # Mode 3 retains the old PPA preference and scalar row-copy fallback.
    edit(LIB / 'image/image_transform.c', [
        ('const bool copy = source->format', 'const bool copy = evtest_enabled != 3 && source->format'),
    ], DECL)
    edit(LIB / 'backends/imlib/image/image_drawing.c', [
        ('if (pie && !((uintptr_t)row & (pixel_bytes - 1U)))', 'if (evtest_enabled != 3 && pie && !((uintptr_t)row & (pixel_bytes - 1U)))'),
        ('if (!mask && r->image->format != ESP_VISION_LIBS_GRAY1)',
         'if (evtest_enabled != 3 && !mask && r->image->format != ESP_VISION_LIBS_GRAY1)'),
    ], DECL)
    edit(LIB / 'image/image_math.c', [
        ('const bool copy = rgb565', 'const bool copy = evtest_enabled != 3 && rgb565'),
        ('if (operand->kind != ESP_VISION_LIBS_OPERAND_IMAGE || src->format != ESP_VISION_LIBS_GRAY8',
         'if (!evtest_enabled || operand->kind != ESP_VISION_LIBS_OPERAND_IMAGE || src->format != ESP_VISION_LIBS_GRAY8'),
        ('    uint32_t sy = y.phase;', '    evtest_record(8);\n    uint32_t sy = y.phase;'),
    ], DECL)
    edit(LIB / 'backends/imlib/codec/image_codec.c', [
        ('if (a->info.decoded_format == a->destination->format)',
         'if (evtest_enabled && a->info.decoded_format == a->destination->format)'),
        ('if (pixels) {', 'if (pixels) { evtest_record(16);'),
    ], DECL)
    # Mode 4 keeps the stock IDF limited-range matrix on the same JPEG hardware.
    edit(LIB / 'backends/hw_jpeg/decoder.c', [
        ('if (color) {\n        atomic_store(&full_range_engine, engine);',
         'if (color && evtest_enabled != 4) {\n        atomic_store(&full_range_engine, engine);'),
    ], DECL)
    edit('platform/jpeg.c', [
        ('    *jpeg_size = out_size;', '    evtest_record(4);\n    *jpeg_size = out_size;'),
        ('    if (!esp_vision_camera_is_vm_task() || (uintptr_t)source->data % 16',
         '    if (!evtest_enabled || !esp_vision_camera_is_vm_task() || (uintptr_t)source->data % 16'),
        ('    esp_vision_jpeg_free_cpu_buffer();\n    ret = s_jpeg_hw_unavailable',
         '    if (!evtest_enabled) return esp_vision_jpeg_encode_cpu(source, quality, jpeg_buf, jpeg_size);\n'
         '    esp_vision_jpeg_free_cpu_buffer();\n    ret = s_jpeg_hw_unavailable'),
    ], DECL)
    marker = 'static const mp_rom_map_elem_t globals_dict_table[] = {'
    edit('modules/py_image.c', [(marker, PY_API + marker + '\n    {MP_ROM_QSTR(MP_QSTR__ab), MP_ROM_PTR(&py_ab_obj)},')])
    for path in ['boards/ESP32_P4X_EYE/port/sdkconfig.p4x_eye', 'tools/tests/vision_libs_p4_accel/sdkconfig.defaults']:
        text = (ROOT / path).read_text()
        for opt in OPTIONS + (['BARCODE'] if 'accel' in path else []):
            key = 'CONFIG_ESP_VISION_LIBS_' + opt
            if key + '=' not in text:
                text += key + '=y\n'
        outputs[Path(path)] = text

    # Preflight the entire set before touching another worktree.
    for path in outputs:
        target = dest / path
        if target.resolve() != target or target.read_bytes() != (ROOT / path).read_bytes():
            raise ValueError(f'Use an unmodified checkout of the same revision: {path}')
    for path, text in outputs.items():
        (dest / path).write_text(text)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('test_checkout', type=Path)
    instrument(parser.parse_args().test_checkout.resolve())
