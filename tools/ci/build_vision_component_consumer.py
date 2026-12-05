# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Install the ESP Vision Libs candidate with the Component Manager."""

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tarfile

import yaml

from check_vision_libs_package import check_archive
from check_vision_runtime_package import check_archive as check_runtime_archive
from idf_component_tools.hash_tools.calculate import hash_dir


ROOT = Path(__file__).resolve().parents[2]
MODEL_BACKENDS = {
    "espdl": ("espressif/esp-dl", "dl::Model::run(", "src/backends/esp_dl/espdl_backend.cpp"),
    "tflite": ("espressif/esp-tflite-micro", "tflite::MicroInterpreter::Invoke(", "src/backends/tflite/tflite_backend.cpp"),
}

SINE_ASSET = "tflite/sine/sine.tflite"
RUNTIME_ASSETS = (
    "espdet/pico/face/espdet_pico_224_224_face.espdl", "pedestrian_detect/pedestrian_detect_pico.espdl",
    "nanotrack_v2/template_deploy.espdl", "nanotrack_v2/search_deploy.espdl", "nanotrack_v2/head_deploy.espdl",
    SINE_ASSET, "tflite/person_detect/person_detect.tflite",
)
P4_TEST_CACHE = "CONFIG_CACHE_L2_CACHE_256KB=y\nCONFIG_CACHE_L2_CACHE_LINE_128B=y\n"



def pack(name, output, source_sha):
    environment = os.environ.copy()
    # The manifest covers several targets. Validate it independently of
    # the older IDF version selected to build this particular consumer.
    environment.pop("IDF_PATH", None)
    subprocess.run([
        sys.executable, "-m", "idf_component_manager", "-W", "component", "pack",
        "--project-dir", str(ROOT / "components" / name), "--name", name,
        "--dest-dir", str(output), "--commit-sha", source_sha,
        "--repository-path", f"components/{name}",
    ], env=environment, check=True)
    archive, = output.glob(f"{name}_*.tgz")
    return archive


def unpack(archive, destination):
    destination.mkdir()
    with tarfile.open(archive, "r:gz") as package:
        members = package.getmembers()
        names = set()
        for member in members:
            path = PurePosixPath(member.name)
            if (path.is_absolute() or ".." in path.parts or path in names
                    or not (member.isfile() or member.isdir())):
                raise ValueError(f"Unexpected component archive entry: {member.name}")
            names.add(path)
        package.extractall(destination, members=members)


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")


def mirror_dependency(name, value):
    options = {"version": value} if isinstance(value, str) else dict(value)
    version = options.pop("version")
    require = options.pop("require", "public")
    conditions = {key: options.pop(key) for key in ("matches", "rules") if key in options}
    if options or require not in ("public", "private", "no"):
        raise ValueError(f"Unsupported candidate dependency: {name}")
    if name == "idf":
        return {"source": "idf", "spec": version, **conditions}
    namespace, component = name.split("/")
    return {"source": "service", "namespace": namespace, "name": component, "spec": version,
            "require": require != "no", "is_public": require == "public", **conditions}


def write_mirror_entry(mirror, name, archive, package, manifest):
    archive_url = f"archives/{archive.name}"
    index_dir = mirror / "components/espressif"
    index_dir.mkdir(parents=True, exist_ok=True)
    checksums_url = f"archives/{archive.stem}.checksums.json"
    files = {
        path.relative_to(package).as_posix(): {"size": path.stat().st_size, "hash": digest(path)}
        for path in sorted(package.rglob("*")) if path.is_file()
    }
    write_json(mirror / checksums_url, {
        "version": "1.0", "algorithm": "sha256",
        "files": [{"path": path, **checksum} for path, checksum in files.items()],
    })
    component_hash = hash_dir(package, exclude_default=False)
    write_json(index_dir / f"{name}.json", {
        "namespace": "espressif", "name": name,
        "versions": [{
            "version": manifest["version"], "targets": manifest["targets"], "url": archive_url,
            "component_hash": component_hash, "checksums": checksums_url,
            "docs": {}, "examples": [], "license": None,
            "dependencies": [mirror_dependency(key, value) for key, value in manifest["dependencies"].items()],
        }],
    })
    return {"version": manifest["version"], "archive": archive.name, "archive_sha256": digest(archive),
            "component_hash": component_hash, "files": files}


