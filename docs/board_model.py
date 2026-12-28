# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

"""Single source of derived board capability data for ESP-VISION.

The *raw* truth is the firmware configuration itself (``boards/<BOARD>/...``
config files plus the registries below). :func:`board_info` assembles the
normalized capability record, using the Libs default reader in ``targets``.

Every downstream renderer must consume :func:`board_info` rather than
re-parsing the firmware config or hand-copying the data:

  - ``docs/gen_board_support.py``     -> RST board support tables (docs build)
  - ``tools/ci/launchpad/generate_launchpad.py`` -> config.toml ``[website]``

Keeping the parsing here (and nowhere else) is what guarantees the docs tables
and the website board matrix can never drift apart: they are two renderings of
the same derived data.
"""

import json
import re

from targets import BOARD_ROOT, MP_BOARD_ROOT, MP_CONFIG_PORT, REPO_ROOT, TARGET_CAPABILITIES, enabled_libs_defaults

LOCAL_STATIC_PREFIX = '../../_static/'
WEBSITE_STATIC_PREFIX = (
    'https://raw.githubusercontent.com/espressif/esp-vision/master/docs/_static/'
)

BOARD_IMAGES = {
    'ESP32_P4X_EYE': (
        'https://raw.githubusercontent.com/espressif/esp-dev-kits/master/'
        'docs/_static/esp32-p4-eye/esp32-p4-eye-isometric.png'
    ),
    'ESP32_P4X_FUNCTION_EV_BOARD': (
        'https://raw.githubusercontent.com/espressif/esp-dev-kits/master/'
        'docs/_static/esp32-p4x-function-ev-board/'
        'esp32-p4x-function-ev-board-isometric_v1.6.png'
    ),
    'ESP32_S31_KORVO': (
        'https://raw.githubusercontent.com/espressif/esp-dev-kits/master/'
        'docs/_static/esp32-s31-korvo-1/esp32-s31-korvo-1-isometric.png'
    ),
    'ESP32_S3_EYE': (
        'https://raw.githubusercontent.com/espressif/esp-who/master/'
        'docs/_static/get-started/ESP32-S3-EYE-isometric.png'
    ),
    'ESP32_S3_DEVKITC_UVC': '../../_static/boards/ESP32_S3_DEVKITC_UVC/ESP32-S3-DEVKITC-UVC.png',
    'ESP32_P4X_VISION': '../../_static/boards/ESP32_P4X_VISION/ESP32-P4X-VISION.png',
    'EQUES_EQ5M': '../../_static/boards/EQUES_EQ5M/EQUES-EQ5M.jpg',
    'AtomS3R-M12': '../../_static/boards/AtomS3R-M12/AtomS3R-M12.png',
    'ESP32_S31_CHATBOT': '../../_static/ESP-VISION_logo.svg',
    'ESP32_S31_MOSAICO': (
        'https://raw.githubusercontent.com/espressif/esp-dev-kits/master/'
        'docs/_static/esp-mosaico/esp-mosaico-v1.2-isometric.png'
    ),
}

# Canonical (English) getting-started URL override; falls back to board.json's
# url. The website swaps /en/ <-> /zh_CN/ per locale.
BOARD_URLS = {
    'ESP32_S3_EYE': (
        'https://github.com/espressif/esp-who/blob/master/docs/en/get-started/'
        'ESP32-S3-EYE_Getting_Started_Guide.md'
    ),
    'ESP32_S31_KORVO': (
        'https://docs.espressif.com/projects/esp-dev-kits/en/latest/'
        'esp32s31/esp32-s31-korvo-1/index.html'
    ),
    'ESP32_S31_MOSAICO': (
        'https://docs.espressif.com/projects/esp-vision/en/latest/'
        'esp32s31/target-support/index.html'
    ),
    'ESP32_P4X_VISION': (
        'https://docs.espressif.com/projects/esp-vision/en/latest/esp32p4/index.html'
    ),
    'AtomS3R-M12': 'https://docs.m5stack.com/en/core/AtomS3R-M12',
}

CHIP_NAMES = {
    'esp32p4': 'ESP32-P4',
    'esp32s3': 'ESP32-S3',
    'esp32s31': 'ESP32-S31',
}

