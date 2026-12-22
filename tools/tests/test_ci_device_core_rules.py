# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise SDK/firmware pipeline separation against the checked-in CI rules.

This intentionally models only the if/changes subset used by these jobs. GitLab
CI Lint remains authoritative for complete pipeline validation.
"""

import ast
import fnmatch
import subprocess
import re
import shlex
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

try:
    import yaml
except ImportError:
    yaml = None

ROOT = Path(__file__).resolve().parents[2]
ZERO_SHA = "0" * 40


def condition(expression, variables):
    expression = re.sub(
        r'(\$\w+)\s*=~\s*/((?:\\.|[^/])*)/',
        lambda m: repr(bool(re.search(m[2], variables.get(m[1][1:], "")))),
        expression,
    )
    expression = re.sub(r'\$(\w+)', lambda m: repr(variables.get(m[1], "")), expression)
    return bool(eval(expression.replace("&&", " and ").replace("||", " or "),
                     {"__builtins__": {}}, {}))


def selected(rules, variables, changes, branch_changes=None):
    for rule in rules:
        if not condition(rule.get("if", "True"), variables):
            continue
        paths = rule.get("changes")
        changed = changes
        if isinstance(paths, dict):
            if paths["compare_to"] != "refs/heads/master":
                raise AssertionError("Unexpected comparison reference")
            changed = branch_changes if branch_changes is not None else changes
            paths = paths["paths"]
        if paths and not any(fnmatch.fnmatchcase(path, pattern.replace("**/*", "*"))
                             for path in changed for pattern in paths):
            continue
        return rule.get("when") != "never"
    return False


@unittest.skipIf(yaml is None, "PyYAML required (installed by evmux_host_checks)")
class DeviceCorePipelineRulesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rules = yaml.safe_load((ROOT / ".gitlab/ci/rules.yml").read_text())
        cls.core = yaml.safe_load((ROOT / ".gitlab/ci/device-core.yml").read_text())

    def variables(self, **overrides):
        return {
            "CI_PIPELINE_SOURCE": "push", "CI_COMMIT_BRANCH": "feat/sdk",
            "CI_DEFAULT_BRANCH": "master", "CI_COMMIT_BEFORE_SHA": "1" * 40,
            "CI_COMMIT_REF_PROTECTED": "false", "BOARD": "ESP32_P4X_EYE",
            "IDF_IMAGE": "v5.5.6", **overrides,
        }

    def jobs(self, variables, changes, branch_changes=None):
        return {name: selected(job["rules"], variables, changes, branch_changes)
                for name, job in {
                    "sdk": self.core["device_core_checks"],
                    "publish": self.core["publish_device_core_npm"],
                    "firmware": self.rules[".rules:build:firmware"],
                    "hil": self.rules[".rules:test:target"],
                }.items()}

    def test_sdk_changes_on_master_do_not_build_or_flash(self):
        actual = self.jobs(self.variables(CI_COMMIT_BRANCH="master", CI_COMMIT_REF_PROTECTED="true"),
                           ["host/device-core/package.json"])
        self.assertEqual(actual, {"sdk": True, "publish": True, "firmware": False, "hil": False})

    def test_sdk_branch_and_merge_request_are_dry_run_only(self):
        for source in ("push", "merge_request_event"):
            with self.subTest(source=source):
                actual = self.jobs(self.variables(CI_PIPELINE_SOURCE=source),
                                   ["host/device-core/src/device.js"])
                self.assertEqual(actual, {"sdk": True, "publish": False, "firmware": False, "hil": False})

    def test_core_only_api_overrides_firmware_changes_and_explicit_matrix(self):
        actual = self.jobs(self.variables(CI_PIPELINE_SOURCE="api", ESP_VISION_DEVICE_CORE_ONLY="1",
                                          ESP_VISION_BUILD_FIRMWARE="1"), ["platform/main.c"])
        self.assertEqual(actual, {"sdk": True, "publish": False, "firmware": False, "hil": False})

    def test_sdk_tag_never_builds_or_flashes_or_publishes(self):
        actual = self.jobs(self.variables(CI_COMMIT_BRANCH="", CI_COMMIT_TAG="device-core-v0.1.0"),
                           ["platform/main.c", "host/device-core/package.json"])
        self.assertEqual(actual, {"sdk": True, "publish": False, "firmware": False, "hil": False})

    def test_firmware_tags_keep_the_matrix_and_hil(self):
        for tag in ("v1.0.0", "2026.10.15"):
            actual = self.jobs(self.variables(CI_COMMIT_BRANCH="", CI_COMMIT_TAG=tag), [])
            self.assertTrue(actual["firmware"])
            self.assertTrue(actual["hil"])
            self.assertTrue(actual["sdk"])
            self.assertFalse(actual["publish"])

    def test_sdk_ci_changes_only_run_sdk_checks(self):
        actual = self.jobs(self.variables(), [".gitlab/ci/device-core.yml"])
        self.assertEqual(actual, {"sdk": True, "publish": False, "firmware": False, "hil": False})

    def test_push_does_not_fall_through_to_whole_branch_diff(self):
        actual = self.jobs(self.variables(), ["host/device-core/src/device.js"], ["platform/main.c"])
        self.assertFalse(actual["firmware"])
        self.assertFalse(actual["hil"])

    def test_new_branch_and_web_use_explicit_comparison(self):
        for overrides in ({"CI_COMMIT_BEFORE_SHA": ZERO_SHA}, {"CI_PIPELINE_SOURCE": "web"},
                          {"CI_PIPELINE_SOURCE": "api"}):
            with self.subTest(overrides=overrides):
                actual = self.jobs(self.variables(**overrides), ["platform/main.c"],
                                   ["host/device-core/src/device.js"])
                self.assertEqual(actual, {"sdk": True, "publish": False, "firmware": False, "hil": False})

    def test_firmware_changes_keep_push_and_mr_hil_in_sync(self):
        for source in ("push", "merge_request_event"):
            for branch in ("master", "feat/firmware"):
                actual = self.jobs(self.variables(CI_PIPELINE_SOURCE=source, CI_COMMIT_BRANCH=branch),
                                   ["platform/main.c"])
                self.assertTrue(actual["firmware"])
                self.assertTrue(actual["hil"])

    def test_targeted_bin_omits_other_boards_and_hil(self):
        variables = self.variables(ESP_VISION_TEST_BOARD="ESP32_P4X_EYE",
                                   ESP_VISION_TEST_IDF_IMAGE="v5.5.6")
        actual = self.jobs(variables, [])
        self.assertTrue(actual["firmware"])
        self.assertFalse(actual["hil"])
        for mismatch in ({"BOARD": "ESP32_P4X_VISION"}, {"IDF_IMAGE": "release-v6.1"}):
            self.assertFalse(self.jobs({**variables, **mismatch}, ["platform/main.c"])["firmware"])

    def test_explicit_final_matrix_remains_available(self):
        actual = self.jobs(self.variables(CI_PIPELINE_SOURCE="api", ESP_VISION_BUILD_FIRMWARE="1"), [])
        self.assertTrue(actual["firmware"])
        self.assertTrue(actual["hil"])

    def test_explicit_build_only_matrix_keeps_every_supported_board(self):
        _, pipeline = yaml.safe_load_all((ROOT / ".gitlab-ci.yml").read_text())
        pairs = [(board, image) for entry in pipeline["firmware"]["parallel"]["matrix"]
                 for board in entry["BOARD"] for image in entry["IDF_IMAGE"]]
        self.assertTrue(pairs)
        for board, image in pairs:
            with self.subTest(board=board, image=image):
                variables = self.variables(CI_PIPELINE_SOURCE="api", BOARD=board, IDF_IMAGE=image,
                                           ESP_VISION_BUILD_FIRMWARE="1", ESP_VISION_TEST_HARDWARE="0")
                actual = self.jobs(variables, [])
                self.assertTrue(actual["firmware"])
                self.assertFalse(actual["hil"])
        iris = pipeline["firmware_irisfw_mosaico"]["variables"]
        variables = self.variables(CI_PIPELINE_SOURCE="api", ESP_VISION_BUILD_FIRMWARE="1",
                                   ESP_VISION_TEST_HARDWARE="0", **iris)
        actual = self.jobs(variables, [])
        self.assertTrue(actual["firmware"])
        self.assertFalse(actual["hil"])

    def test_targeted_hardware_requires_opt_in_and_matching_artifacts(self):
        variables = self.variables(CI_PIPELINE_SOURCE="api",
                                   BOARD="ESP32_P4X_FUNCTION_EV_BOARD",
                                   ESP_VISION_TEST_BOARD="ESP32_P4X_FUNCTION_EV_BOARD",
                                   ESP_VISION_TEST_IDF_IMAGE="v5.5.6",
                                   ESP_VISION_TEST_HARDWARE="1")
        actual = self.jobs(variables, [])
        self.assertTrue(actual["firmware"])
        self.assertTrue(actual["hil"])
        for mismatch in ({"BOARD": "ESP32_P4X_VISION"}, {"IDF_IMAGE": "release-v6.1"},
                         {"ESP_VISION_TEST_IDF_IMAGE": ""}, {"ESP_VISION_DEVICE_CORE_ONLY": "1"},
                         {"CI_COMMIT_TAG": "device-core-v0.8.0"}):
            with self.subTest(mismatch=mismatch):
                selected_jobs = self.jobs({**variables, **mismatch}, ["platform/main.c"])
                self.assertFalse(selected_jobs["firmware"])
                self.assertFalse(selected_jobs["hil"])

    def test_each_hardware_job_selects_exactly_its_literal_firmware_dependency(self):
        hil = yaml.safe_load((ROOT / ".gitlab/ci/target_test.yml").read_text())
        rules = self.rules[".rules:test:target"]["rules"]
        for name, job in hil.items():
            if not name.startswith("target_test_"):
                continue
            variables = {**hil[job["extends"]]["variables"], **job["variables"]}
            dependency = f"firmware: [{variables['IDF_IMAGE']}, {variables['BOARD']}]"
            self.assertEqual(job["needs"], [{"job": dependency, "artifacts": True}])
            target = {**variables, "ESP_VISION_TEST_BOARD": variables["BOARD"],
                      "ESP_VISION_TEST_IDF_IMAGE": variables["IDF_IMAGE"],
                      "ESP_VISION_TEST_HARDWARE": "1"}
            self.assertTrue(selected(rules, target, []))
            self.assertTrue(selected(self.rules[".rules:build:firmware"]["rules"], target, []))

    def test_publication_requires_protected_default_branch_push_and_sdk_changes(self):
        for overrides, paths in (
            ({"CI_COMMIT_BRANCH": "master"}, ["host/device-core/package.json"]),
            ({"CI_COMMIT_REF_PROTECTED": "true"}, ["host/device-core/package.json"]),
            ({"CI_COMMIT_BRANCH": "master", "CI_COMMIT_REF_PROTECTED": "true",
              "CI_PIPELINE_SOURCE": "web"}, ["host/device-core/package.json"]),
            ({"CI_COMMIT_BRANCH": "master", "CI_COMMIT_REF_PROTECTED": "true"}, [".gitlab/ci/device-core.yml"]),
        ):
            self.assertFalse(self.jobs(self.variables(**overrides), paths)["publish"])

    def test_checks_validate_isolated_package_and_release_dry_run(self):
        job = self.core["device_core_checks"]
        self.assertEqual(job["image"], "node:22-bookworm")
        self.assertEqual(job["variables"]["GIT_SUBMODULE_STRATEGY"], "none")
        self.assertIn("cd host/device-core", job["script"])
        install = "npm install --ignore-scripts --no-audit --no-fund --package-lock=false --registry=https://registry.npmjs.org/"
        self.assertLess(job["script"].index(install), job["script"].index("npm test"))
        for command in ("npm test", "npm run check:schema", "npm run check:package",
                        "node scripts/release-npm.mjs --dry-run"):
            self.assertIn(command, job["script"])
        self.assertEqual(self.core["publish_device_core_npm"]["needs"], ["device_core_checks"])


class LaunchpadSdkTagIsolationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Exercise the actual tag-selection function without importing optional
        # build-only rtoml / board-model dependencies into the host check job.
        source = ROOT / "tools/ci/launchpad/generate_launchpad.py"
        tree = ast.parse(source.read_text(), filename=str(source))
        function = next(node for node in tree.body
                        if isinstance(node, ast.FunctionDef) and node.name == "collect_release_tags")
        namespace = {"subprocess": subprocess, "REPO_ROOT": str(ROOT)}
        exec(compile(ast.Module(body=[function], type_ignores=[]), str(source), "exec"), namespace)
        cls.collect = staticmethod(namespace["collect_release_tags"])

    def test_only_previous_published_labels_are_carried_forward(self):
        previous = {"website": {"releases": ["v1.2.3-rc1", "legacy-release", "device-core-v0.2.0"]}}
        with patch.object(subprocess, "run", side_effect=AssertionError("git tags cannot prove publication")):
            self.assertEqual(self.collect("2026.10.15", previous),
                             ["2026.10.15", "v1.2.3-rc1", "legacy-release"])

    def test_sdk_dry_run_cannot_seed_a_fake_firmware_release(self):
        self.assertEqual(self.collect("device-core-v0.3.0", {"website": {"releases": ["2026.08.27"]}}),
                         ["2026.08.27"])

    def test_unpublished_dry_run_only_seeds_current_label(self):
        self.assertEqual(self.collect("v0.0.0-dev"), ["v0.0.0-dev"])
        self.assertEqual(self.collect("device-core-v0.3.0"), [])


@unittest.skipIf(yaml is None, "PyYAML required")
class FirmwarePublicationGateTests(unittest.TestCase):
    def test_eques_eq5m_publishes_firmware_and_website_card(self):
        board = "EQUES_EQ5M"
        catalog = yaml.safe_load((ROOT / "tools/ci/launchpad/boards.yml").read_text())["boards"]
        self.assertEqual(catalog[board]["target"], "esp32p4")
        self.assertFalse(catalog[board].get("optional", False))
        self.assertTrue(catalog[board].get("show_in_board_gallery", True))
        _, pipeline = yaml.safe_load_all((ROOT / ".gitlab-ci.yml").read_text())
        matrix = pipeline["firmware"]["parallel"]["matrix"]
        images = [image for row in matrix if board in row["BOARD"] for image in row["IDF_IMAGE"]]
        self.assertEqual(images, ["v5.5.6"])
        deploy = yaml.safe_load((ROOT / ".gitlab/ci/deploy.yml").read_text())
        self.assertIn({"job": f"firmware: [{images[0]}, {board}]", "artifacts": True},
                      deploy["pack_launchpad"]["needs"])

    def test_hil_loads_native_serial_dependencies_before_flashing(self):
        hil = yaml.safe_load((ROOT / '.gitlab/ci/target_test.yml').read_text())
        setup = hil['.target_test_base']['before_script']
        install = next(i for i, line in enumerate(setup) if 'npm --prefix host/device-core install ' in line)
        probe = next(i for i, line in enumerate(setup) if 'serialBinding()' in line)
        self.assertIn('--include=optional', setup[install])
        self.assertIn('--ignore-scripts', setup[install])
        self.assertLess(install, probe)
        self.assertTrue(any('install -y --no-install-recommends udev' in line for line in setup))

    def test_board_idf_pairs_and_consumers_resolve(self):
        config = list(yaml.safe_load_all((ROOT / ".gitlab-ci.yml").read_text()))[-1]
        pairs = [(board, image)
                 for entry in config["firmware"]["parallel"]["matrix"]
                 for board in entry["BOARD"] for image in entry["IDF_IMAGE"]]
        boards = {path.parent.name for path in (ROOT / "boards").glob("*/port")}
        self.assertEqual({board for board, _ in pairs}, boards)
        self.assertEqual(len(pairs), len(boards), "Each board must have one qualified IDF")
        for board, image in pairs:
            self.assertEqual(image, "release-v6.1" if board.startswith("ESP32_S31_") else "v5.5.6")
        firmware_jobs = {f"firmware: [{image}, {board}]" for board, image in pairs}
        hil = yaml.safe_load((ROOT / ".gitlab/ci/target_test.yml").read_text())
        deploy = yaml.safe_load((ROOT / ".gitlab/ci/deploy.yml").read_text())
        for name, job in {**hil, **deploy}.items():
            if not isinstance(job, dict):
                continue
            for need in job.get("needs", []):
                dependency = need["job"] if isinstance(need, dict) else need
                if dependency.startswith("firmware: ["):
                    self.assertIn(dependency, firmware_jobs, name)
                elif dependency.startswith("target_test_"):
                    self.assertIn(dependency, hil, name)

    def test_issue_regressions_are_selected_and_required_by_target_job(self):
        hil = yaml.safe_load((ROOT / ".gitlab/ci/target_test.yml").read_text())
        target_command = "\n".join(hil[".target_test_base"]["script"])
        arguments = shlex.split(target_command.replace("\\\n", " "))
        self.assertEqual(arguments.count("--checks"), 1)
        checks = arguments[arguments.index("--checks") + 1].split(",")
        self.assertNotIn("all", checks)
        self.assertEqual(len(checks), len(set(checks)))
        self.assertIn("--require-all", arguments)
        self.assertTrue({"isp_ccm_frames", "isp_lsc_display"}.isdisjoint(checks))

        check_registry = (ROOT / "host/device-core/tests/device-checks.mjs").read_text()
        for check in ("camera_display_lifecycle", "image_copy_to_fb", "image_transform_argument",
                      "sensor_snapshot_buffer", "memory_policy", "espdl_inference", "ean13"):
            with self.subTest(check=check):
                self.assertIn(f"'{check}'", check_registry)
                self.assertIn(check, checks)

    def test_hardware_jobs_require_board_specific_checks(self):
        hil = yaml.safe_load((ROOT / ".gitlab/ci/target_test.yml").read_text())

        def script_for(name):
            job = hil[name]
            return job["script"] if "script" in job else script_for(job["extends"])

        def arguments_for(name):
            return shlex.split("\n".join(script_for(name)).replace("\\\n", " "))

        function_args = arguments_for("target_test_p4x_function_ev_board_idf5.5.6")
        function_checks = function_args[function_args.index("--checks") + 1].split(",")
        self.assertIn("--screen-output", function_args)
        self.assertEqual(len(function_checks), 25)
        self.assertEqual(function_args[function_args.index("--preview-rate") + 1], "VGA")
        self.assertIn("python_image_contract", function_checks)
        self.assertIn("ean13", function_checks)
        self.assertTrue({"discovery", "communication", "reconnect", "modules", "ulab"} <= set(function_checks))
        self.assertIn("--verify-flash", function_args)
        self.assertIn("--junit", function_args)
        self.assertEqual(hil[".target_test_base"]["artifacts"]["reports"]["junit"], "logs/*-target-test.xml")
        profiles = (
            ("target_test_p4x_vision_idf5.5.6",
             {"ipa_stats", "display", "display_stream", "camera_display_lifecycle", "ean13", "python_image_contract"}, ("usj_burst", "usj_reconnect"), 21, False),
            ("target_test_s31_korvo_idf6.1", {"ipa_stats", "espdl_inference", "ean13"}, (), 22, True),
        )
        for name, omitted, extra, count, screen in profiles:
            with self.subTest(job=name):
                arguments = arguments_for(name)
                checks = arguments[arguments.index("--checks") + 1].split(",")
                self.assertEqual(checks, [check for check in function_checks if check not in omitted] + list(extra))
                if extra:
                    self.assertEqual(arguments[arguments.index("--role") + 1], "usj")
                    self.assertEqual(arguments[arguments.index("--preview-rate") + 1], "VGA")
                else:
                    self.assertNotIn("--preview-rate", arguments)
                self.assertEqual(len(checks), count)
                self.assertIn("--require-all", arguments)
                self.assertIn("--output", arguments)
                self.assertEqual("--screen-output" in arguments, screen)

        korvo_args = arguments_for("target_test_s31_korvo_idf6.1")
        self.assertEqual(korvo_args[korvo_args.index("--role") + 1], "uart")
        self.assertEqual(korvo_args[korvo_args.index("--port") + 1], "$ESPPORT")
        korvo = hil[".target_test_s31_korvo"]
        self.assertEqual(korvo["variables"]["BOARD"], "ESP32_S31_KORVO")
        self.assertEqual(korvo["tags"], ["esp32s31-korvo-1_1"])
        self.assertNotIn("before_script", korvo)
        self.assertNotIn("image", korvo)
        self.assertEqual(hil["target_test_s31_korvo_idf6.1"]["needs"],
                         [{"job": "firmware: [release-v6.1, ESP32_S31_KORVO]", "artifacts": True}])

    def test_upload_waits_for_package_and_required_qualification(self):
        jobs = yaml.safe_load((ROOT / ".gitlab/ci/deploy.yml").read_text())
        gate = jobs["qualify_firmware_release"]
        needs = {item["job"] for item in gate["needs"]}
        self.assertTrue({"pack_launchpad", "firmware", "device_core_checks",
                         "target_test_p4x_function_ev_board_idf5.5.6",
                         "target_test_p4x_vision_idf5.5.6", "target_test_s31_korvo_idf6.1"} <= needs)
        self.assertTrue(all(not item.get("optional") for item in gate["needs"]))
        self.assertFalse(gate.get("allow_failure", False))
        upload_needs = {item["job"] for item in jobs["upload-dl-trigger"]["needs"]}
        self.assertTrue({"pack_launchpad", "qualify_firmware_release"} <= upload_needs)


@unittest.skipIf(yaml is None, "PyYAML required")
class IndependentKnowledgeReleaseRulesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        import json
        cls.rules = yaml.safe_load((ROOT / '.gitlab/ci/rules.yml').read_text())
        cls.mcp = yaml.safe_load((ROOT / '.gitlab/ci/mcp.yml').read_text())
        cls.runtime = yaml.safe_load((ROOT / '.gitlab/ci/mcp-runtime.yml').read_text())
        cls.plugin = yaml.safe_load((ROOT / '.gitlab/ci/plugin.yml').read_text())
        cls.version = json.loads((ROOT / 'host/knowledge-mcp/package.json').read_text())['version']

    def test_tags_never_select_npm_or_runtime_publication(self):
        variables = dict(CI_COMMIT_TAG='2026.11.12', CI_PIPELINE_SOURCE='push', CI_COMMIT_BRANCH='',
                         CI_DEFAULT_BRANCH='master', CI_COMMIT_REF_PROTECTED='true')
        for name in ('.rules:knowledge:build', '.rules:knowledge:publish', '.rules:plugin:publish'):
            self.assertFalse(selected(self.rules[name]['rules'], variables,
                             ['host/knowledge-mcp/package.json', 'host/esp-vision-plugin/package.json']))

    def test_explicit_knowledge_validation_can_skip_firmware_without_publishing(self):
        variables = dict(CI_PIPELINE_SOURCE='api', CI_COMMIT_BRANCH='feat/knowledge', CI_DEFAULT_BRANCH='master',
                         ESP_VISION_DEVICE_CORE_ONLY='1', ESP_VISION_BUILD_KNOWLEDGE='1')
        self.assertTrue(selected(self.rules['.rules:knowledge:build']['rules'], variables, []))
        for rule in ('.rules:knowledge:publish', '.rules:plugin:publish', '.rules:build:firmware', '.rules:test:target'):
            self.assertFalse(selected(self.rules[rule]['rules'], variables, []))

    def test_protected_master_release_metadata_selects_independent_publication(self):
        variables = dict(CI_COMMIT_TAG='', CI_PIPELINE_SOURCE='push', CI_COMMIT_BRANCH='master',
                         CI_DEFAULT_BRANCH='master', CI_COMMIT_REF_PROTECTED='true')
        for name, path in (('.rules:knowledge:publish', 'host/knowledge-mcp/package.json'),
                           ('.rules:plugin:publish', 'host/esp-vision-plugin/package.json')):
            self.assertTrue(selected(self.rules[name]['rules'], variables, [path]))
            self.assertFalse(selected(self.rules[name]['rules'], variables, ['platform/main.c']))
            self.assertFalse(selected(self.rules[name]['rules'], {**variables, 'CI_COMMIT_REF_PROTECTED': 'false'}, [path]))

    def test_publication_has_no_firmware_dependencies_but_snapshot_does(self):
        for job in [self.runtime['publish_knowledge_mcp_npm'], self.mcp['publish_mcp_release'], self.plugin['publish_plugin_npm']]:
            needs = {need['job'] for need in job['needs']}
            self.assertFalse(needs & {'qualify_firmware_release', 'upload-dl-trigger', 'build_mcp_pack'})
        needs = {need['job'] for need in self.mcp['publish_firmware_knowledge_snapshot']['needs']}
        self.assertEqual(needs, {'build_mcp_pack', 'qualify_firmware_release', 'upload-dl-trigger'})
        plugin_needs = {need['job'] for need in self.plugin['package_plugin_npm']['needs']}
        self.assertIn('publish_device_cli_npm', plugin_needs)

    def test_plugin_waits_for_deployment_when_both_packages_publish(self):
        publish = self.plugin['publish_plugin_npm']
        dependency = next(item for item in publish['needs'] if item['job'] == 'trigger_website_mcp_release')
        self.assertTrue(dependency['optional'])  # Omitted only for Plugin-only releases.
        self.assertFalse(publish.get('allow_failure', False))
        bridge = self.mcp['trigger_website_mcp_release']
        self.assertEqual(bridge['trigger']['strategy'], 'depend')
        self.assertFalse(bridge.get('allow_failure', False))
        variables = dict(CI_COMMIT_TAG='', CI_PIPELINE_SOURCE='push', CI_COMMIT_BRANCH='master',
                         CI_DEFAULT_BRANCH='master', CI_COMMIT_REF_PROTECTED='true')
        for paths, expected in [(['host/esp-vision-plugin/package.json'], False),
                                (['host/esp-vision-plugin/package.json', 'host/knowledge-mcp/package.json'], True)]:
            self.assertTrue(selected(self.rules['.rules:plugin:publish']['rules'], variables, paths))
            self.assertEqual(selected(self.rules['.rules:knowledge:publish']['rules'], variables, paths), expected)
        source = (ROOT / 'tools/ci/mcp/release_npm.mjs').read_text()
        self.assertLess(source.index('await verifyPluginKnowledge('), source.index("['publish', tarball"))
        self.assertIn('node --test tools/ci/mcp/test_plugin_knowledge.mjs', self.plugin['plugin_checks']['script'])

    def test_bridge_and_build_use_npm_version_instead_of_firmware_tag(self):
        for name in ('.rules:knowledge:build', '.rules:knowledge:publish'):
            self.assertEqual(self.rules[name]['variables']['KNOWLEDGE_MCP_VERSION'], self.version)
        bridge = self.mcp['trigger_website_mcp_release']
        self.assertEqual(bridge['variables']['ESP_VISION_MCP_PACKAGE_VERSION'], '$KNOWLEDGE_MCP_VERSION')
        self.assertEqual(bridge['extends'], '.rules:knowledge:publish')


if __name__ == "__main__":
    unittest.main()
