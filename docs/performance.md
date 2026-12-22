# Reproducible workloads

Corpus version 1 uses seed 42 by default. `bench/corpus.cpp` generates synthetic
basenames without private filenames, locale, system randomness, or filesystem
input. Sizes are caller selected: 100,000 and 1,000,000 are frozen benchmark
sizes; 10,000,000 is optional. Counts exclude the synthetic root.

Each basename has an eight-way rotating prefix (ASCII, CJK, Cyrillic, accented
Latin, or a supplementary Unicode folder symbol), a SplitMix64-derived fragment,
an eight-digit unique entry ID, and a rotating extension. Every fourth name has
a longer random fragment. Every tenth name contains `zzzzz`; the last entry
alone contains `unique-needle`. All entries are children of the synthetic root.
This isolates basename scans; it is not a representative directory ingestion
fixture. Generation moves directly into the catalogue arena, retaining no second
owning name list. Only the small correctness fixture retains oracle names.

Queries cover absent, one-hit, short/all-hit, common-prefix, repeated-gram,
mixed-script, and ordinal ignore-case terms. The frozen typing trace is
`a`, `ar`, `arc`, `ar`, `ax` (including a backspace and replacement).
Query strings and expected counts are constructed before measurement.

The noncryptographic FNV-1a checksum starts at 14695981039346656037 and multiplies
by 1099511628211 after each byte XOR, modulo 2^64. Input is little endian:
uint32 version (1), uint64 seed, uint64 count, followed in ascending ID order by
uint32 ID, uint64 name length in UTF-16 units, and uint16 code units without NUL.
The synthetic root, identities, paths, and query options are excluded.

| Entries | Seed | Version 1 checksum (decimal) |
| ---: | ---: | ---: |
| 257 | 42 | 1401524490516033859 |
| 100,000 | 42 | 2308702602871994704 |
| 1,000,000 | 42 | 13516740262262335517 |

`bench_smoke` freezes these hashes, verifies same/different seeds, and compares
ordered scalar results with the independent oracle on 257 entries. It checks
literal hit counts (0, 1, 257, 33, 25, 32, 33), typing traces, and size boundaries.
Run after building with `ctest --preset debug --output-on-failure --no-tests=error
-R '^bench_smoke$'`. Optional 10M capacity and performance are unmeasured here.

## Paged scalar baseline

Build with `cmake --preset release` and `cmake --build --preset release`.
From the repository run twice, using distinct output and nonexistent fixture paths:

```powershell
./out/build/release/Release/winsearch_bench.exe --entries 1000000 --seed 42 --runs 30 --output docs/measurements/baseline-1.csv --fixture ../tmp/task-W4MyWB/ingestion-1
./out/build/release/Release/winsearch_bench.exe --entries 1000000 --seed 42 --runs 30 --output docs/measurements/baseline-2.csv --fixture ../tmp/task-W4MyWB/ingestion-2
```

The harness links the actual C ABI implementation and uses `winsearch_query_next`
with capacity 50. It warms each query class once, then records 30 trials.
First-page and exhaustion times share one steady-clock start, including query
creation. All-hit time includes writing ordered IDs directly into preallocated
storage; result comparisons and ID checksums occur afterward. Query release is
outside the measured interval. Expected ordered IDs come from the retained
scalar scan; L4.1 checks that scan against the independent small oracle.
Inputs, expected results, and output capacity are prepared outside timing.

CPU is process kernel plus user time from `GetProcessTimes`; its scheduling
granularity can exceed fast scans, so zero CPU samples are possible. Logical
bytes per entry counts entry structs (including root), name code units, and
ordered IDs, excluding allocator capacity and object overhead. Build time
includes synthetic generation, hashing, validation, and sorting. Build memory
is captured before comparison/output buffers are allocated. Per-trial private
bytes and lifetime peak working set include those buffers, runtime, and other
process allocations; these are not isolated catalogue allocation measurements.

