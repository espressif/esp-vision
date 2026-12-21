# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

"""ESP-VISION idf.py project extension.

This file lets developers run ESP-IDF's native idf.py commands from the
ESP-VISION repository root while the actual CMake project remains the
generated MicroPython ESP32 port under build/micropython/.
"""

from __future__ import annotations

import filecmp
from functools import partial
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import time
from typing import Any

import click

# CMake also invokes this file as ESPTOOL_WRAPPER, outside idf.py's sys.path.
if __name__ == "__main__":
    sys.path.insert(0, os.path.join(os.environ["IDF_PATH"], "tools"))

from idf_py_actions.errors import FatalError


DEFAULT_BOARD = "ESP32_P4X_EYE"
MP_BASE_REF = "v1.28.0"
MP_BASE_COMMIT = "e0e9fbb17ed6fd06bb76e266ae554784c9c80804"
ESP_VISION_ACTIONS = {
    "all",
    "app",
    "app-flash",
    "clean",
    "erase-flash",
    "flash",
    "fullclean",
    "menuconfig",
    "monitor",
    "reconfigure",
    "size",
}
PASSTHROUGH_ACTIONS = {"docs", "help", "python-clean"}
# IDF Component Manager inserts this task after a requested fullclean.
INTERNAL_ACTIONS = {"remove_managed_components"}
SUPPORTED_ACTIONS_HELP = (
    "build, app, flash, app-flash, monitor, menuconfig, clean, fullclean, reconfigure, size, "
    "erase-flash"
)

# Runtime product suffix, esptool chip name, possible ROM USB PIDs. S3 CDC
# shares 0x1001 with hardware USB-Serial/JTAG, so PID alone is insufficient.
OTG_BOARDS = {
    "ESP32_P4X_EYE": ("ESP32-P4X-EYE", "ESP32-P4", (0x0012,)),
    "ESP32_S31_KORVO": ("ESP32-S31-Korvo-1", "ESP32-S31", (0x0020,)),
    "ESP32_S31_MOSAICO": ("ESP32-S31-MOSAICO", "ESP32-S31", (0x0020,)),
    "ESP32_S3_EYE": ("ESP32-S3-EYE", "ESP32-S3", (0x0009, 0x1001)),
    "AtomS3R-M12": ("AtomS3R-M12", "ESP32-S3", (0x0009, 0x1001)),
}


def usb_ports() -> list[Any]:
    from serial.tools.list_ports import comports

    return [port for port in comports() if port.vid == 0x303A]


def usb_identity(port: Any) -> tuple[str, str]:
    serial = re.sub("[:-]", "", port.serial_number or "").lower()
    # Strip the configuration/interface suffix, which can change in ROM.
    location = re.sub(r":(?:\d+|x)\.\d+$", "", port.location or "")
    return serial, location


def runtime_board(port: Any) -> str | None:
    for board, (product, chip, _) in OTG_BOARDS.items():
        pids = (0x1001,) if chip == "ESP32-S3" else (0x4003, 0x4023)
        if port.pid in pids and (port.product or "").removesuffix(" ESP-Iris") == f"ESP-VISION {product}":
            return board
    return None


def select_otg_runtime(board: str, path: str | None) -> Any:
    # Only inspect descriptors. Never open ports during build or discovery.
    matches = []
    for port in usb_ports():
        if path and os.path.realpath(path) != os.path.realpath(port.device):
            continue
        actual = runtime_board(port)
        if actual == board:
            matches.append(port)
        elif path and actual:
            raise FatalError(f"{path} is running {actual}, not the selected {board}")
    if len(matches) > 1:
        raise FatalError("Multiple ESP-VISION USB-OTG devices match. Select one with -p PORT.")
    if not matches:
        return None
    serial, location = usb_identity(matches[0])
    if not re.fullmatch("[0-9a-f]{12}", serial) or not location:
        raise FatalError("Cannot identify the USB-OTG device. Enter ROM manually and specify its port with -p.")
    return matches[0]