def export_candidates(workspace, source_sha, profile="libs"):
    mirror = workspace / "mirror"
    archives = mirror / "archives"
    archives.mkdir(parents=True)
    candidates = {}
    names = ("esp_vision_libs",) if profile in ("libs", "target", "inference") else ("esp_vision_libs", "esp_vision_runtime")
    for name in names:
        archive = pack(name, archives, source_sha)
        package = workspace / "inspection" / name
        package.parent.mkdir(exist_ok=True)
        unpack(archive, package)
        manifest = yaml.safe_load((package / "idf_component.yml").read_text())
        if manifest["repository_info"] != {"commit_sha": source_sha, "path": f"components/{name}"}:
            raise ValueError(f"Archive source identity mismatch: {name}")
        (check_archive if name == "esp_vision_libs" else check_runtime_archive)(archive)
        candidates[name] = write_mirror_entry(mirror, name, archive, package, manifest)
    return mirror, candidates


def prepare_libs_app(workspace):
    app = workspace / "libs-app"
    shutil.copytree(workspace / "inspection/esp_vision_libs/examples/image_processing", app)
    return app


def prepare_libs_target_app(workspace, features):
    app = workspace / "target-app"
    fixtures = ROOT / "tools/tests"
    shutil.copytree(fixtures / "vision_libs_target", app)
    shutil.copy(fixtures / "vision_libs_s2/qr_fixture.h", app / "main")
    if features:
        with (app / "sdkconfig.defaults").open("a") as config:
            config.write((app / "sdkconfig.features").read_text())
    return app


def prepare_inference_app(workspace, backends):
    app = workspace / "inference-app"
    shutil.copytree(ROOT / "tools/tests/vision_models_target", app)
    model_sources = {
        "espdl": ("face.espdl", ROOT / "models/espdet/pico/face/espdet_pico_224_224_face.espdl"),
        "tflite": ("sine.tflite", ROOT / "models/tflite/sine/sine.tflite"),
    }
    defaults = app / "sdkconfig.defaults"
    configuration = defaults.read_text()
    for backend in MODEL_BACKENDS.keys() - backends:
        setting = f"CONFIG_ESP_VISION_LIBS_{backend.upper()}"
        configuration = configuration.replace(f"{setting}=y", f"# {setting} is not set")
    defaults.write_text(configuration)
    asset_hashes = {}
    for backend in sorted(backends):
        name, source = model_sources[backend]
        installed = app / "main" / name
        shutil.copy(source, installed)
        asset_hashes[name] = digest(installed)
    return app, asset_hashes


def prepare_runtime_app(workspace):
    app = workspace / "app"
    shutil.copytree(workspace / "inspection/esp_vision_runtime/examples/all_in_one", app)
    assets = workspace / "models"
    shutil.copytree(ROOT / "models", assets)
    with (app / "sdkconfig.defaults").open("a") as config:
        config.write('\nCONFIG_NATIVE_CASES="face,pedestrian,sine,person,track"\nCONFIG_NATIVE_EMBED_TRACK=y\n')
        config.write(P4_TEST_CACHE)

    return app, [f"-DESP_VISION_MODELS_DIR={assets}"]


