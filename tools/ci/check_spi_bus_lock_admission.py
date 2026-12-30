# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Require the SPI bus-lock lost-wakeup fix for Python media + SPI LCD builds."""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

import yaml


SPI_BUS_LOCK_RELATIVE_PATH = Path("components/esp_hw_support/spi_bus_lock.c")
REQUIRED_IDF_MESSAGE = (
    "ESP-VISION media with an SPI LCD requires the ESP-IDF SPI bus-lock fix: "
    "bg_exit_core() must wake a pending LOCK owner after background transfers drain. "
    "Use the fixed ESP-IDF v5.5.6 source or an equivalent backport; the version string "
    "alone is not checked."
)


def _strip_c_comments_and_literals(source: str) -> str:
    """Blank comments and literals while preserving braces and line positions."""
    result = list(source)
    index = 0
    state = "normal"
    while index < len(source):
        current = source[index]
        following = source[index + 1] if index + 1 < len(source) else ""
        if state == "normal":
            if current == "/" and following == "*":
                result[index] = result[index + 1] = " "
                index += 2
                state = "block_comment"
                continue
            if current == "/" and following == "/":
                result[index] = result[index + 1] = " "
                index += 2
                state = "line_comment"
                continue
            if current == '"':
                result[index] = " "
                state = "string"
            elif current == "'":
                result[index] = " "
                state = "character"
        elif state == "block_comment":
            if current == "*" and following == "/":
                result[index] = result[index + 1] = " "
                index += 2
                state = "normal"
                continue
            if current != "\n":
                result[index] = " "
        elif state == "line_comment":
            if current == "\n":
                state = "normal"
            else:
                result[index] = " "
        else:
            quote = '"' if state == "string" else "'"
            if current == "\\":
                result[index] = " "
                if index + 1 < len(source):
                    if source[index + 1] != "\n":
                        result[index + 1] = " "
                    index += 2
                    continue
            elif current == quote:
                result[index] = " "
                state = "normal"
            elif current != "\n":
                result[index] = " "
        index += 1
    return "".join(result)


