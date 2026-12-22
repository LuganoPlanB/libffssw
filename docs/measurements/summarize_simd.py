"""Run from repository root; nearest-rank summaries for paired SIMD runs."""
import csv
import math
import sys
from collections import defaultdict
from pathlib import Path

writer = csv.writer(sys.stdout, lineterminator="\n")
writer.writerow(["entries", "category", "slice", "variant", "count", "first_p95", "all_p95", "all_min", "all_max", "cpu_p95", "peak_working_set", "private_bytes"])
for path in sorted(Path("docs/measurements").glob("simd-*.csv")):
    if path.name == "simd-summary.csv":
        continue
    groups = defaultdict(list)
    for row in csv.DictReader(path.open()):
        groups[tuple(row[k] for k in ("entries", "category", "slice", "variant"))].append(row)
    for key, rows in sorted(groups.items()):
        def q(field, p):
            v = sorted(float(r[field]) for r in rows)
            return v[max(0, math.ceil(len(v)*p)-1)]
        writer.writerow([*key, len(rows), q("first_ms", .95), q("all_ms", .95), q("all_ms", 0), q("all_ms", 1), q("cpu_ms", .95), q("peak_working_set", 1), q("private_bytes", 1)])
