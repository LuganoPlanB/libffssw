"""Run from repository root; deterministic nearest-rank summary of typing CSVs."""
import csv
import math
from collections import defaultdict
from pathlib import Path
import sys

writer = csv.writer(sys.stdout, lineterminator="\n")
writer.writerow(["entries", "scenario", "variant", "step", "count", "reused", "first_p50", "first_p95", "first_min", "first_max", "all_p95", "cpu_p95", "cache_peak", "working_set_peak", "private_peak"])
for path in sorted(Path("docs/measurements").glob("typing-*k.csv")) + sorted(Path("docs/measurements").glob("typing-*m.csv")):
    groups = defaultdict(list)
    for row in csv.DictReader(path.open()):
        groups[tuple(row[k] for k in ("entries", "scenario", "variant", "step"))].append(row)
    for key, rows in sorted(groups.items()):
        def q(field, fraction):
            values = sorted(float(r[field]) for r in rows)
            return values[max(0, math.ceil(len(values) * fraction) - 1)]
        writer.writerow([*key, len(rows), sum(int(r["reused"]) for r in rows), q("first_ms", .5), q("first_ms", .95), q("first_ms", 0), q("first_ms", 1), q("all_ms", .95), q("cpu_ms", .95), q("retained_bytes", 1), q("peak_working_set", 1), q("private_bytes", 1)])
