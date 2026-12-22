"""Run from the repository root after replaying the archived trigram experiment."""
import csv
import math
import sys
from collections import defaultdict
from pathlib import Path

writer = csv.writer(sys.stdout, lineterminator="\n")
writer.writerow(["entries", "category", "variant", "count", "first_p95", "all_p95",
                 "all_min", "all_max", "cpu_p95", "private_max", "peak_ws"])
for path in sorted(Path("docs/measurements").glob("trigram-*.csv")):
    if path.name in ("trigram-summary.csv", "trigram-costs.csv"):
        continue
    groups = defaultdict(list)
    for row in csv.DictReader(path.open()):
        groups[tuple(row[k] for k in ("entries", "category", "variant"))].append(row)
    for key, rows in sorted(groups.items()):
        def q(field, p):
            values = sorted(float(r[field]) for r in rows)
            return values[max(0, math.ceil(len(values) * p) - 1)]
        writer.writerow([*key, len(rows), q("first_ms", .95), q("all_ms", .95),
                         q("all_ms", 0), q("all_ms", 1), q("cpu_ms", .95),
                         q("private_bytes", 1), q("peak_working_set", 1)])
