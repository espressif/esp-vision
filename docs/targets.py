# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

"""Target and board capabilities used by the documentation toolchain.

Keep target-dependent API selection tied to the firmware build configuration.
The parsers below intentionally cover only the small CMake patterns used by
ESP-VISION; an unsupported pattern fails the documentation build instead of
silently publishing stale API availability.
"""

import re
from pathlib import Path

DOCS_DIR = Path(__file__).resolve().parent
REPO_ROOT = DOCS_DIR.parent
MICROPYTHON_CMAKE = REPO_ROOT / 'micropython.cmake'
MP_CONFIG_PORT = REPO_ROOT / 'overlay/micropython/ports/esp32/mpconfigport.h'
LIBS_DEFAULTS = MP_CONFIG_PORT.parent / 'boards' / 'sdkconfig.esp_vision_libs'
BOARD_ROOT = REPO_ROOT / 'boards'
# Each board's MicroPython-port files live under boards/<BOARD>/port/ and are
# projected onto ports/esp32/boards/<BOARD>/ at build time.
MP_BOARD_ROOT = BOARD_ROOT

TARGETS = ('esp32s31', 'esp32p4', 'esp32s3')
DOCUMENTED_MODULES = ('sensor', 'image', 'display', 'lcd_touch', 'espdl', 'tflite', 'imageio', 'h264', 'rtsp', 'uvc', 'storage')

_SOURCE_MODULES = {
    'py_sensor': 'sensor',
    'py_image': 'image',
    'py_display': 'display',
    'py_lcd_touch': 'lcd_touch',
    'py_espdl': 'espdl',
    'py_tflite': 'tflite',
    'py_imageio': 'imageio',
    'py_h264': 'h264',
    'py_rtsp': 'rtsp',
    'py_uvc': 'uvc',
    'py_storage': 'storage',
}


def _modules_from_source_block(block):
    names = re.findall(r'/([A-Za-z0-9_]+)\.(?:c|cpp)\b', block)
    return {_SOURCE_MODULES[name] for name in names if name in _SOURCE_MODULES}


def _read_module_targets(board_targets, board_libs):
    text = MICROPYTHON_CMAKE.read_text(encoding='utf-8')
    common_match = re.search(
        r'set\(ESP_VISION_MODULE_SOURCES(?P<body>.*?)^\)',
        text,
        flags=re.MULTILINE | re.DOTALL,
    )
    if common_match is None:
        raise RuntimeError(
            'Cannot find ESP_VISION_MODULE_SOURCES in {}'.format(MICROPYTHON_CMAKE)
        )

    modules = {
        target: set(_modules_from_source_block(common_match.group('body')))
        for target in TARGETS
    }
    conditional_blocks = re.finditer(
        r'^if\((?P<condition>[^\n]+)\)[ \t]*\n[ \t]*'
        r'list\(APPEND ESP_VISION_MODULE_SOURCES(?P<body>[^)]*)\)\s*'
        r'endif\(\)',
        text,
        flags=re.MULTILINE,
    )
    for match in conditional_blocks:
        condition_targets = set(
            re.findall(r'IDF_TARGET\s+STREQUAL\s+"([^"]+)"', match.group('condition'))
        )
        block_modules = _modules_from_source_block(match.group('body'))
        if not block_modules:
            continue
        condition = match.group('condition')
        if re.fullmatch(r'CONFIG_ESP_VISION_LIBS_\w+', condition):
            condition_targets = {
                target for target, boards in board_targets.items()
                if any(condition in board_libs[board] for board in boards)
            }
        elif not condition_targets:
            raise RuntimeError('Unsupported module source condition: {}'.format(condition))
        for target in condition_targets:
            if target in modules:
                modules[target].update(block_modules)

    return {
        target: tuple(module for module in DOCUMENTED_MODULES if module in modules[target])
        for target in TARGETS
    }


def _read_board_targets():
    boards = {target: [] for target in TARGETS}
    for path in sorted(MP_BOARD_ROOT.glob('*/port/mpconfigboard.cmake')):
        board_name = path.parent.parent.name
        if board_name in ('TEMPLATE', 'EQUES_EQ5M'):  # Template and unpublished boards
            continue
        text = path.read_text(encoding='utf-8')
        match = re.search(r'set\(IDF_TARGET\s+([A-Za-z0-9_]+)\)', text)
        if match and match.group(1) in boards:
            boards[match.group(1)].append(board_name)
    return {target: tuple(names) for target, names in boards.items()}