def prepare_runtime_profile(workspace):
    app = workspace / "profile-app"
    main = app / "main"
    main.mkdir(parents=True)
    (app / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.16)\nset(COMPONENTS main)\n'
        'include($ENV{IDF_PATH}/tools/cmake/project.cmake)\nproject(vision_runtime_profile)\n')
    (app / "sdkconfig.defaults").write_text(
        'CONFIG_ESP_VISION_LIBS_ESPDL=y\nCONFIG_ESP_VISION_LIBS_TFLITE=y\nCONFIG_ESP_VISION_LIBS_TRACKING=y\n'
        'CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y\nCONFIG_PARTITION_TABLE_CUSTOM=y\n'
        'CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"\n')
    (app / "partitions.csv").write_text(
        "nvs,data,nvs,,0x6000\nphy_init,data,phy,,0x1000\nfactory,app,factory,,3M\n")
    (main / "idf_component.yml").write_text('dependencies:\n  espressif/esp_vision_runtime: "^0.1.0"\n')
    (main / "CMakeLists.txt").write_text(
        'idf_component_register(SRCS "model.c" "main.cpp" REQUIRES esp_vision_runtime)\n'
        'target_compile_options(${COMPONENT_LIB} PRIVATE '
        '$<$<COMPILE_LANGUAGE:C>:-std=c11> $<$<COMPILE_LANGUAGE:CXX>:-std=c++17>)\n')
    (main / "model.c").write_text(
        '#include "vision_models.h"\n#if __STDC_VERSION__ != 201112L\n#error Expected C11\n#endif\n'
        'const esp_vision_model_operations_t *model_operations(void)\n'
        '{\n    return esp_vision_model_operations();\n}\n')
    (main / "main.cpp").write_text(
        '#include "esp_vision_runtime.h"\n#include <cstdio>\n'
        '#if __cplusplus != 201703L\n#error Expected C++17\n#endif\n'
        'extern "C" const esp_vision_model_operations_t *model_operations(void);\n'
        'extern "C" void app_main(void)\n'
        '{\n'
        '    esp_vision_runtime_config_t config{};\n'
        '    config.queue_depth = 1;\n'
        '    config.completion_count = 1;\n'
        '    config.max_calls = 1;\n'
        '    config.result_bytes = 64;\n'
        '    auto *runtime = esp_vision_runtime_create(&config);\n'
        '    bool valid = runtime && model_operations()->load;\n'
        '    if (runtime) {\n'
        '        valid &= esp_vision_runtime_get_state(runtime) == ESP_VISION_RUNTIME_IDLE;\n'
        '        valid &= esp_vision_runtime_close(runtime) == ESP_VISION_RUN_OK;\n'
        '        valid &= esp_vision_runtime_destroy(runtime) == ESP_VISION_RUN_OK;\n'
        '    }\n'
        '    std::puts(valid ? "NATIVE_RUNTIME_PROFILE PASS" : "NATIVE_RUNTIME_PROFILE FAIL");\n'
        '}\n')
    return app



def prepare_runtime_target(workspace, target):
    app = workspace / "target-app"
    main = app / "main"
    main.mkdir(parents=True)
    example = workspace / "inspection/esp_vision_runtime/examples/all_in_one/main"
    for name in ("elf_identity.h", "rom_vfs.c", "rom_vfs.h"):
        shutil.copy2(example / name, main / name)
    shutil.copy2(ROOT / "tools/tests/native/runtime_target.c", main)
    sine = ROOT / "models" / SINE_ASSET
    if digest(sine) != "b8ba5f16b2427f043058c4ee9d22558dc31a7f162a0e2f053712118088d524dc":
        raise ValueError("Update the runtime target oracle before changing the sine model")
    shutil.copy2(sine, main)
    (app / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.16)\nset(COMPONENTS main)\n'
        'include($ENV{IDF_PATH}/tools/cmake/project.cmake)\nproject(vision_runtime_target)\n')
    (main / "idf_component.yml").write_text('dependencies:\n  espressif/esp_vision_runtime: "^0.1.0"\n')
    (main / "CMakeLists.txt").write_text(
        'idf_component_register(SRCS "runtime_target.c" "assets.c" "rom_vfs.c" '
        'PRIV_REQUIRES esp_vision_runtime esp_timer esp_app_format vfs EMBED_FILES "sine.tflite")\n')
    (main / "assets.c").write_text(
        '#include "rom_vfs.h"\n'
        'extern const unsigned char _binary_sine_tflite_start[], _binary_sine_tflite_end[];\n'
        'const native_rom_asset_t native_rom_assets[] = '
        '{{"/sine.tflite", _binary_sine_tflite_start, _binary_sine_tflite_end}};\n'
        'const size_t native_rom_asset_count = 1;\n')
    (app / "partitions.csv").write_text(
        "nvs,data,nvs,,0x6000\nphy_init,data,phy,,0x1000\nfactory,app,factory,,3M\n")
    sdkconfig = (
        'CONFIG_ESP_VISION_LIBS_TFLITE=y\nCONFIG_ESPTOOLPY_FLASHSIZE_4MB=y\n'
        'CONFIG_PARTITION_TABLE_CUSTOM=y\nCONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"\n'
        'CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192\n')
    if target == "esp32p4":
        sdkconfig += P4_TEST_CACHE + "CONFIG_ESP32P4_REV_MIN_301=y\nCONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y\n"
    (app / "sdkconfig.defaults").write_text(sdkconfig)
    return app


