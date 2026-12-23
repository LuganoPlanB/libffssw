"""Collect and compare paired libffssw measurements on the same host."""

import argparse
import copy
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import winreg
from datetime import datetime, timezone


CLASSES = ("absent", "rare", "common", "duplicate", "unicode", "insensitive", "edited")
ROLES = ("baseline_before", "candidate", "baseline_after")
PROCESS_METRICS = (
    "build_ms", "logical_bytes_per_entry", "ingestion_peak_private_bytes",
    "peak_private_bytes", "steady_working_set_bytes",
)
RESTORE_METRICS = ("first_restore_ms", "warm_restore_ms")


def percentile(samples, percent):
    ranked = sorted(samples)
    return ranked[math.ceil(len(ranked) * percent / 100) - 1]


def measure(binary, directory, entries, seed, samples, category, control=None, paths=False):
    command = [str(binary), str(entries), str(seed), str(samples), category]
    if control:
        command.append(control)
    if paths:
        command.append("paths")
    result = subprocess.run(
        command, cwd=directory, text=True, encoding="utf-8",
        capture_output=True, timeout=180, check=True,
    )
    record = {"first": [], "warm": [], "cancel_ms": []}
    for line in result.stdout.splitlines():
        key, *values = line.split()
        if key in ("first", "warm"):
            first, all_results, hits, digest = values
            record[key].append((float(first), float(all_results), int(hits), int(digest)))
        elif key == "cancel_ms":
            record[key].append(float(values[0]))
        elif key not in record and key in PROCESS_METRICS + RESTORE_METRICS + ("change_to_visible_ms",):
            record[key] = float(values[0])
        elif key == "restore_unavailable" and key not in record and values == ["checkpoint_size_limit"]:
            record[key] = values[0]
        elif key == "fixture" and key not in record:
            if values[:2] != [str(entries), str(seed)] or values[3:] != [category]:
                raise ValueError(f"{category} fixture identity mismatch")
            record[key] = int(values[2])
        elif key == "compiler" and key not in record:
            msvc, language, config, architecture = values
            record[key] = {"msvc": int(msvc), "language": int(language),
                           "configuration": config, "architecture": architecture}
        elif key == "oracle" and key not in record:
            record[key] = tuple(map(int, values))
        elif paths and key == "paths_verified" and key not in record:
            record[key] = int(values[0])
        else:
            raise ValueError(f"unexpected measurement record {key!r}")

    required = PROCESS_METRICS + ("fixture", "compiler", "oracle")
    if category == "absent":
        required += ("change_to_visible_ms",)
        if "restore_unavailable" not in record:
            required += RESTORE_METRICS
        elif any(key in record for key in RESTORE_METRICS):
            raise ValueError("restore reported both measurements and an unavailable reason")
    numeric = [record[k] for k in required if k.endswith(("_ms", "_bytes", "_entry"))]
    numeric += record["cancel_ms"]
    for sample in record["first"] + record["warm"]:
        numeric.extend(sample[:2])
    if (
        len(record["first"]) != 1
        or len(record["warm"]) != samples
        or len(record["cancel_ms"]) != (samples if category == "absent" else 0)
        or (paths and record.get("paths_verified") != record["oracle"][0])
        or not all(math.isfinite(value) and value > 0 for value in numeric)
    ):
        raise ValueError(f"{category}: incomplete samples or invalid metrics")
    return record


def collect(baseline, candidate, directory, entries, seed, samples, blocks, paths=False):
    results = []
    for block in range(blocks):
        readings = {}
        for role, binary in zip(ROLES, (baseline, candidate, baseline)):
            readings[role] = {
                category: measure(binary, directory, entries, seed, samples, category, paths=paths)
                for category in CLASSES
            }
        results.append(readings)
        print(f"completed block {block + 1}/{blocks}", file=sys.stderr, flush=True)
    return results


def metrics(category, record):
    measured = {
        f"{category}/first/{label}_ms": record["first"][0][column]
        for label, column in (("first50", 0), ("traversal", 1))
    }
    for label, column in (("first50", 0), ("traversal", 1)):
        for percent in (50, 95):
            key = f"{category}/warm/{label}_p{percent}_ms"
            measured[key] = percentile([sample[column] for sample in record["warm"]], percent)
    for key in PROCESS_METRICS:
        measured[f"{category}/{key}"] = record[key]
    if category == "absent":
        measured[f"{category}/change_to_visible_ms"] = record["change_to_visible_ms"]
        for key in RESTORE_METRICS:
            if key not in record:
                continue
            measured[f"{category}/{key}"] = record[key]
        for percent in (50, 95):
            measured[f"{category}/cancel_p{percent}_ms"] = percentile(record["cancel_ms"], percent)
    return measured