def enabled_libs_defaults(board):
    """Read Libs options from the board presets and the shared firmware defaults."""
    board_dir = BOARD_ROOT / board
    config = board_dir / 'port' / 'mpconfigboard.cmake'
    defaults = re.search(r'^[ \t]*set\(SDKCONFIG_DEFAULTS\s+(.*?)\)', config.read_text(encoding='utf-8'),
                         re.MULTILINE | re.DOTALL)
    if defaults is None:
        raise RuntimeError('Cannot find SDKCONFIG_DEFAULTS in {}'.format(config))

    # idf_ext.py projects board port files and copies the Board Manager defaults
    # over the matching board path before CMake reads it.
    prefix = r'^[ \t]*boards/{}/(sdkconfig\.[\w.-]+)[ \t]*$'.format(re.escape(board))
    fragments = []
    for name in re.findall(prefix, defaults.group(1), re.MULTILINE):
        board_manager = board_dir / 'bmgr' / name
        if name == 'sdkconfig.defaults.board' and board_manager.is_file():
            fragments.append(board_manager)
        else:
            fragments.append(board_dir / 'port' / name)
    fragments.append(LIBS_DEFAULTS)
    contents = '\n'.join(path.read_text(encoding='utf-8') for path in fragments)
    pattern = r'^(?:(CONFIG_ESP_VISION_LIBS_\w+)=(y|n)|# (CONFIG_ESP_VISION_LIBS_\w+) is not set)[ \t]*$'
    values = {key or unset: value == 'y' for key, value, unset in re.findall(pattern, contents, re.MULTILINE)}
    return {key for key, enabled in values.items() if enabled}


_BOARD_TARGETS = _read_board_targets()
_BOARD_LIBS = {board: enabled_libs_defaults(board) for boards in _BOARD_TARGETS.values() for board in boards}
_MODULE_TARGETS = _read_module_targets(_BOARD_TARGETS, _BOARD_LIBS)

TARGET_CAPABILITIES = {
    target: {
        'modules': _MODULE_TARGETS[target],
        'boards': _BOARD_TARGETS[target],
        'barcode_boards': tuple(
            board for board in _BOARD_TARGETS[target]
            if 'CONFIG_ESP_VISION_LIBS_BARCODE' in _BOARD_LIBS[board]
        ),
    }
    for target in TARGETS
}

for _target, _capabilities in TARGET_CAPABILITIES.items():
    if not _capabilities['boards']:
        raise RuntimeError(
            'No MicroPython board maps to documentation target {!r}'.format(_target)
        )

# Describe board-dependent APIs on chips with at least one enabled board.
# The board support table identifies which standard profiles enable them.
_barcode_targets = tuple(
    target for target in TARGETS if TARGET_CAPABILITIES[target]['barcode_boards']
)

SYMBOL_TARGETS = {
    'image': {
        'classes': {
            'barcode': _barcode_targets,
        },
        'methods': {
            'Image.find_barcodes': _barcode_targets,
        },
        'constants': {
            name: _barcode_targets
            for name in (
                'EAN2', 'EAN5', 'EAN8', 'UPCE', 'ISBN10', 'UPCA', 'EAN13',
                'ISBN13', 'I25', 'DATABAR', 'DATABAR_EXP', 'CODABAR',
                'CODE39', 'PDF417', 'CODE93', 'CODE128',
            )
        },
    },
}

# Standard MicroPython modules are controlled separately by mpconfigport.h,
# board mpconfigboard.h overrides, ESP-IDF version checks, and SoC capability
# macros. They cannot be filtered accurately from the target alone.
STANDARD_PORT_CONFIG_SOURCES = (
    MP_CONFIG_PORT,
    MP_BOARD_ROOT,
)


def module_targets(module):
    """Return targets whose firmware build includes ``module``."""
    return tuple(
        target for target in TARGETS
        if module in TARGET_CAPABILITIES[target]['modules']
    )


def only_expression(targets):
    """Return a Sphinx ``only`` expression for a sequence of target tags."""
    return ' or '.join(targets)


def unavailable_module_pages(target):
    """Return API page paths for modules not compiled for ``target``."""
    available = TARGET_CAPABILITIES[target]['modules']
    return [
        'api-reference/{}.rst'.format(module)
        for module in DOCUMENTED_MODULES
        if module not in available
    ]
