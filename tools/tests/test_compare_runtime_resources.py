# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

from copy import deepcopy
from pathlib import Path
import hashlib
import json
import tempfile
import unittest

from tools.ci import compare_runtime_resources as audit


def resource_fixture(source):
    """Synthetic evidence for testing the analyzer, not a hardware receipt."""
    rows = []

    def record(marker, **fields):
        rows.append(dict(marker=marker, line=len(rows) + 1, **fields))

    def case_record(marker, **fields):
        record(marker, case="sine", **fields)

    def heap(phase, iteration, scope="since_boot", free=300_000):
        values = {pool: dict(free_bytes=free, largest_free_bytes=free - 1000, minimum_free_bytes=free - 1500)
                  for pool in audit.POOLS}
        case_record("METRIC", kind="heap", phase=phase, iteration=iteration, minimum_scope=scope, **values)

    def tasks(phase, clock, active, idle):
        tasks = [dict(id=i, handle=str(i), name=name, runtime_counter=counter, stack_min_free_bytes=4000,
                      configured_stack_known=True, configured_stack_bytes=8192)
                 for i, (name, counter) in enumerate((("IDLE0", idle), ("IDLE1", idle), ("main", 10),
                                                       ("vision_runtime", active)), 1)]
        case_record("METRIC", kind="tasks", phase=phase, iteration=0, complete=True, clock_counter=clock, tasks=tasks)

    record("IDENTITY", device_id="001122334455", elf_sha256="1" * 64, mac_status=0, cpu_config_mhz=400)
    record("EVENT", type="configuration", warmup=20, samples=200, cycles=100, stop_samples=100)
    record("EVENT", type="supplemental_configuration", callback_samples=100, fixed_rate_frames=2, fixed_rate_hz=1)
    record("METRIC", kind="measurement_config", runtime_counter_hz=1000000, runtime_counter_bits=64,
           stack_watermark_unit="bytes", cpu_cores=2)
    heap("case_baseline", 0)
    heap("create", 0, "phase_start")
    heap("create", 0, "phase_local", 290_000)
    for i in range(200):
        case_record("EVENT", type="inference", iteration=i, backend_us=100, wall_us=20000, valid=True)
    for phase in ("fixed_rate", "steady_inference"):
        tasks(phase, 0, 0, 0)
        tasks(phase, 2_000_000, 1_000_000, 1_500_000)
    for i in range(100):
        heap("cycle_before", i)
        heap("destroyed", i)
        case_record("EVENT", type="ownership", phase="destroy", iteration=i, accepted=1, released=1, duplicates=0, valid=True)
        for scenario in ("stop_idle", "stop_executing", "stop_queue_latest"):
            case_record("EVENT", type="stop", scenario=scenario, iteration=i, valid=True, clock="uint32_us",
                        run_begin=0, run_end=1500, operation=0 if scenario == "stop_idle" else 2, stop_begin=1000,
                        stop_end=2000, stop_us=1000, queue_admitted=True, overlap=True, active_at_stop=True)
            case_record("EVENT", type="ownership", phase=scenario, iteration=i, accepted=1, released=1, duplicates=0, valid=True)
    for i in range(2):
        arrival = i * 1_000_000
        case_record("EVENT", type="fixed_rate_frame", iteration=i, accepted=True, completed=True, deadline_miss=False,
                    clock="uint32_us", period_us=1_000_000, arrival_us=arrival, admission_us=arrival + 1,
                    observed_us=arrival + 200, admission_late_us=1, completion_observed_latency_us=200)
    case_record("EVENT", type="fixed_rate_summary", clock="uint32_us", base_us=0, period_us=1_000_000,
                offered=2, accepted=2, rejected=0,
                deadline_misses=0, valid=True)
    for scenario, delays in audit.CALLBACKS.items():
        for i in range(100):
            case_record("EVENT", type="callback_load", scenario=scenario, iteration=i, valid=True, idle=True,
                        artificial_callback_load=True, source_start_calls=1, source_stop_calls=1, quiescence_polls=1,
                        clock="uint32_us", stop_begin=1000, stop_end=2000, stop_us=1000,
                        release_delay_ms=delays[0], source_stop_delay_ms=delays[1], quiescent_tail_ms=delays[2],
                        source_stop_begin=1200, source_stop_end=1300, tail_start=1301,
                        release_overlap=True, delayed_release_calls=1, release_begin=900, release_end=1100)
            case_record("EVENT", type="ownership", phase=scenario, iteration=i, accepted=1, released=1, duplicates=0, valid=True)
    record("DONE", status="PASS", cases=1, failures=0, resources_retained=False,
           valid_overlap=300, invalid_overlap=0)
    return dict(records=rows, cases=["sine"], source_sha=source * 40, files_sha256={"log": source * 64},
                fingerprint={"profile": "full", "backend_stack_bytes": {}})