def compare(blocks, primary=None):
    reference = blocks[0]["baseline_before"]
    reference_compiler = reference["absent"]["compiler"]
    reference_fixture = reference["absent"]["fixture"]
    reference_restore = reference["absent"].get("restore_unavailable")
    results = {}
    drift = []
    for number, block in enumerate(blocks, 1):
        arms = {}
        for role in ROLES:
            arm = block[role]
            measurements = {}
            for category in CLASSES:
                record = arm[category]
                if record["compiler"] != reference_compiler or record["fixture"] != reference_fixture:
                    drift.append({"block": number, "role": role, "class": category,
                                  "reason": "compiler, flags, architecture or fixture differ"})
                expected = reference[category]["oracle"]
                if record["oracle"] != expected or any(
                    sample[2:] != expected
                    for sample in record["first"] + record["warm"]
                ):
                    drift.append({"block": number, "role": role, "class": category,
                                  "reason": "ordered result count or digest differs"})
                measurements.update(metrics(category, record))
            if arm["absent"].get("restore_unavailable") != reference_restore:
                drift.append({"block": number, "role": role, "class": "absent",
                              "reason": "checkpoint restore availability differs"})
            arms[role] = measurements
        for key, candidate in arms["candidate"].items():
            if key not in arms["baseline_before"] or key not in arms["baseline_after"]:
                continue
            before, after = arms["baseline_before"][key], arms["baseline_after"][key]
            midpoint = (before + after) / 2
            results.setdefault(key, []).append({
                "before": before, "candidate": candidate, "after": after,
                "repeat_noise": abs(after - before) / midpoint,
                "delta": (candidate - midpoint) / midpoint,
            })

    summarized = {}
    for key, observations in results.items():
        noise = percentile([block["repeat_noise"] for block in observations], 95)
        delta = statistics.median(block["delta"] for block in observations)
        summarized[key] = {
            "baseline_median": statistics.median(
                (block["before"] + block["after"]) / 2 for block in observations
            ),
            "candidate_median": statistics.median(block["candidate"] for block in observations),
            "delta_fraction": delta,
            "repeat_noise_fraction": noise,
            "regression_limit_fraction": max(0.05, noise),
            "regression": delta > max(0.05, noise),
        }
    if primary is not None and primary not in summarized:
        raise ValueError(f"unknown primary metric: {primary}")
    regressions = [key for key, record in summarized.items() if record["regression"]]
    improved = primary is not None and (
        -summarized[primary]["delta_fraction"] > summarized[primary]["repeat_noise_fraction"]
    )
    if drift:
        verdict = "reject_result_drift"
    elif primary is None:
        verdict = "baseline_only"
    elif regressions:
        verdict = "reject_regression"
    elif not improved:
        verdict = "reject_no_improvement_beyond_noise"
    else:
        verdict = "accept"
    return {
        "verdict": verdict, "primary_metric": primary, "primary_improved": improved,
        "drift": drift, "regressions": regressions, "metrics": summarized,
    }


def controls(binary, directory, original, entries, seed, samples, paths=False):
    # Rerun the affected class in A/B/A order for each negative control.
    slow = copy.deepcopy(original)
    for block in slow:
        for role in ROLES:
            block[role]["common"] = measure(
                binary, directory, entries, seed, samples, "common",
                "slow" if role == "candidate" else None, paths=paths,
            )
    result = compare(slow, "common/warm/first50_p95_ms")
    key = "common/warm/first50_p95_ms"
    if result["verdict"] != "reject_regression" or key not in result["regressions"]:
        raise ValueError("measured slowdown escaped the comparison gate")
    wrong = copy.deepcopy(original)
    for role in ROLES:
        wrong[0][role]["rare"] = measure(
            binary, directory, entries, seed, samples, "rare",
            "wrong" if role == "candidate" else None, paths=paths,
        )
    rejected = compare(wrong)
    if rejected["verdict"] != "reject_result_drift" or rejected["drift"][0]["class"] != "rare":
        raise ValueError("wrong result escaped the comparison gate")
    return {
        "slowdown": {"verdict": result["verdict"], "metric": key, **result["metrics"][key]},
        "wrong_result": {"verdict": rejected["verdict"], "drift": rejected["drift"]},
    }, {"slowdown": slow, "wrong_result": wrong}


def machine():
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
            cpu = winreg.QueryValueEx(key, "ProcessorNameString")[0].strip()
    except OSError:
        cpu = os.environ.get("PROCESSOR_IDENTIFIER")
    physical_kib = ctypes.c_uint64()
    has_ram_size = ctypes.windll.kernel32.GetPhysicallyInstalledSystemMemory(ctypes.byref(physical_kib))
    return {
        "cpu": cpu, "logical_processors": os.cpu_count(),
        "physical_memory_bytes": physical_kib.value * 1024 if has_ram_size else None,
        "windows_kernel_version": ".".join(map(str, sys.getwindowsversion().platform_version)),
    }


def query_distributions(blocks):
    results = {}
    for category in CLASSES:
        for phase in ("first", "warm"):
            for role in ROLES:
                samples = [
                    sample for block in blocks for sample in block[role][category][phase]
                ]
                results[f"{category}/{phase}/{role}"] = {
                    "samples": len(samples),
                    **{
                        f"{metric}_p{percent}_ms": percentile([sample[column] for sample in samples], percent)
                        for metric, column in (("first50", 0), ("traversal", 1))
                        for percent in (50, 95)
                    },
                }
    return results


