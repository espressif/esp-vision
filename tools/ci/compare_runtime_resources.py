# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Check paired S0 Runtime logs against the S4 relative resource policy.

Pass baseline and candidate manifest JSON files. Each manifest has source_sha,
device_id, profile (full or supplemental), probe_sha256, model_sha256 (a map
of model names to digests), and log/elf/bin/sdkconfig paths relative to itself.
backend_stack_bytes may supply source-reviewed sizes for backend task stacks.
This check compares one profile per invocation. It does not sign off S4 or
infer exact heap peaks, application budgets or component-owned allocations.
"""

import argparse
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import re
from statistics import median


RECORD = re.compile(r"\bS0_(IDENTITY|EVENT|METRIC|DONE)\s+")
DIGEST = re.compile(r"[0-9a-f]{64}")
POOLS = ("internal_8bit", "spiram_8bit", "internal_dma")
PAIRS = {"face_pedestrian": ("face", "pedestrian"), "sine_person": ("sine", "person"),
         "face_sine": ("face", "sine")}
CALLBACKS = {"callback_input_release": (20, 0, 0), "callback_source_stop": (0, 30, 0),
             "callback_source_quiescent": (0, 0, 40)}
MASK = (1 << 32) - 1


def select(rows, **fields):
    return [row for row in rows if all(row.get(key) == value for key, value in fields.items())]


def exactly_one(rows, **fields):
    matches = select(rows, **fields)
    if len(matches) != 1:
        raise ValueError(f"Expected one record for {fields}, found {len(matches)}")
    return matches[0]


def parse(text):
    records = []
    for line_number, line in enumerate(text.splitlines(), 1):
        match = RECORD.search(line)
        if not match:
            continue
        try:
            row = json.loads(line[match.end():])
        except ValueError as exc:
            raise ValueError(f"Malformed S0 record at line {line_number}") from exc
        if not isinstance(row, dict):
            raise ValueError(f"Expected JSON object at line {line_number}")
        records.append({**row, "marker": match[1], "line": line_number})
    if not records or records[0]["marker"] != "IDENTITY" or records[-1]["marker"] != "DONE":
        raise ValueError("Capture must start at S0_IDENTITY and end at S0_DONE")
    return records


def sdkconfig(path):
    values = {}
    for line in path.read_text().splitlines():
        match = re.fullmatch(r"(CONFIG_\w+)=(.*)|# (CONFIG_\w+) is not set", line)
        if match:
            values[match[1] or match[3]] = match[2] if match[1] else "n"
    return values


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def image_elf_digest(path):
    # ESP image and first segment headers occupy 32 bytes. The application
    # descriptor starts there, with its ELF SHA-256 at descriptor offset 144.
    with path.open("rb") as stream:
        header = stream.read(208)
    if len(header) != 208 or header[0] != 0xE9 or header[32:36] != bytes.fromhex("3254cdab"):
        raise ValueError("Firmware is missing its ESP-IDF application descriptor")
    return header[176:208].hex()


def pair_controls(values):
    prefixes = ("CONFIG_NATIVE_", "CONFIG_FREERTOS_RUN_TIME_", "CONFIG_SPIRAM_SPEED_",
                "CONFIG_COMPILER_OPTIMIZATION_", "CONFIG_CACHE_L2_CACHE_")
    exact = ("CONFIG_IDF_TARGET", "CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ", "CONFIG_FREERTOS_HZ",
             "CONFIG_FREERTOS_UNICORE", "CONFIG_SPIRAM", "CONFIG_SPIRAM_SPEED",
             "CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL", "CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL",
             "CONFIG_ESP_MAIN_TASK_STACK_SIZE", "CONFIG_LOG_DEFAULT_LEVEL")
    return {key: value for key, value in values.items() if key in exact or key.startswith(prefixes)}


def load_run(path):
    manifest = json.loads(path.read_text())
    profile = manifest["profile"]
    if profile not in ("full", "supplemental"):
        raise ValueError("Profile must be full or supplemental")
    if not re.fullmatch(r"[0-9a-f]{40}", manifest["source_sha"]):
        raise ValueError("Manifest must bind a full source SHA")
    if not re.fullmatch(r"[0-9a-f]{12}", manifest["device_id"]):
        raise ValueError("Manifest must bind the measured device")
    models = manifest["model_sha256"]
    if not isinstance(models, dict) or not models or not all(DIGEST.fullmatch(value) for value in models.values()):
        raise ValueError("Manifest must bind model file digests")
    if not DIGEST.fullmatch(manifest["probe_sha256"]):
        raise ValueError("Manifest must bind the measurement implementation")
    paths = {key: path.parent / manifest[key] for key in ("log", "elf", "bin", "sdkconfig")}
    hashes = {key: digest(value) for key, value in paths.items()}
    config = pair_controls(sdkconfig(paths["sdkconfig"]))
    expected = {"CONFIG_IDF_TARGET": '"esp32p4"', "CONFIG_NATIVE_S0_BENCHMARK": "y",
                "CONFIG_NATIVE_S0_SUPPLEMENTAL_ONLY": "y" if profile == "supplemental" else "n",
                "CONFIG_NATIVE_S0_HEAP_TRACE": "n"}
    for key, value in expected.items():
        if config.get(key, "n") != value:
            raise ValueError(f"Unexpected {key} in {profile} configuration")
    cases = json.loads(config["CONFIG_NATIVE_CASES"]).split(",")
    if not all(re.fullmatch(r"[a-z_]+", case) for case in cases) or len(cases) != len(set(cases)):
        raise ValueError("Use a nonempty explicit case selection without duplicates")
    records = parse(paths["log"].read_text(errors="replace"))
    identity = exactly_one(records, marker="IDENTITY")
    if (identity.get("device_id") != manifest["device_id"] or identity.get("mac_status") != 0
            or identity.get("elf_sha256") != hashes["elf"] or identity.get("synthetic")
            or image_elf_digest(paths["bin"]) != hashes["elf"]):
        raise ValueError("Board, firmware image and ELF do not match the expected run identity")
    if str(config.get("CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ")) != str(identity.get("cpu_config_mhz")):
        raise ValueError("CPU frequency in the board log disagrees with sdkconfig")
    fingerprint = dict(config=config, model_sha256=models, probe_sha256=manifest["probe_sha256"],
                       profile=profile, backend_stack_bytes=manifest.get("backend_stack_bytes", {}),
                       identity={key: value for key, value in identity.items() if key not in ("elf_sha256", "line")})
    return dict(records=records, cases=cases, fingerprint=fingerprint, source_sha=manifest["source_sha"],
                files_sha256=hashes)


def distribution(values):
    ordered = sorted(values)
    if not ordered:
        return {"samples": 0}
    return {"samples": len(ordered), "min": ordered[0], "median": median(ordered),
            "p95": ordered[math.ceil(len(ordered) * 0.95) - 1], "max": ordered[-1]}


def complete_indices(rows, count):
    return Counter(row.get("iteration") for row in rows) == Counter(range(count))


def duration_matches(row, prefix):
    return (row.get("clock") == "uint32_us" and 0 <= row[prefix + "_us"] < 30_000_000
            and (row[prefix + "_end"] - row[prefix + "_begin"]) & MASK == row[prefix + "_us"])


def valid_stop(row):
    if row.get("valid") is not True or not duration_matches(row, "stop"):
        return False
    scenario = row["scenario"]
    if scenario == "stop_idle":
        return row.get("operation") == 0
    if scenario == "stop_queue_latest" and row.get("queue_admitted") is not True:
        return False
    elapsed = (row["run_end"] - row["run_begin"]) & MASK
    offset = (row["stop_begin"] - row["run_begin"]) & MASK
    return (row.get("operation") == (1 if scenario == "stop_initialize" else 2)
            and row.get("overlap") is True and row.get("active_at_stop") is True
            and offset < elapsed < 30_000_000 and elapsed - offset <= row["stop_us"])


def valid_callback(row, delays):
    if (not row["valid"] or not row["idle"] or not row["artificial_callback_load"]
            or row["source_start_calls"] != 1 or row["source_stop_calls"] != 1 or row["quiescence_polls"] < 1
            or not duration_matches(row, "stop")
            or tuple(row[key] for key in ("release_delay_ms", "source_stop_delay_ms", "quiescent_tail_ms")) != delays):
        return False
    start = row["stop_begin"]
    source_begin = (row["source_stop_begin"] - start) & MASK
    source_end = (row["source_stop_end"] - start) & MASK
    tail_start = (row["tail_start"] - start) & MASK
    if not 0 <= source_begin <= source_end <= tail_start <= row["stop_us"]:
        return False
    if delays[0]:
        release_end = (row["release_end"] - start) & MASK
        release_duration = (row["release_end"] - row["release_begin"]) & MASK
        return (row["release_overlap"] and row["delayed_release_calls"] == 1
                and 0 < release_end <= row["stop_us"] and release_end <= release_duration < 30_000_000)
    return True


def cpu_window(rows, case, phase, cores):
    captures = select(rows, kind="tasks", phase=phase, iteration=0)
    if len(captures) != 2 or any(not row.get("complete") for row in captures):
        raise ValueError(f"{case}/{phase} needs two complete task snapshots")
    before, after = captures
    elapsed = after["clock_counter"] - before["clock_counter"]
    previous = {(task["id"], task["handle"], task["name"]): task["runtime_counter"] for task in before["tasks"]}
    current = {(task["id"], task["handle"], task["name"]): task["runtime_counter"] for task in after["tasks"]}
    if elapsed < 1_000_000 or not previous or current.keys() != previous.keys():
        raise ValueError(f"{case}/{phase} requires a stable task set and at least a one-second counter window")
    deltas = {identity: current[identity] - count for identity, count in previous.items()}
    idle = [delta for identity, delta in deltas.items() if identity[2].startswith("IDLE")]
    if len(idle) != cores or any(delta < 0 for delta in deltas.values()) or sum(deltas.values()) > cores * elapsed * 1.05:
        raise ValueError(f"{case}/{phase} has invalid task counters")
    nonidle = sum(deltas.values()) - sum(idle)
    return {"elapsed_us": elapsed, "nonidle_cpu_us": nonidle, "machine_percent": nonidle / (cores * elapsed) * 100}


def observe_fixed_rate(rows, supplemental):
    fixed = exactly_one(rows, type="fixed_rate_summary")
    frames = select(rows, type="fixed_rate_frame")
    offered = supplemental["fixed_rate_frames"]
    period = 1_000_000 // supplemental["fixed_rate_hz"]
    if (not complete_indices(frames, offered) or fixed["offered"] != offered or not fixed["valid"]
            or fixed["period_us"] != period or fixed["clock"] != "uint32_us"
            or fixed["accepted"] != sum(frame["accepted"] for frame in frames)
            or fixed["rejected"] != offered - fixed["accepted"]
            or fixed["deadline_misses"] != sum(frame["deadline_miss"] for frame in frames)):
        raise ValueError(f"{fixed['case']} has inconsistent fixed-rate measurement")
    base = fixed["base_us"]
    for frame in frames:
        arrival = (base + frame["iteration"] * period) & MASK
        late = (frame["admission_us"] - arrival) & MASK
        latency = (frame["observed_us"] - arrival) & MASK if frame["completed"] else 0
        missed = not frame["accepted"] or not frame["completed"] or latency > period
        if (frame["clock"] != "uint32_us" or frame["period_us"] != period or frame["arrival_us"] != arrival
                or frame["admission_late_us"] != late or frame["completion_observed_latency_us"] != latency
                or frame["deadline_miss"] != missed or (frame["completed"] and not frame["accepted"])):
            raise ValueError(f"{fixed['case']} fixed-rate frame {frame['iteration']} disagrees with its timestamps")
    return {key: fixed[key] for key in ("period_us", "offered", "accepted", "rejected", "deadline_misses")}


def observe_cycles(rows, count):
    before = select(rows, kind="heap", phase="cycle_before")
    after = [row for row in select(rows, kind="heap", phase="destroyed") if row["iteration"] >= 0]
    owners = [row for row in select(rows, type="ownership", phase="destroy") if row["iteration"] >= 0]
    if not all(complete_indices(group, count) for group in (before, after, owners)):
        raise ValueError("Incomplete lifecycle before/after/ownership records")
    before_by_iteration = {row["iteration"]: row for row in before}
    after_by_iteration = {row["iteration"]: row for row in after}
    result = {}
    for pool in POOLS:
        result[pool] = {}
        for field in ("free_bytes", "largest_free_bytes"):
            result[pool][field] = {
                **distribution(after_by_iteration[i][pool][field] - before_by_iteration[i][pool][field]
                               for i in range(count)),
                "first_before_to_last_after": after_by_iteration[count - 1][pool][field] - before_by_iteration[0][pool][field],
            }
    return result


def observe_heap(rows, baseline):
    # The case baseline is before creating or loading the runtime. IDF local
    # minima sum region low-water marks, so this is a conservative proxy.
    def identity(row):
        return row["case"], row["phase"], row["iteration"]

    starts = select(rows, kind="heap", minimum_scope="phase_start")
    ends = select(rows, kind="heap", minimum_scope="phase_local")
    if not ends or Counter(map(identity, starts)) != Counter(map(identity, ends)):
        raise ValueError("Incomplete phase-local heap snapshots")
    phases = defaultdict(list)
    for row in ends:
        phases[row["phase"]].append(row)
    return {phase: {pool: {"minimum_free_bytes": min(row[pool]["minimum_free_bytes"] for row in records),
                           "minimum_largest_sampled_bytes": min(row[pool]["largest_free_bytes"] for row in records),
                           "conservative_used_bytes": max(0, baseline[pool]["free_bytes"]
                               - min(row[pool]["minimum_free_bytes"] for row in records))}
                    for pool in POOLS}
            for phase, records in phases.items()}


def ordinary_cases(rows):
    # Dual-resident cleanup also emits destroy(0) for its first model. This
    # takes place after the single-case loops and is not a duplicate cycle.
    first_dual_load = next((i for i, row in enumerate(rows) if row.get("phase") == "dual_resident_load_first"), len(rows))
    if first_dual_load == len(rows):
        return rows
    create = next((i for i in range(first_dual_load - 1, -1, -1)
                   if rows[i].get("phase") == "create" and rows[i].get("kind") == "phase"), None)
    if create is None:
        raise ValueError("Dual-resident run has no create record before its first load")
    return rows[:create]


def dual_heap(rows, loaded):
    creates = [i for i, row in enumerate(rows) if row.get("phase") == "create" and row.get("minimum_scope") == "phase_start"]
    index = rows.index(loaded)
    begin = max(i for i in creates if i < index)
    end = next((i for i in creates if i > index), len(rows))
    return observe_heap(rows[begin:end], rows[begin])


def observe_stack(rows, backend_sizes):
    by_name = defaultdict(list)
    for row in select(rows, kind="tasks"):
        for task in row["tasks"]:
            if task["name"] in ("main", "vision_runtime") or task["name"].startswith("dl_"):
                by_name[task["name"]].append(task)
    if not {"main", "vision_runtime"} <= by_name.keys():
        raise ValueError("Missing main or Runtime worker stack watermark")
    results = {}
    for name, tasks in sorted(by_name.items()):
        reported = {task["configured_stack_bytes"] for task in tasks if task["configured_stack_known"]}
        sizes = reported | ({backend_sizes[name]} if name in backend_sizes else set())
        if len(sizes) != 1 or min(sizes) <= 0:
            raise ValueError(f"Missing or conflicting source-backed stack size for {name}")
        size = sizes.pop()
        minimum = min(task["stack_min_free_bytes"] for task in tasks)
        floor = {"main": 3072, "vision_runtime": 2048}.get(name, math.ceil(size * 0.25))
        if not 0 <= minimum <= size:
            raise ValueError(f"Invalid stack watermark for {name}")
        results[name] = dict(configured_bytes=size, minimum_free_bytes=minimum, threshold_bytes=floor)
    return results


def observe(run):
    rows, cases = run["records"], run["cases"]
    config = exactly_one(rows, type="configuration")
    supplemental = exactly_one(rows, type="supplemental_configuration")
    measurement = exactly_one(rows, kind="measurement_config")
    done = exactly_one(rows, marker="DONE")
    if (done["status"] not in ("PASS", "INCOMPLETE") or done["cases"] != len(cases)
            or done["failures"] or done["resources_retained"]):
        raise ValueError("Runtime benchmark failed, retained resources or missed a selected case")
    if set(row["case"] for row in rows if row.get("case") not in (None, "none", "all") and not
           (row.get("case") in PAIRS and row.get("phase", "").startswith("dual_"))) - set(cases):
        raise ValueError("Unexpected measured case in capture")
    if any(row.get("type") in ("error", "output_validation_failure") or row.get("kind") == "measurement_error"
           or row.get("heap_monitor_stop_ok") is False for row in rows):
        raise ValueError("Capture contains a probe, output or heap monitor error")
    owners = select(rows, type="ownership")
    if not owners or any(row.get("valid") is not True or row["accepted"] != row["released"]
                         or row["duplicates"] for row in owners):
        raise ValueError("Input ownership was not preserved")
    for field, minimum in (("warmup", 20), ("samples", 200), ("cycles", 100), ("stop_samples", 100)):
        if config[field] < minimum:
            raise ValueError(f"{field} below S4 sample requirement")
    if (measurement["runtime_counter_hz"] != 1_000_000 or measurement["runtime_counter_bits"] != 64
            or measurement["stack_watermark_unit"] != "bytes" or measurement["cpu_cores"] != 2):
        raise ValueError("Unexpected counter or stack measurement configuration")

    full = run["fingerprint"]["profile"] == "full"
    report = {"cases": {}, "switches": {}, "callbacks": {}, "stop_valid_by_scenario": {}}
    failures, reviews, missing = [], [], []
    coverage = Counter()
    single_rows = ordinary_cases(rows)
    for case in cases:
        case_rows = select(single_rows, case=case)
        details = {"stop": {}, "heap": observe_heap(case_rows, exactly_one(case_rows, kind="heap", phase="case_baseline")),
                   "stack": observe_stack(select(rows, case=case), run["fingerprint"]["backend_stack_bytes"])}
        report["cases"][case] = details
        scenarios = []
        if full:
            scenarios = ["stop_idle", "stop_tracking" if case == "track" else "stop_executing", "stop_queue_latest"]
            infer = select(case_rows, type="inference")
            if not complete_indices(infer, config["samples"]) or any(not row["valid"] for row in infer):
                raise ValueError(f"{case} has incomplete or invalid inference samples")
            details["inference"] = {name: distribution(row[name] for row in infer) for name in ("wall_us", "backend_us")}
            steady = "steady_tracking_continuous" if case == "track" else "steady_inference"
            details["steady_cpu"] = cpu_window(case_rows, case, steady, measurement["cpu_cores"])
            details["steady_cpu"]["cpu_us_per_frame"] = details["steady_cpu"]["nonidle_cpu_us"] / len(infer)
            details["cycles"] = observe_cycles(case_rows, config["cycles"])
            if any(stats["min"] or stats["max"] or stats["first_before_to_last_after"] for stats_by_pool in
                   details["cycles"].values() for stats in stats_by_pool.values()):
                reviews.append(f"{case}: attribute nonzero system free/largest-block lifecycle deltas")
        if case == "track":
            scenarios.append("stop_initialize")
        for scenario in scenarios:
            stops = select(case_rows, type="stop", scenario=scenario)
            ownership = select(case_rows, type="ownership", phase=scenario)
            if not all(complete_indices(sample, config["stop_samples"]) for sample in (stops, ownership)):
                raise ValueError(f"{case}/{scenario} is missing stop or ownership samples or repeats an iteration")
            checked = [(row, valid_stop(row)) for row in stops]
            coverage[scenario] += sum(ok for _, ok in checked)
            details["stop"][scenario] = {"valid": distribution(row["stop_us"] for row, ok in checked if ok),
                                        "all": distribution(row["stop_us"] for row in stops),
                                        "invalid_iterations": [row["iteration"] for row, ok in checked if not ok]}
        fixed = observe_fixed_rate(case_rows, supplemental)
        details["fixed_rate"] = fixed
        details["fixed_cpu"] = cpu_window(case_rows, case, "fixed_rate", measurement["cpu_cores"])
        if fixed["rejected"] or fixed["deadline_misses"]:
            reviews.append(f"{case}: fixed arrival rate is not sustainable; inspect counts or rerun at a paired common rate")
        for name, stack in details["stack"].items():
            if stack["minimum_free_bytes"] < stack["threshold_bytes"]:
                target = failures if name in ("main", "vision_runtime") or not stack["minimum_free_bytes"] else reviews
                target.append(f"{case}/{name}: stack below its S0 threshold")

    for scenario, valid in sorted(coverage.items()):
        report["stop_valid_by_scenario"][scenario] = valid
        if valid < 100:
            missing.append(f"{scenario}: only {valid} validated overlaps or idle stops")
    errors = sum(len(stop["invalid_iterations"]) for case in report["cases"].values() for stop in case["stop"].values())
    if errors and done["status"] == "PASS":
        raise ValueError("Probe PASS conflicts with invalid stop timestamps or ownership evidence")
    if done["status"] == "INCOMPLETE":
        missing.append("Probe reported INCOMPLETE; not all overlap attempts were valid")

    for label, pair in PAIRS.items():
        if not set(pair) <= set(cases):
            continue
        switches = select(rows, type="model_switch", pair=label)
        rounds = supplemental["switch_rounds"]
        expected = Counter((i, *direction) for i in range(rounds) for direction in (pair, pair[::-1]))
        observed = Counter((row["iteration"], row["from"], row["to"]) for row in switches)
        if (rounds < 100 or observed != expected or any(not row["valid"] or not row["both_resident"]
                or not all(duration_matches(row, action) for action in ("start", "stop")) for row in switches)):
            raise ValueError(f"Incomplete or invalid dual-resident switching evidence for {label}")
        residency = exactly_one(rows, kind="heap", phase="dual_resident_loaded", case=label)
        if not complete_indices(select(rows, kind="phase", phase="dual_resident_switch", case=label), rounds):
            raise ValueError(f"Incomplete dual-resident heap phase coverage for {label}")
        report["switches"][label] = {"loaded_heap": {pool: residency[pool] for pool in POOLS},
                                    "heap": dual_heap(rows, residency),
                                    **{f"{action}_us": distribution(row[f"{action}_us"] for row in switches)
                                       for action in ("start", "stop")}}
    for scenario, delays in CALLBACKS.items():
        callbacks = select(rows, type="callback_load", scenario=scenario)
        ownership = select(rows, type="ownership", phase=scenario)
        count = supplemental["callback_samples"]
        if (count < 100 or not all(complete_indices(group, count) for group in (callbacks, ownership))
                or any(not valid_callback(row, delays) for row in callbacks)):
            raise ValueError(f"Incomplete or invalid callback stop evidence for {scenario}")
        report["callbacks"][scenario] = distribution(row["stop_us"] for row in callbacks)
    # The probe counts active stops plus release-callback overlaps. Idle
    # stops and the other two callback scenarios do not enter these totals.
    valid_overlaps = sum(n for scenario, n in coverage.items() if scenario != "stop_idle")
    valid_overlaps += report["callbacks"]["callback_input_release"]["samples"]
    if done["valid_overlap"] != valid_overlaps or done["invalid_overlap"] != errors:
        raise ValueError("Probe overlap totals disagree with the recorded events")
    report.update(failures=failures, reviews=reviews, missing=missing, done=done,
                  configuration=[{key: value for key, value in entry.items() if key != "line"}
                                 for entry in (config, supplemental, measurement)])
    return report


def compare_runs(baseline, candidate):
    if baseline["source_sha"] == candidate["source_sha"] or baseline["files_sha256"]["log"] == candidate["files_sha256"]["log"]:
        raise ValueError("Baseline and candidate need distinct source commits and captures")
    if baseline["fingerprint"] != candidate["fingerprint"]:
        different = [key for key, value in baseline["fingerprint"].items() if candidate["fingerprint"].get(key) != value]
        raise ValueError(f"Incomparable baseline and candidate: {', '.join(different)}")
    before, after = observe(baseline), observe(candidate)
    if before["configuration"] != after["configuration"]:
        raise ValueError("Probe measurement configurations differ")
    regressions = []

    def threshold(label, old, new, absolute=False):
        limit = 5 if absolute else old * .05
        if new - old > limit:
            regressions.append({"metric": label, "baseline": old, "candidate": new,
                                "threshold": "5_percentage_points" if absolute else "5_percent"})

    def timing(label, old, new):
        if old["samples"] != new["samples"]:
            regressions.append({"metric": label, "reason": "unequal_valid_sample_count",
                                "baseline": old["samples"], "candidate": new["samples"]})
        elif old["samples"]:
            for stat in ("median", "p95"):
                threshold(f"{label}/{stat}", old[stat], new[stat])

    def compare_heap(label, old, new):
        if old.keys() != new.keys():
            raise ValueError(f"{label} resource phase coverage differs")
        for phase, pools in old.items():
            for pool, metrics in pools.items():
                threshold(f"{label}/{phase}/{pool}/conservative_used_bytes", metrics["conservative_used_bytes"],
                          new[phase][pool]["conservative_used_bytes"])

    for case, old in before["cases"].items():
        new = after["cases"][case]
        for metric, values in old.get("inference", {}).items():
            timing(f"{case}/{metric}", values, new["inference"][metric])
        if "steady_cpu" in old:
            threshold(f"{case}/cpu_us_per_frame", old["steady_cpu"]["cpu_us_per_frame"], new["steady_cpu"]["cpu_us_per_frame"])
        if old["fixed_rate"] == new["fixed_rate"] and not (old["fixed_rate"]["rejected"] or old["fixed_rate"]["deadline_misses"]):
            threshold(f"{case}/fixed_cpu_machine_percent", old["fixed_cpu"]["machine_percent"],
                      new["fixed_cpu"]["machine_percent"], absolute=True)
        elif old["fixed_rate"] != new["fixed_rate"]:
            regressions.append({"metric": f"{case}/fixed_rate", "reason": "changed_completed_work_or_deadline_counts",
                                "baseline": old["fixed_rate"], "candidate": new["fixed_rate"]})
        for scenario, stop in old["stop"].items():
            timing(f"{case}/{scenario}", stop["valid"], new["stop"][scenario]["valid"])
        compare_heap(case, old["heap"], new["heap"])
        for name in old["stack"].keys() | new["stack"].keys():
            if name not in old["stack"] or name not in new["stack"]:
                regressions.append({"metric": f"{case}/stack/{name}", "reason": "task_present_in_only_one_capture"})
            else:
                size = old["stack"][name]["configured_bytes"]
                threshold(f"{case}/stack/{name}/used", size - old["stack"][name]["minimum_free_bytes"],
                          new["stack"][name]["configured_bytes"] - new["stack"][name]["minimum_free_bytes"])
    for scenario, values in before["callbacks"].items():
        timing(scenario, values, after["callbacks"][scenario])
    for pair, values in before["switches"].items():
        compare_heap(pair, values["heap"], after["switches"][pair]["heap"])
        for metric in ("stop_us", "start_us"):
            timing(f"{pair}/{metric}", values[metric], after["switches"][pair][metric])

    status = ("FAIL" if before["failures"] or after["failures"] else
              "INCOMPLETE" if before["missing"] or after["missing"] else
              "REVIEW" if regressions or before["reviews"] or after["reviews"] else "MATCHED")
    return {"status": status, "policy": "S0-resource-gates-1.1", "comparison": baseline["fingerprint"],
            "baseline": {**before, "source_sha": baseline["source_sha"], "files_sha256": baseline["files_sha256"]},
            "candidate": {**after, "source_sha": candidate["source_sha"], "files_sha256": candidate["files_sha256"]},
            "regressions": regressions}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    try:
        result = compare_runs(load_run(args.baseline), load_run(args.candidate))
    except (OSError, KeyError, TypeError, ValueError, ZeroDivisionError) as exc:
        result = {"status": "INVALID_EVIDENCE", "error": str(exc)}
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    return 0 if result["status"] == "MATCHED" else 1


if __name__ == "__main__":
    raise SystemExit(main())