PORT_FEATURES = (
    ('MICROPY_PY_NETWORK', 'network'),
    ('MICROPY_PY_NETWORK_WLAN', 'WLAN'),
    ('MICROPY_PY_MACHINE_I2C', 'I2C'),
    ('MICROPY_PY_MACHINE_SPI', 'SPI'),
    ('MICROPY_PY_MACHINE_UART', 'UART'),
    ('MICROPY_PY_MACHINE_PWM', 'PWM'),
    ('MICROPY_PY_MACHINE_WDT', 'WDT'),
)

PY_IMAGE_CONFIG = REPO_ROOT / 'modules' / 'py_image_config.h'
VISION_GROUPS = {
    'CONFIG_ESP_VISION_LIBS_IMAGE': ('pixel/math', 'filters'),
    'CONFIG_ESP_VISION_LIBS_FEATURES': ('geometry', 'template matching', 'QR code', 'AprilTag'),
    'CONFIG_ESP_VISION_LIBS_BARCODE': ('barcode',),
}


def _enabled_options(default_config, board_config):
    """Apply explicit board 0/1 settings over the shared feature defaults."""
    pattern = (r'^[ \t]*#define[ \t]+([A-Za-z0-9_]+)'
               r'[ \t]+\(?([01])\)?[ \t]*(?://|/\*|$)')
    defaults = dict(re.findall(pattern, default_config.read_text(encoding='utf-8'), re.MULTILINE))
    defaults.update(re.findall(pattern, board_config.read_text(encoding='utf-8'), re.MULTILINE))
    return {name for name, value in defaults.items() if value == '1'}


def _website_image(image):
    if image.startswith(LOCAL_STATIC_PREFIX):
        return WEBSITE_STATIC_PREFIX + image[len(LOCAL_STATIC_PREFIX):]
    return image


def board_info(board, target):
    """Normalize one board's firmware config into a capability record.

    This is the single derivation point; do not re-implement parsing elsewhere.
    """
    metadata = json.loads(
        (MP_BOARD_ROOT / board / 'port' / 'board.json').read_text(encoding='utf-8')
    )
    port_macros = _enabled_options(MP_CONFIG_PORT, MP_BOARD_ROOT / board / 'port' / 'mpconfigboard.h')
    libs_defaults = enabled_libs_defaults(board)
    image_options = _enabled_options(PY_IMAGE_CONFIG, BOARD_ROOT / board / 'boardconfig.h')
    modules = TARGET_CAPABILITIES[target]['modules']
    if any(re.search(r'#define\s+' + name + r'\s+\(?0\)?\s*(?://.*)?$',
                     (MP_BOARD_ROOT / board / 'port' / 'mpconfigboard.h').read_text(),
                     re.MULTILINE)
           for name in ('MICROPY_HW_ENABLE_USBDEV', 'MICROPY_HW_USB_UVC')):
        modules = tuple(module for module in modules if module != 'uvc')
    if 'ESP_VISION_PY_IMAGEIO' not in image_options:
        modules = tuple(module for module in modules if module != 'imageio')
    image = BOARD_IMAGES[board]
    return {
        'name': metadata['product'],
        'url': BOARD_URLS.get(board, metadata.get('url', '')),
        'chip': CHIP_NAMES[target],
        'image': image,
        'website_image': _website_image(image),
        'modules': modules,
        'port_features': tuple(
            label for macro, label in PORT_FEATURES if macro in port_macros
        ),
        'vision_features': tuple(
            label for config, labels in VISION_GROUPS.items() if config in libs_defaults for label in labels
        ),
        'line_segments': ('CONFIG_ESP_VISION_LIBS_FEATURES' in libs_defaults
                           and 'ESP_VISION_PY_LINE_SEGMENTS' in image_options),
        'image_file_io': 'ESP_VISION_PY_IMAGE_FILE_IO' in image_options,
    }


def iter_boards():
    """Yield ``(target, board, board_info(...))`` for every configured board."""
    for target, capabilities in TARGET_CAPABILITIES.items():
        for board in capabilities['boards']:
            yield target, board, board_info(board, target)