def check_elf(output, runtime, barcode, backends):
    cache = (output / "CMakeCache.txt").read_text()
    tool, = re.findall(r"(?m)^CMAKE_NM:FILEPATH=(.+)$", cache)
    elf, = output.glob("*.elf")
    defined = subprocess.check_output([tool, "-C", "--defined-only", elf], text=True)
    symbols = {line.rsplit(" ", 1)[-1] for line in defined.splitlines()}
    if symbols & {"mp_init", "mp_execute_bytecode", "lua_newstate"}:
        raise ValueError("The native consumer linked an interpreter")
    if runtime:
        required = {"esp_vision_runtime_create", "esp_vision_runtime_close", "esp_vision_runtime_destroy", "esp_vision_model_operations"}
        if required - symbols:
            raise ValueError("Runtime consumer did not link its lifecycle and model adapter")
    if not runtime and any(name.startswith("esp_vision_runtime_") for name in symbols):
        raise ValueError("The Libs consumer linked Runtime")
    if not runtime or backends == {"tflite"}:
        for name, (_, symbol, _) in MODEL_BACKENDS.items():
            if (symbol in defined) != (name in backends):
                raise ValueError(f"Consumer linked an unexpected inference configuration for {name}")
    if ("ZXing::ReadBarcodes(" in defined) != barcode:
        raise ValueError("Consumer linked an unexpected barcode configuration")


def verify_consumer(app, output, source_sha, candidates, barcode, backends):
    lock = yaml.safe_load((app / "dependencies.lock").read_text())
    available = lock["dependencies"]
    for name, record in candidates.items():
        qualified = f"espressif/{name}"
        resolved = available[qualified]
        if resolved["source"]["type"] != "service" or resolved["version"] != record["version"]:
            raise ValueError(f"Unexpected install resolution: {qualified}")
        if resolved["component_hash"] != record["component_hash"]:
            raise ValueError(f"Unexpected install hash: {qualified}")
        component = app / "managed_components" / f"espressif__{name}"
        for path, expected in record["files"].items():
            if digest(component / path) != expected["hash"]:
                raise ValueError(f"Installed component file differs from its archive: {qualified}/{path}")
    runtime = "esp_vision_runtime" in candidates
    if runtime:
        private = available["espressif/esp_vision_runtime"]["dependencies"]
        if not any(x["name"] == "espressif/esp_vision_libs" and x["require"] == "private" for x in private):
            raise ValueError("Runtime must consume Libs as a private dependency")
        if "espressif/esp_vision_libs" in lock["direct_dependencies"]:
            raise ValueError("Runtime application must not require Libs directly")
    if not runtime and "espressif/esp_vision_runtime" in available:
        raise ValueError("A Libs consumer must not resolve Runtime")
    expected_packages = {MODEL_BACKENDS[name][0] for name in backends}
    resolved_packages = {record[0] for record in MODEL_BACKENDS.values()} & available.keys()
    if resolved_packages != expected_packages:
        raise ValueError(f"Consumer resolved an unexpected inference backend set: {sorted(resolved_packages)}")

    commands = json.loads((output / "compile_commands.json").read_text())
    checkout_paths = tuple(str(ROOT / folder) + "/" for folder in (
        "platform", "components", "modules", "lib/micropython",
    ))
    if any(prefix in entry["command"] for entry in commands for prefix in checkout_paths):
        raise ValueError("External consumer referenced code or headers from the original checkout")
    compiled = {Path(entry["file"]).resolve() for entry in commands}
    required = {"esp_vision_libs": ("src/image/image_drawing.c",)}
    if runtime:
        required["esp_vision_runtime"] = ("src/vision_runtime.c", "src/vision_runtime_freertos.c", "src/vision_models.cpp")
    required["esp_vision_libs"] += tuple(MODEL_BACKENDS[name][2] for name in sorted(backends))
    for name, files in required.items():
        component = app / "managed_components" / f"espressif__{name}"
        for source in files:
            if component / source not in compiled:
                raise ValueError(f"Consumer did not compile {name}/{source} from its install")
    check_elf(output, runtime, barcode, backends)

    description = json.loads((output / "project_description.json").read_text())
    sdk_path = description["idf_path"]
    sdk_revision = subprocess.run(["git", "-C", sdk_path, "rev-parse", "HEAD"],
                                  capture_output=True, text=True)
    compiler_version = subprocess.check_output([description["c_compiler"], "--version"], text=True).splitlines()[0]
    return {
        "source_sha": source_sha, "lock_sha256": digest(app / "dependencies.lock"),
        "sdk": {"version": description["git_revision"],
                "commit": sdk_revision.stdout.strip() if sdk_revision.returncode == 0 else None,
                "image": os.environ.get("IDF_IMAGE"), "compiler": compiler_version},
        "sdkconfig_sha256": digest(app / "sdkconfig"),
        "compile_database_sha256": digest(output / "compile_commands.json"),
        "artifacts": {path.name: digest(path) for pattern in ("*.elf", "*.bin") for path in sorted(output.glob(pattern))},
        "installed": {name: {key: value for key, value in record.items() if key != "files"}
                      for name, record in candidates.items()},
    }


