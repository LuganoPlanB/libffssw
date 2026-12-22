"""Recompute the nearest-rank summary; Python standard library only."""
import csv
import pathlib
import sys

root = pathlib.Path(__file__).parent
rows = []
for name in ('parallel-100k.csv', 'parallel-1m.csv'):
    with (root / name).open(newline='') as stream:
        data = list(csv.DictReader(stream))
    if len(data) != 1680:
        raise ValueError(f'{name}: expected 1680 complete rows, got {len(data)}')
    rows += data
print('entries,concurrency,term,variant,first_p50,first_p95,all_p50,all_p95,all_min,all_max,cpu_p95,private_min,private_max,peak_max,granted_min,granted_max,build_ms')
for key in sorted({tuple(r[k] for k in ('entries','concurrency','term','variant')) for r in rows}):
    group = [r for r in rows if tuple(r[k] for k in ('entries','concurrency','term','variant')) == key]
    if len(group) != 30:
        raise ValueError(f'{key}: expected 30 rows')
    def values(k): return sorted(float(r[k]) for r in group)
    def p(k, rank): return values(k)[(len(group)*rank+99)//100-1]
    print(','.join(map(str, (*key, p('first_ms',50),p('first_ms',95),p('all_ms',50),p('all_ms',95),min(values('all_ms')),max(values('all_ms')),p('cpu_ms',95),min(values('private_bytes')),max(values('private_bytes')),max(values('peak_bytes')),min(values('granted_min')),max(values('granted_max')),group[0]['build_ms']))))