Every trial separately starts an absent-term query in a reader thread. After
the reader announces dispatch, the controller waits 1 ms, then measures cancel
through reader join. This includes scheduling and join overhead. `cancel_ms=-1`
means the reader finished before cancellation; no latency is claimed for that
probe. It measures the absent workload regardless of the CSV row's term class.
No cancellation or memory sampling runs inside the scan timing interval.

After warm scans, a separate generated directory fixture creates 1,000 empty
files. Creation and name-parity checks are outside ingestion timing. The timed
operation is `winsearch_open_folder`; generated names must match the inventory
and no skips are permitted. Cleanup removes only files and directory created by
that invocation. A preexisting fixture directory is rejected. This records
fresh ingestion with uncontrolled OS cache state, not cold disk-cache latency.

CSV files preserve raw samples; adjacent text files retain nearest-rank p50/p95
(sorted rank `ceil(p*n)`), min/max total latency, build costs, and ingestion.
Machine and build details are in `measurements/machine.json`. Measurements are
local observations, with no speedup or general hardware claim. `bench_baseline`
runs a small end-to-end harness/ingestion check in both correctness presets.

## Observed baseline, 2026-12-22 UTC

Two sequential Release processes on the same Core Ultra 7 258V host, Windows
26300.10251, MSVC 19.42.34444.0, produced 210 rows each (seven classes, 30 trials).
Both reproduced corpus hash 13516740262262335517 and identical ordered ID checksums
for every class. No comparison failed. The baseline uses no parallel workers.

All times below are milliseconds; each pair is session 1 / session 2.

| Class | First p50 | First p95 | Exhaustion p50 | Exhaustion p95 |
| --- | ---: | ---: | ---: | ---: |
| absent | 145.386 / 146.925 | 148.306 / 164.461 | 145.386 / 146.925 | 148.307 / 164.462 |
| rare | 137.548 / 139.030 | 175.473 / 171.716 | 137.548 / 139.031 | 175.473 / 171.716 |
| short | 0.0092 / 0.0089 | 0.0170 / 0.0169 | 145.215 / 146.268 | 146.833 / 166.770 |
| common | 53.106 / 61.385 | 63.950 / 73.475 | 139.659 / 164.537 | 187.885 / 185.317 |
| repetitive | 0.0523 / 0.0517 | 0.1728 / 0.1014 | 144.013 / 138.290 | 175.862 / 143.514 |
| unicode | 120.489 / 106.622 | 132.184 / 137.609 | 160.302 / 143.089 | 176.896 / 178.651 |
| insensitive | 123.163 / 124.640 | 139.415 / 161.752 | 299.133 / 302.321 | 356.626 / 393.360 |

Exhaustion min/max spread is material: common spans 137.678–198.865 ms in
session 1 and 140.346–189.729 ms in session 2; insensitive spans
293.770–360.896 and 294.076–408.206 ms. Common median shifts about 18% between
sessions. Future variants need alternating baseline/variant trials and gains
beyond this noise; these sessions establish reproducibility of IDs, not tight
latency stability. Full per-class min/max and CPU medians remain in the text
summaries; CPU samples use approximately 15.625 ms accounting increments here.

Synthetic builds took 965.471 / 1135.040 ms wall and 937.500 / 1140.620 ms CPU.
Logical storage was 96.4501 bytes per searchable entry. Build private bytes were
112,123,904 in both sessions; peak working sets were 124,223,488 / 124,256,256
bytes. Maximum per-trial private usage was 121,200,640 bytes in both sessions.
Cancellation probes all returned CANCELLED (210/210 per session); nearest-rank
p50 was 0.0997 / 0.0990 ms and p95 was 0.1924 / 0.1763 ms.
Fresh 1,000-file ingestion took 39.9917 / 36.3683 ms wall and 31.250 / 46.875 ms
CPU with exact name parity and zero skips. No live NTFS journal, incremental
update, persistence, or 10M cost is measured by this baseline.