def wait_otg_port(runtime: Any, board: str, *, rom: bool) -> Any:
    state = "ROM download" if rom else "ESP-VISION runtime after flashing"
    start = time.monotonic()
    # Fail promptly when old firmware ignores DTR/RTS. Once the port
    # disappears, a busy hub can take much longer to enumerate it again.
    timeout = 10
    announced = False
    while (elapsed := time.monotonic() - start) < timeout:
        matches = [port for port in usb_ports() if usb_identity(port) == usb_identity(runtime)]
        if len(matches) > 1:
            raise FatalError("Ambiguous USB-OTG re-enumeration for the selected board")
        if matches:
            port = matches[0]
            if rom:
                ready = port.pid in OTG_BOARDS[board][2] and not runtime_board(port)
            else:
                ready = runtime_board(port) == board
            # Linux exposes the tty in sysfs before udev applies permissions.
            # Opening it to probe readiness would also toggle DTR/RTS.
            if ready and (os.name != "posix" or os.access(port.device, os.R_OK | os.W_OK)):
                return port
        if not matches or ready:
            timeout = 120
        if elapsed >= 10 and not announced:
            print(f"[ESP-VISION] Waiting for {state} at USB location {usb_identity(runtime)[1]}", flush=True)
            announced = True
        time.sleep(0.1)
    raise FatalError(f"Timed out waiting for {state} on the same USB device as {runtime.device}. "
                     "Check BOOT/RESET and select the current port with -p.")


def prepare_otg_rom(runtime: Any, board: str) -> Any:
    from esptool.reset import USBJTAGSerialReset
    import serial

    print(f"[ESP-VISION] Requesting USB-OTG ROM download on {runtime.device}", flush=True)
    try:
        with serial.Serial(runtime.device, 115200, timeout=1, exclusive=True) as port:
            # Send the official sequence once. Never reopen a detached tty by name.
            USBJTAGSerialReset(port).reset()
    except OSError as exc:
        raise FatalError(f"USB-OTG reset failed on {runtime.device}: {exc}") from exc

    return wait_otg_port(runtime, board, rom=True)


OTG_PORT = "esp-vision-otg://selected"


def flash_otg(callback: Any, runtime: Any, action: str, ctx: Any, args: Any, **options: Any) -> None:
    # IDF 5.5 can build inside the flash target. Pass the selected identity
    # through to esptool, leaving the device running until Ninja is done.
    # A stale configuration without our wrapper cannot open a real serial port.
    original_port = args.port
    args.port = OTG_PORT
    os.environ["ESP_VISION_OTG_RUNTIME"] = json.dumps([args.board, runtime.device, *usb_identity(runtime)])
    try:
        callback(action, ctx, args, **options)
    finally:
        os.environ.pop("ESP_VISION_OTG_RUNTIME", None)
        args.port = original_port

    with open(os.path.join(args.build_dir, "flasher_args.json"), encoding="utf-8") as file:
        after = json.load(file)["extra_esptool_args"]["after"]
    if after.replace("_", "-") == "hard-reset":
        args.port = wait_otg_port(runtime, args.board, rom=False).device
        print(f"[ESP-VISION] USB-OTG runtime returned on {args.port}")


def program_otg(argv: list[str], board: str, device: str, mac: str, location: str) -> None:
    import esptool

    chip = OTG_BOARDS[board][1]
    if argv[argv.index("--chip") + 1] != chip.lower().replace("-", ""):
        raise FatalError("Build target does not match the selected USB-OTG board")
    if any(arg.replace("_", "-") == "--before=no-reset" for arg in argv):
        raise FatalError("Reset disabled in sdkconfig. Enter ROM manually and select its port with -p.")
    runtime = select_otg_runtime(board, device)
    if not runtime or usb_identity(runtime) != (mac, location):
        raise FatalError("Selected USB-OTG device changed during the build")
    rom = prepare_otg_rom(runtime, board)

    legacy = esptool.__version__.startswith("4.")
    mode = "no_reset" if legacy else "no-reset"
    argv[argv.index(OTG_PORT)] = rom.device
    argv = ["--before=" + mode if arg.startswith("--before=") else arg for arg in argv]
    reset = "--after=hard_reset" if legacy else "--after=hard-reset"
    reboot = reset in argv
    if reboot:
        argv[argv.index(reset)] = "--after=no_reset_stub" if legacy else "--after=no-reset-stub"

    # Use one connection for identification, IDF's write and verification,
    # and the final reset. Never reopen a detached tty by name.
    with esptool.detect_chip(rom.device, connect_mode=mode, connect_attempts=3) as loader:
        if loader.CHIP_NAME != chip or bytes(loader.read_mac()).hex() != mac:
            raise FatalError("USB-OTG ROM chip or factory MAC does not match the selected device")
        print(f"[ESP-VISION] Verified {chip} ROM on {rom.device}", flush=True)
        esptool.main(argv, esp=loader)
        if not reboot:
            return
        # LP_SYSTEM_REG_FORCE_DOWNLOAD_BOOT survives watchdog reset. Leave
        # it set until the write is verified, then preserve all unrelated bits.
        if chip in ("ESP32-P4", "ESP32-S31"):
            address = 0x50110008 if chip == "ESP32-P4" else 0x20700008
            before = loader.read_reg(address)
            if before & 4:
                loader.write_reg(address, 0, 4)
            if loader.read_reg(address) != (before & ~4):
                raise FatalError("USB-OTG normal boot latch verification failed")
        try:
            loader.hard_reset()
        except OSError as exc:
            # USB can detach during reset. The parent still requires the
            # selected runtime to re-enumerate before reporting success.
            print(f"[ESP-VISION] USB disconnected during reset ({exc}), waiting for runtime")