def _matching_brace(source: str, opening_brace: int) -> int | None:
    depth = 0
    for index in range(opening_brace, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return index
    return None


def has_required_spi_bus_lock_fix(source: str) -> bool:
    """Return whether bg_exit_core wakes a queued LOCK owner after BG drains."""
    clean_source = _strip_c_comments_and_literals(source)
    definition = re.search(r"\bbg_exit_core\s*\([^;{}]*\)\s*\{", clean_source)
    if definition is None:
        return False

    opening_brace = clean_source.find("{", definition.start(), definition.end())
    closing_brace = _matching_brace(clean_source, opening_brace)
    if closing_brace is None:
        return False
    body = clean_source[opening_brace + 1:closing_brace]

    # The LOCK wake must happen only once BG work is gone. Require the BG test
    # and the LOCK branch to be adjacent siblings, not unrelated token matches.
    bg_test = re.search(r"\bif\s*\(\s*status\s*&\s*BG_MASK\s*\)\s*\{", body)
    if bg_test is None:
        return False
    bg_open = body.find("{", bg_test.start(), bg_test.end())
    bg_close = _matching_brace(body, bg_open)
    if bg_close is None or not re.search(r"\bret\s*=\s*false\s*;", body[bg_open + 1:bg_close]):
        return False

    lock_tail = body[bg_close + 1:]
    lock_branch = re.match(
        r"\s*else\s+if\s*\(\s*status\s*&\s*LOCK_MASK\s*\)\s*\{",
        lock_tail,
    )
    if lock_branch is None:
        return False
    lock_open = bg_close + 1 + lock_tail.find("{", lock_branch.start(), lock_branch.end())
    lock_close = _matching_brace(body, lock_open)
    if lock_close is None:
        return False
    lock_body = body[lock_open + 1:lock_close]

    # ESP-IDF may wake the owner through the lock or directly through the
    # output of schedule_core(). The earlier acquiring_dev snapshot can be
    # stale, so accepting an arbitrary local pointer here would be unsafe.
    selected = re.search(r"\bschedule_core\s*\(\s*lock\s*,\s*status\s*,\s*&\s*(\w+)\s*\)", lock_body)
    if selected is None:
        return False
    waiter = re.escape(selected.group(1))
    after_selection = lock_body[selected.end():]
    wake = re.search(
        rf"\bresume_dev_in_isr\s*\(\s*(?:lock\s*->\s*acquiring_dev|{waiter})\s*,\s*do_yield\s*\)",
        after_selection,
    )
    if wake is None:
        return False
    return re.search(r"\bret\s*=\s*true\s*;", after_selection[wake.end():]) is not None


def require_spi_bus_lock_fix(idf_path: Path) -> Path:
    source_path = idf_path / SPI_BUS_LOCK_RELATIVE_PATH
    if not source_path.is_file():
        raise FileNotFoundError(f"ESP-IDF SPI bus-lock source was not found: {source_path}")
    if not has_required_spi_bus_lock_fix(source_path.read_text(encoding="utf-8")):
        raise ValueError(REQUIRED_IDF_MESSAGE)
    return source_path


def board_manager_documents_use_spi_display(documents: list[dict[str, object]]) -> bool:
    """Resolve display_lcd subtype through base YAML and local amendments."""
    display_found = False
    subtype: str | None = None
    for document in documents:
        if not isinstance(document, dict) or not isinstance(document.get("devices", []), list):
            raise ValueError("Board Manager device configuration is not a devices mapping")
        display_entries = [entry for entry in document.get("devices", [])
                           if isinstance(entry, dict) and entry.get("name") == "display_lcd"]
        if len(display_entries) > 1:
            raise ValueError("Duplicate display_lcd entries in Board Manager config")
        if display_entries:
            display_found = True
            if "sub_type" in display_entries[0]:
                subtype = str(display_entries[0]["sub_type"]).lower()
    if not display_found:
        return False
    if subtype is None:
        raise ValueError("Board Manager display_lcd has no resolvable sub_type")
    if subtype not in {"spi", "rgb", "dsi"}:
        raise ValueError(f"Unsupported display_lcd sub_type '{subtype}'; SPI safety cannot be determined")
    return subtype == "spi"


def board_manager_uses_spi_display(yaml_paths: list[Path]) -> bool:
    documents: list[dict[str, object]] = []
    for yaml_path in yaml_paths:
        if not yaml_path.is_file():
            raise FileNotFoundError(f"Board Manager device configuration was not found: {yaml_path}")
        document = yaml.safe_load(yaml_path.read_text(encoding="utf-8"))
        if not isinstance(document, dict):
            raise ValueError(f"Board Manager device configuration is not a mapping: {yaml_path}")
        documents.append(document)
    return board_manager_documents_use_spi_display(documents)


def boardconfig_uses_spi_display(header_path: Path) -> bool:
    if not header_path.is_file():
        raise FileNotFoundError(f"Board configuration header was not found: {header_path}")
    header = _strip_c_comments_and_literals(header_path.read_text(encoding="utf-8"))
    if re.search(r"^\s*#\s*define\s+ESP_VISION_LCD_SPI_HOST\b", header, re.MULTILINE):
        return True
    if re.search(r"\bESP_VISION_LCD_(?:MIPI_DSI_BUS_ID|DATA_WIDTH)\b", header):
        return False
    if re.search(r"\bESP_VISION_LCD_[A-Za-z0-9_]+\b", header):
        raise ValueError("Board LCD transport is not recognized; SPI safety cannot be determined")
    return False


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--idf-path", required=True, type=Path)
    parser.add_argument("--boardconfig-header", type=Path)
    parser.add_argument("--board-devices-yaml", action="append", type=Path, default=[])
    args = parser.parse_args(argv)
    try:
        if args.boardconfig_header and args.board_devices_yaml:
            raise ValueError("Choose a boardconfig header or Board Manager YAML inputs, not both")
        if args.boardconfig_header:
            uses_spi = boardconfig_uses_spi_display(args.boardconfig_header)
        elif args.board_devices_yaml:
            uses_spi = board_manager_uses_spi_display(args.board_devices_yaml)
        else:
            raise ValueError("A boardconfig header or at least one Board Manager YAML input is required")
        if not uses_spi:
            print("ESP-VISION media SPI bus-lock check: not applicable (no SPI LCD configured)")
            return 0
        source_path = require_spi_bus_lock_fix(args.idf_path)
        print(f"ESP-VISION media SPI bus-lock check: passed ({source_path})")
        return 0
    except (OSError, ValueError) as error:
        print(f"ESP-VISION media SPI bus-lock check failed: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