def binary_identity(path, revision):
    return {"revision": revision, "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", type=Path)
    parser.add_argument("--baseline", type=Path)
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--baseline-revision")
    parser.add_argument("--candidate-revision")
    parser.add_argument("--build-flags", help="Compile and link flags observed for both optimized builds")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--raw", type=Path)
    parser.add_argument("--entries", type=int, default=100000)
    parser.add_argument("--seed", type=int, default=42)
    parser.add_argument("--blocks", type=int, default=5)
    parser.add_argument("--samples-per-block", type=int, default=20)
    parser.add_argument("--primary")
    parser.add_argument("--controls", action="store_true")
    parser.add_argument("--paths", action="store_true", help="Render paths as part of each query")
    args = parser.parse_args()
    if args.self_test:
        binary = args.self_test.resolve()
        with tempfile.TemporaryDirectory(prefix="bench-compare-", dir=Path.cwd()) as temp:
            baseline = collect(binary, binary, temp, 256, 42, 20, 5, paths=args.paths)
            if compare(baseline)["drift"]:
                raise ValueError("unmodified control produced different results")
            negative, _ = controls(binary, temp, baseline, 256, 42, 20, paths=args.paths)
            print(json.dumps(negative, sort_keys=True))
        return 0

    if not (args.baseline and args.candidate and args.output and args.raw):
        parser.error("--baseline, --candidate, --output and --raw are required")
    if args.blocks < 5 or args.samples_per_block < 1 or args.blocks * args.samples_per_block < 100:
        parser.error("at least five blocks and 100 warm samples per class and arm are required")
    if args.output.resolve() == args.raw.resolve():
        parser.error("summary and raw measurements need distinct paths")
    baseline, candidate = args.baseline.resolve(), args.candidate.resolve()
    baseline_id = binary_identity(baseline, args.baseline_revision)
    candidate_id = binary_identity(candidate, args.candidate_revision)
    if args.controls and baseline_id["sha256"] != candidate_id["sha256"]:
        parser.error("use identical Release binaries for negative controls")
    started = datetime.now(timezone.utc).isoformat()
    with tempfile.TemporaryDirectory(prefix="bench-compare-", dir=args.raw.resolve().parent) as temp:
        blocks = collect(
            baseline, candidate, temp, args.entries, args.seed, args.samples_per_block, args.blocks,
            paths=args.paths,
        )
        compiler = blocks[0]["baseline_before"]["absent"]["compiler"]
        if compiler["configuration"] != "Release" or compiler["architecture"] != "x64":
            raise ValueError("archived comparisons require Windows x64 Release executables")
        comparison = compare(blocks, args.primary)
        negative, raw_controls = None, None
        if args.controls:
            negative, raw_controls = controls(
                baseline, temp, blocks, args.entries, args.seed, args.samples_per_block,
                paths=args.paths,
            )
    raw = {"blocks": blocks, "controls": raw_controls}
    args.raw.write_text(json.dumps(raw, indent=2) + "\n", encoding="utf-8")
    source = blocks[0]["baseline_before"]
    summary = {
        "schema": 1, "population": "synthetic", "seed": args.seed, "entries": args.entries,
        "render_paths": args.paths,
        "fixture_digest": source["absent"]["fixture"],
        "observed_from": started, "observed_through": datetime.now(timezone.utc).isoformat(),
        "machine": machine(), "compiler": compiler, "build_flags": args.build_flags,
        "baseline": baseline_id, "candidate": candidate_id,
        "blocks": args.blocks, "block_order": ROLES,
        "first_query_samples_per_class_per_arm": args.blocks,
        "warm_query_samples_per_class_per_arm": args.blocks * args.samples_per_block,
        "query_distributions": query_distributions(blocks),
        "result_sets": {
            category: {"hits": source[category]["oracle"][0],
                       ("ordered_id_and_path_boundary_digest" if args.paths else "ordered_id_digest"):
                           source[category]["oracle"][1]}
            for category in CLASSES
        },
        "unavailable_metrics": {
            f"absent/{name}": source["absent"]["restore_unavailable"]
            for name in RESTORE_METRICS if "restore_unavailable" in source["absent"]
        },
        "raw_sha256": hashlib.sha256(args.raw.read_bytes()).hexdigest(),
        "controls": negative, **comparison,
    }
    args.output.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(summary["verdict"])
    return 0 if summary["verdict"] in ("accept", "baseline_only") else 2


if __name__ == "__main__":
    try:
        sys.exit(main())
    except subprocess.CalledProcessError as error:
        sys.exit(f"measurement process exited {error.returncode}: {error.stderr.strip()}")
    except (KeyError, OSError, ValueError, subprocess.TimeoutExpired) as error:
        sys.exit(str(error))