def esptool_wrapper(tool: str, *args: str) -> None:
    if OTG_PORT not in args:
        # IDF 5 passes a script path, IDF 6 a module. Forward other calls
        # unchanged, including elf2image and direct UART/USB-Serial-JTAG.
        command = [tool] if tool.endswith(".py") else ["-m", tool]
        os.execv(sys.executable, [sys.executable, *command, *args])

    import esptool

    try:
        program_otg(list(args), *json.loads(os.environ["ESP_VISION_OTG_RUNTIME"]))
    except (OSError, FatalError, esptool.FatalError) as exc:
        raise SystemExit(f"USB-OTG programming failed: {exc}") from exc


def action_extensions(base_actions: dict[str, Any], project_path: str = os.getcwd()) -> dict[str, Any]:
    root = os.path.realpath(project_path)
    boards_dir = os.path.join(root, "boards")
    mp_repo = os.path.join(root, "lib", "micropython")
    mp_overlay = os.path.join(root, "overlay", "micropython")
    mp_component_yml = os.path.join(root, "overlay", "component_yml")
    components_dir = os.path.join(root, "components")

    def supported_boards() -> list[str]:
        if not os.path.isdir(boards_dir):
            return []

        boards = []
        for name in sorted(os.listdir(boards_dir)):
            # boards/<name>/port/ holds the MicroPython-port files and marks a
            # buildable board; it is projected onto the port at prepare time.
            port_path = os.path.join(boards_dir, name, "port")
            if os.path.isdir(port_path):
                boards.append(name)
        return boards

    board_choices = supported_boards() or [DEFAULT_BOARD]

    def idf_version() -> str:
        version = os.environ.get("ESP_IDF_VERSION")
        if version:
            return version

        version_cmake = os.path.join(os.environ.get("IDF_PATH", ""), "tools", "cmake", "version.cmake")
        values: dict[str, str] = {}
        if os.path.exists(version_cmake):
            pattern = re.compile(r"^\s*set\s*\(\s*IDF_VERSION_(MAJOR|MINOR|PATCH)\s+(\d+)")
            with open(version_cmake, encoding="utf-8") as f:
                for line in f:
                    match = pattern.match(line)
                    if match:
                        values[match.group(1)] = match.group(2)

        if "MAJOR" in values and "MINOR" in values:
            version = f"{values['MAJOR']}.{values['MINOR']}"
            os.environ["ESP_IDF_VERSION"] = version
            return version

        raise FatalError("ESP_IDF_VERSION is not set; source the ESP-IDF export script before running idf.py")

    def ensure_idf_version_env() -> str:
        version = idf_version()
        if not os.environ.get("IDF_VERSION"):
            os.environ["IDF_VERSION"] = version
        return version

    def validate_board(board: str) -> str:
        if board not in board_choices:
            raise FatalError(
                "Unsupported BOARD '{}'. Supported boards: {}".format(board, ", ".join(board_choices))
            )

        required_paths = [
            os.path.join(boards_dir, board, "manifest.py"),
            os.path.join(boards_dir, board, "port", "mpconfigboard.cmake"),
        ]
        for path in required_paths:
            if not os.path.exists(path):
                raise FatalError(f"Board {board} is missing required file: {path}")

        return board

    def build_dir_for(board: str) -> str:
        return os.path.join(root, "build", board, f"idf{idf_version()}")

    def mp_build_dir() -> str:
        return os.path.join(root, "build", "micropython", f"idf{idf_version()}", "micropython")

    def mp_port_dir() -> str:
        return os.path.join(mp_build_dir(), "ports", "esp32")

    def select_component_manifest() -> str:
        version = ensure_idf_version_env()
        candidates = [version]

        match = re.search(r"(\d+)\.(\d+)", version)
        if match:
            major_minor = f"{match.group(1)}.{match.group(2)}"
            if major_minor not in candidates:
                candidates.append(major_minor)

        for candidate in candidates:
            path = os.path.join(mp_component_yml, f"release{candidate}", "idf_component.yml")
            if os.path.exists(path):
                return path

        raise FatalError(
            f"Unsupported ESP-IDF version {version}; supported releases are v5.5, v6.0, and v6.1"
        )

    def selected_idf_overlay_name() -> str:
        manifest = select_component_manifest()
        return os.path.basename(os.path.dirname(manifest))

    def validate_board_idf_overlay(board: str, overlay_name: str) -> None:
        idf61_only_boards = {
            "ESP32_S31_CHATBOT",
            "ESP32_S31_KORVO",
            "ESP32_S31_MOSAICO",
        }
        if board in idf61_only_boards and overlay_name != "release6.1":
            raise FatalError(
                f"{board} is supported only with ESP-IDF "
                f"release/v6.1 (current overlay: {overlay_name})"
            )

    def git_output(repo: str, *args: str) -> str:
        try:
            return subprocess.check_output(
                ["git", "-C", repo, *args],
                encoding="utf-8",
                stderr=subprocess.STDOUT,
            )
        except subprocess.CalledProcessError as e:
            raise FatalError(e.output.strip() or f"git {' '.join(args)} failed in {repo}")

    def git_run(repo: str, *args: str) -> None:
        try:
            subprocess.run(
                ["git", "-C", repo, *args],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                encoding="utf-8",
            )
        except subprocess.CalledProcessError as e:
            raise FatalError(e.stdout.strip() or f"git {' '.join(args)} failed in {repo}")

    def export_git_tree(repo: str, dst: str) -> None:
        os.makedirs(dst, exist_ok=True)
        archive_path = os.path.join(dst, ".esp_vision_src.tar")
        git_run(repo, "archive", "--format=tar", "-o", archive_path, "HEAD")
        try:
            with tarfile.open(archive_path, mode="r:") as archive:
                archive.extractall(dst)
        except tarfile.TarError as e:
            raise FatalError(f"failed to extract git archive from {repo}: {e}") from e
        finally:
            if os.path.exists(archive_path):
                os.remove(archive_path)

    def submodule_paths() -> list[str]:
        # foreach only visits initialized submodules, while status --recursive
        # also lists missing ones in shallow CI checkouts.
        output = git_output(
            mp_repo,
            "submodule",
            "foreach",
            "--recursive",
            "--quiet",
            'printf "%s\\n" "$displaypath"',
        )
        paths = []
        for line in output.splitlines():
            path = line.strip()
            if path:
                paths.append(path)
        return paths

    def merge_board_component_manifest(dst: str, board: str) -> None:
        board_manifest = os.path.join(boards_dir, board, "idf_component.yml")
        if not os.path.isfile(board_manifest):
            return

        try:
            import yaml
        except ImportError as exc:
            raise FatalError(f"PyYAML is required to merge {board_manifest}: {exc}") from exc

        with open(dst, encoding="utf-8") as file:
            manifest = yaml.safe_load(file) or {}
        with open(board_manifest, encoding="utf-8") as file:
            board_patch = yaml.safe_load(file) or {}

        dependencies = manifest.setdefault("dependencies", {})
        board_dependencies = board_patch.get("dependencies", {})
        if not isinstance(dependencies, dict) or not isinstance(board_dependencies, dict):
            raise FatalError(f"invalid dependencies mapping in {board_manifest}")
        dependencies.update(board_dependencies)

        with open(dst, "w", encoding="utf-8") as file:
            yaml.safe_dump(manifest, file, default_flow_style=False, sort_keys=False)

    def prepare_micropython_tree(board: str) -> str:
        if not os.path.isdir(mp_repo):
            raise FatalError("lib/micropython is missing; initialize submodules before building")

        head = git_output(mp_repo, "rev-parse", "HEAD").strip()

        if head != MP_BASE_COMMIT:
            raise FatalError(f"lib/micropython must be checked out at {MP_BASE_REF} ({MP_BASE_COMMIT})")

        mp_build = mp_build_dir()
        if os.path.exists(mp_build):
            shutil.rmtree(mp_build)

        export_git_tree(mp_repo, mp_build)
        for submodule_path in submodule_paths():
            submodule_src = os.path.join(mp_repo, submodule_path)
            if not os.path.isdir(submodule_src):
                continue

            submodule_dst = os.path.join(mp_build, submodule_path)
            if os.path.exists(submodule_dst):
                shutil.rmtree(submodule_dst)
            export_git_tree(submodule_src, submodule_dst)

        if os.path.isdir(mp_overlay):
            shutil.copytree(mp_overlay, mp_build, dirs_exist_ok=True)

        # Build the ESP-VISION frame allocator from the pinned upstream GC
        # source without replacing or modifying the MicroPython submodule.
        frame_gc_patch = os.path.join(root, "overlay", "patches", "micropython-gc-frame.patch")
        git_run(root, "apply", "--no-index", "--directory", os.path.relpath(mp_build, root), frame_gc_patch)

        # Project each board's MicroPython-port files (boards/<board>/port/)
        # onto the prepared port. boards/<board>/ is the single authoring
        # location; the matching ports/esp32/boards/<board>/ is generated here
        # rather than tracked under overlay/.
        for name in sorted(os.listdir(boards_dir)):
            port_dir = os.path.join(boards_dir, name, "port")
            if not os.path.isdir(port_dir):
                continue
            dst = os.path.join(mp_port_dir(), "boards", name)
            if os.path.exists(dst):
                shutil.rmtree(dst)
            shutil.copytree(port_dir, dst)
            board_defaults = os.path.join(
                boards_dir,
                name,
                "bmgr",
                "sdkconfig.defaults.board",
            )
            if os.path.isfile(board_defaults):
                shutil.copy2(board_defaults, dst)

        src = select_component_manifest()
        dst = os.path.join(mp_port_dir(), "main", "idf_component.yml")
        if not os.path.exists(dst) or not filecmp.cmp(src, dst, shallow=False):
            shutil.copy2(src, dst)
        merge_board_component_manifest(dst, board)

        return os.path.relpath(src, root)

    def parse_defines(defines: list[str]) -> dict[str, str]:
        parsed: dict[str, str] = {}
        for define in defines:
            if "=" in define:
                key, value = define.split("=", 1)
                parsed[key.split(":", 1)[0]] = value
        return parsed

    def irisfw_enabled(args: Any) -> bool:
        values = {}
        cache_path = os.path.join(args.build_dir, "CMakeCache.txt")
        if os.path.isfile(cache_path):
            with open(cache_path, encoding="utf-8") as cache:
                values.update(parse_defines(cache))
        values.update(parse_defines(args.define_cache_entry))
        value = values.get("ESP_VISION_ENABLE_IRISFW", "OFF").strip().upper()
        return value not in {"", "0", "OFF", "NO", "FALSE", "N", "IGNORE", "NOTFOUND"} and not value.endswith("-NOTFOUND")

    def select_flash_action(ctx: Any, args: Any, tasks: list[Any]) -> None:
        if not irisfw_enabled(args):
            return
        for index, task in enumerate(tasks):
            if task.name == "flash":
                # Let IDF select the application's address from the built table.
                # Its full flash target also writes bootloader/OTA metadata,
                # which must remain owned by the retained Vibe Mode system.
                replacement = ctx.invoke(ctx.command.get_command(ctx, "app-flash"))
                replacement.action_args = task.action_args
                tasks[index] = replacement
                print("[ESP-VISION] Iris layout: flash uses app-flash; retaining Vibe Mode, partition table and data.")

    def set_define(args: Any, key: str, value: str) -> None:
        args.define_cache_entry = [
            define for define in args.define_cache_entry if not define.startswith(f"{key}=")
        ]
        args.define_cache_entry.append(f"{key}={value}")

    def require_or_set_define(args: Any, key: str, value: str) -> None:
        existing = parse_defines(args.define_cache_entry).get(key)
        if existing is not None and os.path.realpath(existing) != os.path.realpath(value):
            raise FatalError(f"-D{key}={existing} conflicts with ESP-VISION value {value}")
        set_define(args, key, value)

    def set_extra_component_dirs(args: Any) -> None:
        existing = parse_defines(args.define_cache_entry).get("EXTRA_COMPONENT_DIRS", "")
        paths = [path for path in existing.split(";") if path]
        if not any(os.path.realpath(path) == components_dir for path in paths):
            paths.append(components_dir)
        set_define(args, "EXTRA_COMPONENT_DIRS", ";".join(paths))

    def configure_idf_args(args: Any, board: str, overlay_name: str) -> None:
        original_project_dir = os.path.realpath(args.project_dir)
        original_default_build_dir = os.path.realpath(os.path.join(original_project_dir, "build"))

        args.project_dir = mp_port_dir()
        if args.build_dir is None or os.path.realpath(args.build_dir) == original_default_build_dir:
            args.build_dir = build_dir_for(board)
        else:
            args.build_dir = os.path.realpath(args.build_dir)

        require_or_set_define(args, "MICROPY_BOARD", board)
        require_or_set_define(args, "ESP_VISION_IDF_OVERLAY", overlay_name)
        require_or_set_define(args, "USER_C_MODULES", os.path.join(root, "micropython.cmake"))
        require_or_set_define(
            args,
            "MICROPY_FROZEN_MANIFEST",
            os.path.join(boards_dir, board, "manifest.py"),
        )
        set_extra_component_dirs(args)

    def should_prepare(tasks: list[Any], dry_run: bool) -> bool:
        if dry_run:
            return False

        no_prepare_actions = {"clean", "fullclean"}
        prepare_actions = ESP_VISION_ACTIONS - no_prepare_actions
        return any(task.name in prepare_actions for task in tasks)

    def esp_vision_global_callback(ctx: Any, args: Any, tasks: list[Any]) -> None:
        task_names = {task.name for task in tasks}
        unsupported = task_names - ESP_VISION_ACTIONS - PASSTHROUGH_ACTIONS - INTERNAL_ACTIONS
        if unsupported:
            raise FatalError(
                "ESP-VISION idf.py supports only: {}. Unsupported action(s): {}".format(
                    SUPPORTED_ACTIONS_HELP,
                    ", ".join(sorted(unsupported)),
                )
            )

        if not task_names & ESP_VISION_ACTIONS:
            return

        if not args.board:
            raise FatalError("ESP-VISION requires --board for this action, for example: idf.py --board ESP32_P4X_EYE build")

        board = validate_board(args.board)
        ensure_idf_version_env()
        overlay_name = selected_idf_overlay_name()
        validate_board_idf_overlay(board, overlay_name)
        configure_idf_args(args, board, overlay_name)
        select_flash_action(ctx, args, tasks)

        wrapper = ""
        if not args.dry_run and task_names & {"flash", "app-flash"}:
            runtime = select_otg_runtime(board, args.port)
            if runtime:
                if (runtime.product or "").endswith(" ESP-Iris") and not irisfw_enabled(args):
                    raise FatalError("Iris runtime requires a separate -B directory and -D ESP_VISION_ENABLE_IRISFW=ON")
                wrapper = os.path.join(root, "idf_ext.py")
                if os.environ.get("ESPTOOL_WRAPPER") not in (None, "", wrapper):
                    raise FatalError("A custom ESPTOOL_WRAPPER is active. Select a ROM port manually with -p.")
                for task in tasks:
                    if task.name in {"flash", "app-flash"}:
                        task.callback = partial(flash_otg, task.callback, runtime)
        # IDF compiles ESPTOOL_WRAPPER into its flash targets at configure
        # time. Switching from an existing UART build must invalidate that cache.
        set_define(args, "ESP_VISION_OTG_WRAPPER", wrapper)

        if should_prepare(tasks, args.dry_run):
            selected = prepare_micropython_tree(board)
            print(
                "[prepare-micropython] selected component manifest: "
                f"{selected} (ESP-IDF {idf_version()})"
            )
            print(
                "[prepare-micropython] prepared build copy: "
                f"{os.path.relpath(mp_build_dir(), root)}"
            )

    return {
        "version": "1",
        "global_options": [
            {
                "names": ["--board"],
                "help": "ESP-VISION board package to build.",
                "scope": "shared",
                "type": click.Choice(board_choices),
                "default": None,
            },
        ],
        "global_action_callbacks": [esp_vision_global_callback],
        "actions": {},
    }


if __name__ == "__main__":
    esptool_wrapper(*sys.argv[1:])