def build_consumer(workspace, output, target, profile="libs", inference_backends="both"):
    source_sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    source_paths = ["components/esp_vision_libs"]
    if profile in ("runtime", "runtime-target", "all-in-one"):
        source_paths.append("components/esp_vision_runtime")
    if profile == "target":
        source_paths += ["tools/tests/vision_libs_target", "tools/tests/vision_libs_s2/qr_fixture.h"]
    if profile == "inference":
        source_paths += ["tools/tests/vision_models_target", "models/espdet/pico/face", "models/tflite/sine"]
    if profile == "runtime-target":
        source_paths += ["tools/tests/native/runtime_target.c", "models/" + SINE_ASSET]
    if profile == "all-in-one":
        source_paths.append("models")
    changes = subprocess.check_output(
        ["git", "status", "--porcelain", "--untracked-files=all", "--ignore-submodules=none",
         "--", *source_paths], cwd=ROOT, text=True)
    if changes:
        raise ValueError(f"Candidate sources must match the checkout commit:\n{changes}")
    mirror, candidates = export_candidates(workspace, source_sha, profile)
    environment = os.environ.copy()
    environment["IDF_COMPONENT_LOCAL_STORAGE_URL"] = mirror.as_uri()
    arguments = []
    assets = {}
    backends = frozenset()
    barcode = target == "esp32p4" and profile == "target"
    if profile == "target":
        app = prepare_libs_target_app(workspace, barcode)
    elif profile == "inference":
        backends = frozenset(MODEL_BACKENDS) if inference_backends == "both" else frozenset({inference_backends})
        app, assets = prepare_inference_app(workspace, backends)
    elif profile == "libs":
        app = prepare_libs_app(workspace)
    elif profile == "runtime":
        backends = frozenset(MODEL_BACKENDS)
        app = prepare_runtime_profile(workspace)
    elif profile == "runtime-target":
        backends = frozenset({"tflite"})
        app = prepare_runtime_target(workspace, target)
    else:
        backends = frozenset(MODEL_BACKENDS)
        app, arguments = prepare_runtime_app(workspace)
    subprocess.run([
        "idf.py", "-C", str(app), "-B", str(output), f"-DIDF_TARGET={target}", *arguments, "build",
    ], env=environment, check=True)
    receipt = verify_consumer(app, output, source_sha, candidates, barcode, backends)
    if assets:
        receipt["assets"] = assets
        receipt["model_backends"] = sorted(backends)
    if profile in ("all-in-one", "runtime-target"):
        asset_paths = RUNTIME_ASSETS if profile == "all-in-one" else (SINE_ASSET,)
        receipt["models"] = {asset: digest(ROOT / "models" / asset) for asset in asset_paths}
    write_json(workspace / "candidate-installation.json", {"target": target, "profile": profile, **receipt})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--workspace", type=Path, required=True)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--target", default="esp32p4", choices=("esp32p4", "esp32s3", "esp32s31"))
    parser.add_argument("--profile", choices=("libs", "target", "inference", "runtime", "runtime-target", "all-in-one"), default="libs")
    parser.add_argument("--inference-backends", choices=("both", *MODEL_BACKENDS), default="both")
    args = parser.parse_args()
    if args.profile != "inference" and args.inference_backends != "both":
        parser.error("--inference-backends requires --profile inference")
    if args.profile == "all-in-one" and args.target != "esp32p4":
        parser.error("The all-in-one example defaults are specific to ESP32-P4")
    build_consumer(args.workspace.resolve(), args.build_dir.resolve(), args.target, args.profile, args.inference_backends)


if __name__ == "__main__":
    main()