class RuntimeResourceComparisonTests(unittest.TestCase):
    def test_full_p4x_preset(self):
        app = Path(__file__).resolve().parents[2] / "components/esp_vision_runtime/examples/all_in_one"
        config = audit.sdkconfig(app / "sdkconfig.s0-full")
        for flag in ("NATIVE_S0_BENCHMARK", "FREERTOS_RUN_TIME_COUNTER_TYPE_U64",
                     "FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER", "CACHE_L2_CACHE_256KB", "CACHE_L2_CACHE_LINE_128B"):
            self.assertEqual(config["CONFIG_" + flag], "y", flag)
        self.assertEqual(config["CONFIG_NATIVE_S0_SUPPLEMENTAL_ONLY"], "n")
        for key, count in (("WARMUP", 20), ("SAMPLES", 200), ("CYCLES", 100), ("STOP_SAMPLES", 100),
                           ("FIXED_RATE_FRAMES", 40), ("FIXED_RATE_HZ", 5), ("SWITCH_ROUNDS", 100),
                           ("CALLBACK_SAMPLES", 100)):
            self.assertEqual(int(config["CONFIG_NATIVE_S0_" + key]), count, key)

    def test_compares_paired_metrics(self):
        result = audit.compare_runs(resource_fixture("a"), resource_fixture("b"))
        self.assertEqual(result["status"], "MATCHED")
        self.assertEqual(result["baseline"]["cases"]["sine"]["steady_cpu"]["cpu_us_per_frame"], 5000)

    def test_relative_thresholds_and_short_stack(self):
        before, after = resource_fixture("a"), resource_fixture("b")
        for row in audit.select(after["records"], type="inference"):
            row["backend_us"] = 106
        for row in audit.select(after["records"], kind="tasks", phase="fixed_rate"):
            if row["clock_counter"]:
                for task in row["tasks"]:
                    if task["name"] == "vision_runtime":
                        task["runtime_counter"] += 240_000
                    elif task["name"] == "IDLE0":
                        task["runtime_counter"] -= 240_000
                    elif task["name"] == "main":
                        task["stack_min_free_bytes"] = 3071
        result = audit.compare_runs(before, after)
        self.assertEqual(result["status"], "FAIL")
        self.assertEqual(result["candidate"]["failures"], ["sine/main: stack below its S0 threshold"])
        metrics = {item["metric"] for item in result["regressions"]}
        self.assertIn("sine/backend_us/p95", metrics)
        self.assertIn("sine/fixed_cpu_machine_percent", metrics)

    def test_cannot_hide_missing_sample_or_borrow(self):
        for kind in ("stop", "ownership"):
            with self.subTest(kind=kind):
                after = resource_fixture("b")
                row = audit.select(after["records"], type=kind)[0]
                after["records"].remove(row)
                with self.assertRaises(ValueError):
                    audit.compare_runs(resource_fixture("a"), after)

    def test_invalid_overlap_is_incomplete_not_pass(self):
        candidate = resource_fixture("b")
        row = audit.select(candidate["records"], type="stop", scenario="stop_queue_latest")[0]
        row["overlap"] = False
        candidate["records"][-1].update(status="INCOMPLETE", valid_overlap=299, invalid_overlap=1)
        result = audit.compare_runs(resource_fixture("a"), candidate)
        self.assertEqual(result["status"], "INCOMPLETE")
        self.assertEqual(result["candidate"]["cases"]["sine"]["stop"]["stop_queue_latest"]["invalid_iterations"], [0])

    def test_matching_incomplete_runs_cannot_pass_by_aggregate_coverage(self):
        runs = [resource_fixture(source) for source in ("a", "b")]
        for run in runs:
            rows = run["records"]
            audit.exactly_one(rows, type="configuration")["stop_samples"] = 101
            for scenario in ("stop_idle", "stop_executing", "stop_queue_latest"):
                stop = audit.select(rows, type="stop", scenario=scenario)[0]
                owner = audit.select(rows, type="ownership", phase=scenario)[0]
                rows.insert(-1, dict(stop, iteration=100, overlap=scenario != "stop_executing"))
                rows.insert(-1, dict(owner, iteration=100))
            rows[-1].update(status="INCOMPLETE", valid_overlap=301, invalid_overlap=1)
        result = audit.compare_runs(*runs)
        self.assertEqual(result["status"], "INCOMPLETE")

    def test_rejects_inconsistent_overlap_totals(self):
        run = resource_fixture("a")
        run["records"][-1]["valid_overlap"] -= 1
        with self.assertRaisesRegex(ValueError, "overlap"):
            audit.observe(run)

    def test_stop_uses_wrapped_counter_and_proven_overlap(self):
        row = {"scenario": "stop_initialize", "operation": 1, "clock": "uint32_us", "valid": True,
               "stop_begin": audit.MASK - 4, "stop_end": 5, "stop_us": 10,
               "run_begin": audit.MASK - 8, "run_end": 1, "overlap": True, "active_at_stop": True}
        self.assertTrue(audit.valid_stop(row))
        self.assertFalse(audit.valid_stop({**row, "run_end": 8}))
        self.assertFalse(audit.valid_stop({**row, "active_at_stop": False}))

    def test_parser_rejects_partial_or_duplicate_boot(self):
        identity = 'S0_IDENTITY {"device_id":"001122334455"}'
        done = 'S0_DONE {"status":"PASS"}'
        for capture in (identity, identity + "\nS0_EVENT {truncated\n" + done):
            with self.assertRaises(ValueError):
                audit.parse(capture)
        records = audit.parse(f"{identity}\n{done}\n{identity}\n{done}\n")
        with self.assertRaises(ValueError):
            audit.exactly_one(records, marker="DONE")

    def test_resident_cleanup_is_not_an_ordinary_cycle(self):
        run = resource_fixture("a")
        records = run["records"]
        ordinary = records[:-1]
        records = ordinary + [dict(kind="phase", phase="create"), dict(kind="phase", phase="dual_resident_load_first"),
                             dict(kind="heap", phase="destroyed", iteration=0), records[-1]]
        self.assertEqual(audit.ordinary_cases(records), ordinary)

    def test_rejects_inconsistent_fixed_arrival_witness(self):
        rows = resource_fixture("a")["records"]
        audit.select(rows, type="fixed_rate_frame")[0]["admission_late_us"] = 25
        with self.assertRaisesRegex(ValueError, "fixed-rate frame.*timestamps"):
            audit.observe_fixed_rate(rows, {"fixed_rate_frames": 2, "fixed_rate_hz": 1})

    def test_rejects_one_capture_reused_or_different_fingerprint(self):
        baseline = resource_fixture("a")
        with self.assertRaisesRegex(ValueError, "distinct"):
            audit.compare_runs(baseline, deepcopy(baseline))
        candidate = resource_fixture("b")
        baseline["fingerprint"]["probe_sha256"] = "2" * 64
        with self.assertRaisesRegex(ValueError, "Incomparable.*probe_sha256"):
            audit.compare_runs(baseline, candidate)

    def test_manifest_binds_logged_elf_and_app_image(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            elf = b"synthetic ELF artifact"
            sha = hashlib.sha256(elf).digest()
            (root / "app.elf").write_bytes(elf)
            image = bytearray(208)
            image[0] = 0xE9
            image[32:36] = bytes.fromhex("3254cdab")
            image[176:208] = sha
            (root / "app.bin").write_bytes(image)
            (root / "sdkconfig").write_text('CONFIG_IDF_TARGET="esp32p4"\nCONFIG_NATIVE_S0_BENCHMARK=y\n'
                                            'CONFIG_NATIVE_CASES="sine"\nCONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=400\n')
            (root / "log").write_text('S0_IDENTITY ' + json.dumps({"mac_status": 0, "cpu_config_mhz": 400,
                                                                   "device_id": "001122334455", "elf_sha256": sha.hex()})
                                      + '\nS0_DONE {}\n')
            manifest = root / "manifest.json"
            manifest.write_text(json.dumps(dict(elf="app.elf", bin="app.bin", sdkconfig="sdkconfig", log="log",
                                                profile="full", device_id="001122334455", source_sha="1" * 40,
                                                probe_sha256="2" * 64, model_sha256={"sine.tflite": "3" * 64})))
            self.assertEqual(audit.load_run(manifest)["cases"], ["sine"])
            image[176] ^= 1
            (root / "app.bin").write_bytes(image)
            with self.assertRaisesRegex(ValueError, "Board, firmware image and ELF"):
                audit.load_run(manifest)


if __name__ == "__main__":
    unittest.main()
