"""Compare NTFS journal refresh and explicit rebuild on paired synthetic workloads."""

import argparse
from datetime import datetime, timezone
import hashlib
import json
import math
from pathlib import Path
import statistics
import subprocess
import sys

from compare import ROLES, machine, percentile


def measure(binary, population, edits, samples, mode, control=None):
    command = [str(binary), str(population), str(edits), str(samples), mode]
    if control:
        command.append(control)
    result = subprocess.run(command, capture_output=True, check=True, text=True, timeout=180)
    records = {"warm": []}
    for line in result.stdout.splitlines():
        key, *values = line.split()
        if key in ("first", "warm"):
            elapsed, before, after, peak, hits, digest = values
            sample = (float(elapsed), *map(int, (before, after, peak, hits, digest)))
            if not math.isfinite(sample[0]) or sample[0] <= 0 or min(sample[1:]) <= 0:
                raise ValueError(f"invalid sample {sample}")
            if sample[3] < max(sample[1:3]):
                raise ValueError("peak private commit below an observed private commit")
            if key == "warm":
                records[key].append(sample)
                continue
            values = sample
        elif key in ("fixture", "setup", "oracle"):
            values = tuple(map(int, values))
        elif key != "compiler":
            raise ValueError(f"unexpected capture field {key!r}")
        if key in records:
            raise ValueError(f"duplicate capture field {key!r}")
        records[key] = values
    if (len(records["warm"]) != samples or records["fixture"][:2] != (population, edits)
            or records["compiler"][2:] != ["Release", "x64"]):
        raise ValueError("incomplete or incompatible benchmark capture")
    if records["oracle"][0] != population + 160 + edits:
        raise ValueError("fresh scan count differs from the fixture")
    records["mode"] = mode
    return records


def consistent(record, reference):
    return (all(record[key] == reference[key] for key in ("fixture", "compiler", "oracle"))
            and all(sample[4:] == reference["oracle"] for sample in [record["first"], *record["warm"]]))


def metrics(record):
    return {
        "first_visibility_ms": record["first"][0],
        "warm_visibility_p50_ms": percentile([s[0] for s in record["warm"]], 50),
        "warm_visibility_p95_ms": percentile([s[0] for s in record["warm"]], 95),
        "peak_private_bytes": max(s[3] for s in [record["first"], *record["warm"]]),
        "warm_private_with_reader_p95_bytes": percentile([s[2] for s in record["warm"]], 95),
    }


def pair(arms):
    before, candidate, after = arms
    midpoint = (before + after) / 2
    return midpoint, candidate, (candidate - midpoint) / midpoint, abs(after - before) / midpoint


def compare(blocks):
    results = {}
    reference = blocks[0]["baseline_before"]
    for block in blocks:
        if not all(consistent(block[role], reference) for role in ROLES):
            raise ValueError("fresh scan or ordered result digest differs")
        arms = [metrics(block[role]) for role in ROLES]
        for key in arms[0]:
            results.setdefault(key, []).append(pair([arm[key] for arm in arms]))
    summary = {}
    for key, rows in results.items():
        baseline, candidate, delta = [statistics.median(column) for column in list(zip(*rows))[:3]]
        noise = percentile([row[3] for row in rows], 95)
        summary[key] = {"rebuild": baseline, "refresh": candidate, "delta_fraction": delta,
                        "repeat_noise_fraction": noise, "regression_limit_fraction": max(.05, noise),
                        "regression": delta > max(.05, noise), "improved": -delta > noise}
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--population", type=int, default=20000)
    parser.add_argument("--blocks", type=int, default=5)
    parser.add_argument("--samples-per-block", type=int, default=20)
    parser.add_argument("--build-flags", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--raw", type=Path, required=True)
    args = parser.parse_args()
    if (args.population < 160 or args.blocks < 5 or args.samples_per_block < 1
            or args.blocks * args.samples_per_block < 100):
        parser.error("at least five paired blocks and 100 warm observations per arm and edit size")
    if args.output.resolve() == args.raw.resolve():
        parser.error("summary and raw captures require different paths")
    start = datetime.now(timezone.utc).isoformat()
    binary = args.binary.resolve()
    raw = {}
    summary = {}
    for edits in (1, 100, 10000):
        blocks = []
        for block in range(args.blocks):
            blocks.append({role: measure(binary, args.population, edits, args.samples_per_block, mode)
                           for role, mode in zip(ROLES, ("rebuild", "refresh", "rebuild"))})
            print(f"{edits} edits, block {block + 1}/{args.blocks}", file=sys.stderr, flush=True)
        raw[edits] = blocks
        summary[edits] = compare(blocks)
    original = raw[1][0]["baseline_before"]
    wrong = measure(binary, args.population, 1, 1, "refresh", "wrong")
    if consistent(wrong, original):
        raise ValueError("injected digest drift escaped the comparison")
    slow = measure(binary, args.population, 1, 1, "rebuild", "slow")
    key = "warm_visibility_p95_ms"
    _, _, delta, noise = pair([metrics(record)[key] for record in
                               (original, slow, raw[1][0]["baseline_after"])])
    if not consistent(slow, original) or delta <= max(.05, noise):
        raise ValueError("injected slowdown escaped the comparison")
    args.raw.write_text(json.dumps({"blocks": raw, "wrong_result_control": wrong,
                                    "slowdown_control": slow}, indent=2) + "\n",
                        encoding="utf-8")
    args.output.write_text(json.dumps({
        "schema": 1, "population": "synthetic", "initial_files": args.population,
        "directories": 160, "snapshot_reader_pinned": True, "machine": machine(),
        "compiler": original["compiler"], "build_flags": args.build_flags,
        "binary_sha256": hashlib.sha256(binary.read_bytes()).hexdigest(),
        "observed_from": start, "observed_through": datetime.now(timezone.utc).isoformat(),
        "block_order": ["rebuild", "refresh", "rebuild"], "blocks": args.blocks,
        "warm_samples_per_edit_size_per_arm": args.blocks * args.samples_per_block,
        "first_samples_per_edit_size_per_arm": args.blocks,
        "oracle": {edits: rows[0]["baseline_before"]["oracle"] for edits, rows in raw.items()},
        "wrong_result_control": "rejected",
        "slowdown_control": {"verdict": "rejected", "delta_fraction": delta,
                             "repeat_noise_fraction": noise},
        "metrics": summary, "raw_sha256": hashlib.sha256(args.raw.read_bytes()).hexdigest(),
    }, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(f"benchmark process exited {error.returncode}: {error.stderr.strip()}")
    except (KeyError, OSError, ValueError, subprocess.TimeoutExpired) as error:
        sys.exit(str(error))
