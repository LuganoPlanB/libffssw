# Reproducible workloads

See the [benchmark harness](https://github.com/LuganoPlanB/libffssw/blob/main/bench/main.cpp), [trigram experiment](https://github.com/LuganoPlanB/libffssw/blob/main/bench/trigram.cpp) and [published measurements](https://github.com/LuganoPlanB/libffssw/tree/main/docs/measurements).
Run the commands below from a full clone of the [main branch](https://github.com/LuganoPlanB/libffssw/tree/main).

### Replaying archived experiments

Download the linked ZIP for the experiment or use the copy from `main`.
Each patch applies to the parent of the commit that first added its archive.
In a clean clone, set `$experiment` to `typing`, `parallel` or `simd`.

```powershell
$experiment = "typing"
$archive = "docs/measurements/$experiment-prototype.zip"
$added = git log -1 --diff-filter=A --format=%H -- $archive
if (!$added) { throw "Fetch full history first" }
$work = Join-Path $env:TEMP ([guid]::NewGuid().ToString())
Expand-Archive $archive -DestinationPath $work
git worktree add --detach "$work/src" "$added^"
Set-Location "$work/src"
git apply "../$experiment-prototype.patch"
cmake --preset release
cmake --build --preset release
```

Run the matching commands below from that worktree.

## Typing reuse decision (L9)

Retain fresh paged serial queries. The bounded session prototype improves some
completed prefix extensions, but does not establish a final-input first-page p95
improvement beyond paired baseline variation on the frozen typing traces.

Final-input first-page p95 in milliseconds (30 samples per cell):

| Entries | Scenario | Scalar A / B | Reuse | Baseline p95 spread |
| ---: | --- | ---: | ---: | ---: |
| 100K | L4 complete | 7.269 / 6.749 | 10.248 | 0.520 |
| 100K | plan complete | 5.360 / 6.108 | 6.201 | 0.748 |
| 100K | L4 interrupted | 5.450 / 5.481 | 5.112 | 0.031 |
| 100K | plan interrupted | 5.479 / 5.704 | 6.146 | 0.225 |
| 1M | L4 complete | 161.664 / 167.004 | 164.097 | 5.340 |
| 1M | plan complete | 148.262 / 146.445 | 147.716 | 1.817 |
| 1M | L4 interrupted | 148.394 / 146.201 | 148.566 | 2.193 |
| 1M | plan interrupted | 148.392 / 147.359 | 147.970 | 1.033 |

There are useful isolated gains: the eligible plan `abc` step p95 improves from
0.797/0.724 to 0.0585 ms at 100K and 1.645/1.518 to 0.1042 ms at 1M. Each size
executes 120 eligible refinements. However, the final edit invalidates reuse;
its 1M gains fall inside the A/B p95 spread, and 100K complete traces regress.
The isolated 100K interrupted L4 improvement does not repeat at 1M. This does not
justify retaining the session machinery for the specified end-to-end objective.

Peak retained cache payload is 400,020 / 4,000,020 bytes at 100K / 1M. Process
lifetime peak working set is 26,742,784 / 219,090,944 bytes; maximum private usage
is 25,288,704 / 238,415,872 bytes. Maximum per-step p95 CPU is 15.625 / 171.875 ms;
the CSV summary provides CPU and exhaustion p95 for every step and variant.
Corpus builds take 51.348 / 938.816 ms; synthetic generation append/rebuild takes
37.211 / 774.551 ms. These are one-time observations on the L4/L8 machine and
MSVC Release configuration. The delivered 1M replay ran after builds/tests
completed; an earlier overlapping run was excluded from these samples.

The experiment uses the unchanged version-1 seed-42 100K/1M corpora and exact
literal options. Scenario 0 replays the L4 trace `a, ar, arc, ar, ax`; scenario 1
replays `a, ab, abc, ab, ax`. Scenarios 2/3 repeat these traces but cancel the
first request after its first page and publish a new immutable snapshot before
step 2. That generation appends `abc_arc_new`, making stale candidate reuse
observable. Completed intermediate requests exercise eligible reuse; interrupted
ones never finish merely to fill a cache. Pages contain 50 IDs. Each scenario
warms up once and then runs 30 paired scalar-A / reuse / scalar-B trials.

Each row measures from receiving that input through its first page and through
exhaustion (or explicit cancellation). The final-input metric is step 4's
`first_ms`; earlier query completion is deliberately excluded from that metric.
First-page availability includes query/session setup and cache allocation. Total
latency includes appending output IDs; scalar total also includes query release.
All completed responses are compared as full ordered ID vectors with fresh scans
outside timing; cancelled responses must equal their ordered prefix. Checksums
are computed after comparison. This is a synchronous replay with explicit early
retirement, not a model of arbitrary asynchronous input arrival times.

The session budget is 4 MiB including allocated ID capacity and copied literal
capacity plus NUL. The prototype preallocates an ID buffer bounded by the corpus
size, compacts refinements in place, drops overflow lists and never reuses
incomplete requests. Completed sessions hold a weak snapshot identity and cannot
pin obsolete snapshots. Ordinary active-query matcher/snapshot ownership and
constant object bookkeeping are outside the cache budget. Process memory fields
include two generations, oracle vectors, output, runtime and lifetime peaks;
they do not isolate cache allocation. CPU is process time with coarse Windows
accounting. `build_ms` is the frozen corpus build; `refresh_ms` is the synthetic
append/rebuild, not an NTFS update measurement. There is no additional persistent
index or publication work after removing the prototype.

Raw samples and nearest-rank per-step summaries live in
[typing-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/typing-100k.csv), [typing-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/typing-1m.csv) and [typing-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/typing-summary.csv). Generate
the summary from the repository root with:

[Summary script](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/summarize_typing.py)

```powershell
python docs/measurements/summarize_typing.py > docs/measurements/typing-summary.csv
```

Use [typing-prototype.zip](https://github.com/LuganoPlanB/libffssw/raw/main/docs/measurements/typing-prototype.zip) with the archived experiment instructions above. Build Debug as well for the refine test.

```powershell
./out/build/release/Release/winsearch_bench_typing.exe 100000 typing-100k.csv
./out/build/release/Release/winsearch_bench_typing.exe 1000000 typing-1m.csv
ctest --preset debug --output-on-failure --no-tests=error -R '^refine$'
```

Build Debug before the archived `refine` check. Its coverage includes cap eviction,
oversized copied literals, Unicode halves/pairs, options, cancellation, incomplete
pages, edits and obsolete-generation lifetime. The retained `typing_trace` CTest
exercises the real C ABI on both traces and both match modes, a new generation
with an inserted match, incomplete tiny pages and 100 rapid cancellations. There
is no production reuse switch or session cache after this decision.

## Frozen corpus

Corpus version 1 uses seed 42 by default. [bench/corpus.cpp](https://github.com/LuganoPlanB/libffssw/blob/main/bench/corpus.cpp) generates synthetic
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

Published runs include [baseline 1](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/baseline-1.csv) and [baseline 2](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/baseline-2.csv).

Build with `cmake --preset release` and `cmake --build --preset release`.
From the repository run twice, using distinct output and nonexistent fixture paths:

```powershell
./out/build/release/Release/ffssw_bench.exe --entries 1000000 --seed 42 --runs 30 --output docs/measurements/baseline-1.csv --fixture out/ingestion-1
./out/build/release/Release/ffssw_bench.exe --entries 1000000 --seed 42 --runs 30 --output docs/measurements/baseline-2.csv --fixture out/ingestion-2
```

The harness links the actual C ABI implementation and uses `ffssw_query_next`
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
operation is `ffssw_open_folder`; generated names must match the inventory
and no skips are permitted. Cleanup removes only files and directory created by
that invocation. A preexisting fixture directory is rejected. This records
fresh ingestion with uncontrolled OS cache state, not cold disk-cache latency.

CSV files preserve raw samples; adjacent text files retain nearest-rank p50/p95
(sorted rank `ceil(p*n)`), min/max total latency, build costs, and ingestion.
Machine and build details are in [machine.json](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/machine.json). Measurements are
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

## Parallel scan decision, 2026-12-22 UTC

Retain serial scanning for every query. There is no enabled parallel crossover
or public experiment switch. The tested parallel prototype improves selective
scans but regresses first-page latency and dense-result exhaustion beyond the
paired baseline variation at both 100K and 1M entries. Candidate count alone
cannot distinguish these workloads. A workload classifier or shared worker pool
would be a separate experiment; neither is introduced here.

The experiment used the unchanged L4 corpus, seed 42, seven term classes and page
capacity 50 on the machine described in [machine.json](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/machine.json), in Release
with the same compiler and flags. Requested worker counts were 2 and the hardware
cap of 8. The baseline uses the actual C ABI serial cursor (one reader, zero
background workers). Concurrency is one or two independently paged cursors; raw
rows record the maximum latency until every cursor has its first page and until
every cursor has exhausted and destroyed its cursor. This includes thread startup,
scheduling, joins and cursor release. Output storage, matching options and expected
ordered IDs are prepared before timing. Complete result vectors are compared
exactly to the scalar result after timing; this is stronger than checksum-only
validation. Corpus hashes and hit counts are retained in every row. The frozen
L4 oracle and existing baseline checksums remain the reference.

Each class and concurrency runs one unrecorded warmup round, then 30 alternating
rounds of serial-A (variant 0), two workers (1), eight workers (2), serial-B (3).
`workers` is requested workers; `granted_min/max` is the minimum/maximum actually
reserved across the cursors in that batch. The global reservation cap remains 8;
zero granted uses serial scanning. Concurrent cap trials therefore include a
serial cursor competing with a parallel one. The min/max columns describe a
batch, not the simultaneous sum. This asymmetry and first-page sensitivity argue
against enabling the prototype.

Raw samples: [parallel-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/parallel-100k.csv) and [parallel-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/parallel-1m.csv) (1,680 rows
each). [parallel-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/parallel-summary.csv) has nearest-rank p50/p95, baseline min/max spread,
CPU, memory and actual worker ranges for every class and concurrency. Recompute:

[Summary script](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/summarize_parallel.py)

```powershell
python docs/measurements/summarize_parallel.py > docs/measurements/parallel-summary.csv
```

CPU is process kernel+user accounting including all readers and workers; short
samples may be zero due to accounting granularity. Private usage is current
process usage; peak working set is process lifetime peak, including expected IDs,
output vectors, runtime allocations and earlier variants. Neither isolates worker
allocation. The prototype reserves at most 128 result IDs per worker queue plus a
128-ID local batch, excluding deque overhead, stacks and synchronization objects.
There is no per-snapshot parallel index or refresh work: workers scan a pinned
immutable generation, and all extra state exists only for a cursor lifetime.
`build_ms` records unchanged corpus generation/validation/sort costs. NTFS update
performance was not remeasured; removal leaves that implementation unchanged.

Use [parallel-prototype.zip](https://github.com/LuganoPlanB/libffssw/raw/main/docs/measurements/parallel-prototype.zip) with the archived experiment instructions above. The archive includes the benchmark and concurrency tests.

```powershell
./out/build/release/Release/winsearch_bench_parallel.exe 100000 parallel-100k.csv
./out/build/release/Release/winsearch_bench_parallel.exe 1000000 parallel-1m.csv
```

The patch is a documented experiment artifact and is outside all build targets.
`parallel_policy` verifies the retained serial behavior through the actual C ABI
across all seven densities, tiny and normal pages, cancelled cursors and concurrent
independent readers. Existing cursor/scalar tests retain the allocation, Unicode
and lifetime checks. The archived `parallel_scan` test additionally checks blocked
producer/consumer shutdown and ordered draining when the earliest range finishes
last.

Representative single-cursor p95 observations (milliseconds):

| Entries / term | Serial-A / B first | 2 / 8 workers first | Serial-A / B all | 2 / 8 workers all |
| --- | ---: | ---: | ---: | ---: |
| 100K short/all-hit | 0.0118 / 0.0211 | 0.2362 / 0.3290 | 4.630 / 5.841 | 11.436 / 24.036 |
| 1M short/all-hit | 0.0422 / 0.0343 | 0.3582 / 0.3355 | 157.938 / 166.649 | 177.675 / 287.593 |
| 1M absent | 152.215 / 145.915 | 86.628 / 34.727 | 152.218 / 145.917 | 86.649 / 34.781 |

These are local observations, not a general hardware claim. The first-page
regression is substantial compared with either paired serial baseline, including
on the larger corpus; throughput improvements on absent queries do not justify
automatic dispatch for unknown match densities.

At 1M, dense-query exhaustion p95 CPU was 140.625 / 171.875 ms for serial-A / B,
250 ms for two workers and 703.125 ms for eight workers. Serial exhaustion ranges
were 136.331–158.187 / 136.245–181.857 ms, versus 159.654–208.440 and
236.293–294.834 ms for the prototypes. Private process usage across the 1M run
was 114,696,192–123,535,360 bytes, with peak working set 123,858,944 bytes;
100K peak was 17,227,776 bytes. Corpus build took 50.8798 / 906.933 ms at
100K / 1M. Memory counters are process-level observations with the limitations
above, not evidence that worker stacks cost nothing. All 3,360 measured batches
completed exact ordered-vector checks (5,040 cursor scans), plus warmups.

## AVX2 experiment: keep scalar

L10 removed the AVX2 first-code-unit filter after 30 paired baselineA / AVX2 /
baselineB runs per workload on the same frozen L4 seed-42 corpus. This was an
independent experiment against the retained scalar implementation: L8 parallel
and L9 refinement variants had already been removed, so no retained accelerators
exist to combine. The machine was an Intel Core Ultra 7 258V with 8 logical
processors; Windows x64, MSVC 14.42, Release. Actual AVX2 executed in the differential
fixture (26,968 comparisons including guard pages and forced feature disablement).

The 100K and 1M corpora retain checksums 2308702602871994704 and
13516740262262335517. All seven original L4 queries and options are unchanged.
Additional common-first (`a`) and absent rare-first (`q`) probes scan the same
ordered corpus with names <=32 and >32 UTF-16 units selected separately; these
are diagnostic slices, not new corpora. Each of the 1,980 measured scans compared
its complete ordered ID vector against a fresh scalar warmup, outside timing.

| 1M workload | Scalar A / B first p95 ms | AVX2 first p95 ms | Scalar A / B all p95 ms | AVX2 all p95 ms |
| --- | ---: | ---: | ---: | ---: |
| absent | 143.710 / 141.312 | 244.263 | 143.710 / 141.312 | 244.263 |
| rare | 163.082 / 161.618 | 294.002 | 163.082 / 161.618 | 294.002 |
| common | 65.783 / 62.377 | 89.680 | 174.634 / 156.914 | 236.650 |
| all-hit | 0.0159 / 0.0193 | 0.0138 | 178.053 / 160.191 | 171.466 |
| short names, common-first | 2.120 / 2.046 | 2.042 | 127.159 / 141.670 | 152.686 |
| long names, rare-first | 34.604 / 34.122 | 40.114 | 34.604 / 34.122 | 40.114 |

For absent 1M queries the baseline exhaustion ranges were 134.814–145.951 and
135.455–141.839 ms versus AVX2 230.510–248.041 ms. For all-hit scans AVX2 lies
inside baseline spread (133.966–181.153 and 134.792–167.549 ms), with first-page
differences too small and unstable to justify dispatch. The long-name common-first
probe also overlaps baseline spread; no robust target workload gain was found.
The 100K runs show the same broad regression (rare exhaustion p95 7.549 ms versus
3.547 / 4.284 ms). Unsupported physical hardware was not measured; synthetic
feature-matrix and forced-disable tests covered fallback before removal.

CPU accounting uses process kernel+user time and is coarse (15.625 ms steps).
At 1M, absent CPU p95 was 140.625 / 140.625 ms scalar versus 250 ms AVX2.
Process peak working set was 16,584,704 bytes at 100K and 122,589,184 at 1M;
private usage includes vectors, corpus and runtime, and is reported per sample.
These are shared-process observations, not isolated accelerator memory estimates.
Neither variant has a per-entry accelerator index: extra snapshot bytes and
accelerator-specific update work are zero. Corpus generation, validation and sort
cost 52.520 / 903.807 ms at 100K / 1M, shared by both variants. Query matcher state
contains an extra copied literal in the prototype. NTFS update and compiler wall
time were not remeasured; removal leaves their production implementation and
build sources unchanged. The experimental build added two translation units.

The measurement loop starts after matcher construction and output reservation,
records arrival of the 50th hit (or exhaustion), then scans to exhaustion. It
isolates scan behavior; timings exclude public C ABI overhead, query construction,
cancellation and consumer delays. Baselines and variant use the same loop. These
limits strengthen the removal decision because even the isolated filter regresses.
Raw samples and nearest-rank p95/min/max/CPU/memory summaries are in
[simd-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/simd-100k.csv), [simd-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/simd-1m.csv), [simd-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/simd-summary.csv). Regenerate the summary with:

[Summary script](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/summarize_simd.py)

```powershell
python docs/measurements/summarize_simd.py > docs/measurements/simd-summary.csv
```

Use [simd-prototype.zip](https://github.com/LuganoPlanB/libffssw/raw/main/docs/measurements/simd-prototype.zip) with the archived experiment instructions above.

```powershell
ctest --preset release --output-on-failure --no-tests=error -R simd_diff
./out/build/release/Release/simd_bench.exe 100000 simd-100k.csv
./out/build/release/Release/simd_bench.exe 1000000 simd-1m.csv
```

The archive is outside build targets. Production retains unconditional scalar
matching on every CPU, with no CPU dispatch or public experiment switch.
`simd_fallback` compares scalar and paged C ABI results to the independent oracle
for all seven L4 workloads in both matching modes, including non-ASCII fallback.

## Trigram experiment: retain offline opt-in only

L11 retains `ffssw_trigram`, `trigram_bench` and `trigram_diff` as buildable
benchmark/test targets under `BUILD_TESTING`. Production never constructs an index
or dispatches to it; the DLL and public C cursor always use scalar matching.
An offline C++ experiment opts in by constructing `experimental::TrigramIndex`
with a non-null shared immutable snapshot and calling `scan` with that snapshot.
This is an internal interface, not an installed API or public switch.

The 48-bit keys contain exactly three UTF-16 units. Flat postings contain unique
ordered ranks; intersection starts with the shortest list and scalar matching
verifies each surviving name. Holding the source snapshot pins its identity.
Different snapshots, terms shorter than three units and ordinal insensitive
matching use scalar fallback. The prototype eagerly materializes all hits;
its first-page measurement therefore includes the whole intersection and scalar
verification, even for dense matches. A future lazy cursor would need separate
implementation and measurement before any production policy could be considered.

Thirty alternating baselineA / trigram / baselineB scans used each original L4
workload unchanged, plus exact `000` (very common trigram) and `QQQ` (absent).
The seed-42 100K and 1M checksums remain 2308702602871994704 and
13516740262262335517. All 1,620 timed scans checked complete ordered IDs against
a scalar warmup outside timing. Baselines use the retained public cursor in
50-hit pages, including creation and exhaustion; variants use the eager internal
interface including matcher construction. Both reserve output before timing.
Process CPU uses coarse 15.625 ms accounting, so zero means below its resolution.
No accelerators remain from L8–L10 to combine; scalar is the fastest retained scan.
Same Windows x64/MSVC 14.42 Release machine as L10, Intel Core Ultra 7 258V.

| 1M term | Scalar A / B first p95 ms | Trigram first p95 ms | Scalar A / B all p95 ms | Trigram all p95 ms |
| --- | ---: | ---: | ---: | ---: |
| absent | 142.105 / 141.305 | 0.0139 | 142.107 / 141.307 | 0.0140 |
| rare | 132.987 / 133.849 | 0.0207 | 132.989 / 133.852 | 0.0207 |
| common (`report_`) | 53.514 / 51.480 | 18.500 | 139.220 / 137.314 | 18.500 |
| common trigram (`000`) | 0.0211 / 0.0144 | 198.095 | 190.458 / 175.824 | 198.095 |
| short/all-hit (fallback) | 0.0126 / 0.0112 | 140.834 | 143.583 / 142.028 | 140.834 |

Rare and absent gains exceed measured spread at both sizes: 1M rare baseline
all-hit exhaustion ranges were 127.639–134.679 / 126.971–133.895 ms, versus
0.0177–0.0231 ms. At 100K rare ranges were 2.5223–8.7108 / 2.5615–9.7180 ms,
versus 0.0023–0.0093 ms. For `000`, 1M exhaustion overlaps baseline spread
(141.752–196.992 / 142.655–179.035 ms versus 141.909–202.214 ms), while first
page regresses substantially. Short and insensitive fallback retain scalar
exhaustion but eager collection delays the first page. At 1M absent/rare CPU
p95 was 0 ms at accounting resolution versus 140.625–156.250 ms baseline;
`000` CPU p95 was 171.875 ms versus 187.500 ms. Raw samples and all category
min/max/p95/CPU/memory values are in [trigram-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-100k.csv), [trigram-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-1m.csv), [trigram-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-summary.csv).

The cost observations in [trigram-costs.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-costs.csv) are single builds,
not 30-run build distributions. At 100K / 1M, index construction took
242.389 / 2803.790 ms and retained posting/list capacity was
9,443,520 / 95,855,880 bytes (94.44 / 95.86 extra bytes per entry, excluding
the pinned shared snapshot and object header). Exact reservation bounds builder
postings and final arrays; peak still includes both simultaneously. Initial
process peak working set was 62,926,848 / 585,793,536 bytes. Private process
usage rose from 12,070,912 / 111,927,296 before indexing to
21,573,632 / 207,855,616 bytes after it. These are process observations, not
allocator-isolated measurements; runtime, output and warmup vectors also count.

Refresh copied the same catalogue plus one insertion, validated and sorted it,
then rebuilt all postings while the old snapshot and index remained pinned.
At 100K / 1M this cost 39.981 / 825.435 ms for catalogue rebuild plus
226.937 / 2887.760 ms for indexing, totaling 266.917 / 3713.200 ms before a
replacement could be published. Pinned old/new private usage reached
42,958,848 / 415,236,096 bytes and cumulative peak working set
82,227,200 / 779,313,152 bytes. Index maintenance dominates these updates;
the benchmark covers in-memory publication readiness, not NTFS I/O or lock time.
No incremental postings maintenance was implemented or claimed.

Conservative amortization uses the faster baseline minimum minus the variant
maximum exhaustion time, rounded up against one additional index build.
The initial build needs approximately 97 / 23 rare queries or 69 / 21 absent
queries at 100K / 1M before repaying that CPU wall cost. Memory and dense-query
first-page penalties do not amortize through these counts. Each refresh incurs
a new rebuild cost. This supports a workload-specific offline opt-in for stable
catalogues with repeated selective queries, and rejects automatic production
indexing or dispatch. No production snapshot/update overhead was added.

Reproduce from the source tree with the existing VS17 environment:

[Trigram summary script](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/summarize_trigram.py)

```powershell
cmake --preset release
cmake --build --preset release --target trigram_bench trigram_diff
ctest --preset release --output-on-failure --no-tests=error -R trigram_diff
./out/build/release/Release/trigram_bench.exe 100000 30 docs/measurements/trigram-100k.csv
./out/build/release/Release/trigram_bench.exe 1000000 30 docs/measurements/trigram-1m.csv
python docs/measurements/summarize_trigram.py > docs/measurements/trigram-summary.csv
```

The benchmark prints construction and pinned-refresh counters for the costs
table. `trigram_diff` covers repeated grams, forward and reverse out-of-order
grams (`abcXbcd`, `bcdXabc` versus `abcd`), surrogate windows, Unicode,
short/insensitive fallback and replacement snapshots. `trigram_fallback` checks
production C ABI pages against the independent oracle with the index disabled,
including pathological names, unsupported modes for the accelerator, and refresh.
