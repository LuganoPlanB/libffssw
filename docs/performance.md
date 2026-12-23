# Search benchmarks

See the [benchmark harness](https://github.com/LuganoPlanB/libffssw/blob/main/bench/main.cpp), [trigram experiment](https://github.com/LuganoPlanB/libffssw/blob/main/bench/trigram.cpp) and [published measurements](https://github.com/LuganoPlanB/libffssw/tree/main/docs/measurements).
Run the commands below from a full clone of the [main branch](https://github.com/LuganoPlanB/libffssw/tree/main).

The DLL scans names on one thread. In these tests the serial scan returned
the first page quickly across a wide range of queries. Workers delayed common
results, and reusing a previous search rarely helped with the final edit.
An index of three-character sequences helped rare queries but made updates
expensive.

Start with the baseline to see what the timings include. The experiments
below use the same names so you can compare results. All measurements here
come from one Windows x64 machine. A different processor, compiler or mix of
names can change the outcome.

## How the benchmark generates names

Corpus version 1 uses seed 42 by default. [bench/corpus.cpp](https://github.com/LuganoPlanB/libffssw/blob/main/bench/corpus.cpp) generates synthetic
names without reading the filesystem or relying on the locale or system
randomness. The reference runs use 100,000 and 1,000,000 entries. You can
also request 10,000,000. Counts exclude the synthetic root.

Each basename has an eight-way rotating prefix (ASCII, CJK, Cyrillic, accented
Latin, or a supplementary Unicode folder symbol), a SplitMix64-derived fragment,
an eight-digit unique entry ID, and a rotating extension. Every fourth name has
a longer random fragment. Every tenth name contains `zzzzz`. The last entry
alone contains `unique-needle`. All entries are children of the synthetic root.
This layout isolates the cost of scanning names. Real directory trees have
more varied shapes. The generator writes directly into the catalogue. Only
the small correctness test keeps a second copy of the names as a reference.

Queries cover absent, one-hit, short/all-hit, common-prefix, repeated-gram,
mixed-script, and ordinal ignore-case terms. The frozen typing trace is
`a`, `ar`, `arc`, `ar`, `ax` (including a backspace and replacement).
Query strings and expected counts are constructed before measurement.

The noncryptographic FNV-1a checksum starts at 14695981039346656037 and multiplies
by 1099511628211 after each byte XOR, modulo 2^64. All fields use little-endian order. The input starts with
uint32 version (1), uint64 seed, uint64 count, followed in ascending ID order by
uint32 ID, uint64 name length in UTF-16 units, and uint16 code units without NUL.
The synthetic root, identities, paths, and query options are excluded.

| Entries | Seed | Version 1 checksum (decimal) |
| ---: | ---: | ---: |
| 257 | 42 | 1401524490516033859 |
| 100,000 | 42 | 2308702602871994704 |
| 1,000,000 | 42 | 13516740262262335517 |

The `bench_smoke` test checks the hashes above, compares seeds and verifies
the order of results against an independent search over 257 entries. It also
checks hit counts (0, 1, 257, 33, 25, 32, 33), typing traces and size limits.
We haven't measured memory use or speed at 10M.

```powershell
ctest --preset debug --output-on-failure --no-tests=error -R '^bench_smoke$'
```

## Paged scalar baseline

Published runs include [baseline 1](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/baseline-1.csv) and [baseline 2](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/baseline-2.csv).

Build with `cmake --preset release` and `cmake --build --preset release`.
Run the benchmark twice from the repository root. Give each run its own output file and a fixture directory that doesn't exist yet.

```powershell
./out/build/release/Release/ffssw_bench.exe --entries 1000000 --seed 42 --runs 30 --output docs/measurements/baseline-1.csv --fixture out/ingestion-1
./out/build/release/Release/ffssw_bench.exe --entries 1000000 --seed 42 --runs 30 --output docs/measurements/baseline-2.csv --fixture out/ingestion-2
```

The harness calls `ffssw_query_next` with room for 50 IDs. After one warmup
per query class, it records 30 trials. A single steady clock starts before
query creation and measures time to the first page and to the last result.
The scan writes ordered IDs into a buffer allocated before timing starts.
The harness releases the query, compares every ID with the scalar reference
and computes checksums outside the timed interval. The small correctness
test checks that reference independently.

CPU time adds kernel and user time from `GetProcessTimes`. A fast scan can
finish between ticks and register zero. Logical bytes per entry include the
entry records (including the root), name data and ordered IDs. They exclude
unused capacity and object overhead.

Build time covers generation, hashing, validation and sorting. The harness
samples build memory before allocating comparison and output buffers.
Per-trial private memory and the process's peak working set include those
buffers, the runtime and other allocations.

Every trial also runs a separate cancellation test with an absent term,
regardless of the row's query class. Once the reader signals that it has
started, the controller waits 1 ms and times the interval from cancellation
until the reader thread joins. This includes scheduling overhead.
`cancel_ms=-1` means the reader finished too soon to measure cancellation.
The scan timings exclude this test and memory sampling.

After the warm scans the harness creates 1,000 empty files in a new directory.
It times only `ffssw_open_folder`, then verifies every name and checks that
the scan skipped nothing. It refuses to use an existing directory and cleans
up only the files and directory it created. The OS disk cache may already
contain some of the data.

CSV files preserve raw samples. Adjacent text files report nearest-rank p50/p95
(sorted rank `ceil(p*n)`), min/max total latency, build costs, and ingestion.
Machine and build details are in [machine.json](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/machine.json). Measurements are
specific to this machine. The `bench_baseline` test runs a smaller version
of the search and folder scan in both Debug and Release.

## Observed baseline, 2026-12-22 UTC

Two sequential Release processes on the same Core Ultra 7 258V host, Windows
26300.10251, MSVC 19.42.34444.0, produced 210 rows each (seven classes, 30 trials).
Both reproduced corpus hash 13516740262262335517 and identical ordered ID checksums
for every class. No comparison failed. The baseline uses no parallel workers.

Times are in milliseconds. Each pair shows session 1 / session 2.

| Class | First p50 | First p95 | Exhaustion p50 | Exhaustion p95 |
| --- | ---: | ---: | ---: | ---: |
| absent | 145.386 / 146.925 | 148.306 / 164.461 | 145.386 / 146.925 | 148.307 / 164.462 |
| rare | 137.548 / 139.030 | 175.473 / 171.716 | 137.548 / 139.031 | 175.473 / 171.716 |
| short | 0.0092 / 0.0089 | 0.0170 / 0.0169 | 145.215 / 146.268 | 146.833 / 166.770 |
| common | 53.106 / 61.385 | 63.950 / 73.475 | 139.659 / 164.537 | 187.885 / 185.317 |
| repetitive | 0.0523 / 0.0517 | 0.1728 / 0.1014 | 144.013 / 138.290 | 175.862 / 143.514 |
| unicode | 120.489 / 106.622 | 132.184 / 137.609 | 160.302 / 143.089 | 176.896 / 178.651 |
| insensitive | 123.163 / 124.640 | 139.415 / 161.752 | 299.133 / 302.321 | 356.626 / 393.360 |

For the common term, the time to read all results ranged from
137.678–198.865 ms in session 1 and 140.346–189.729 ms in session 2. The
median moved by about 18%. For case-insensitive queries the ranges were
293.770–360.896 and 294.076–408.206 ms. The two runs agreed on every ID,
but their timings varied enough that later experiments alternate the baseline
and candidate implementations. The text summaries include the full ranges
and CPU medians. CPU accounting advanced in roughly 15.625 ms steps.

Synthetic builds took 965.471 / 1135.040 ms wall and 937.500 / 1140.620 ms CPU.
Logical storage was 96.4501 bytes per searchable entry. Build private bytes were
112,123,904 in both sessions. Peak working sets were 124,223,488 / 124,256,256
bytes. Maximum per-trial private usage was 121,200,640 bytes in both sessions.
Cancellation probes all returned CANCELLED (210/210 per session). Nearest-rank
p50 was 0.0997 / 0.0990 ms and p95 was 0.1924 / 0.1763 ms.
Fresh 1,000-file ingestion took 39.9917 / 36.3683 ms wall and 31.250 / 46.875 ms
CPU with exact name parity and zero skips. No live NTFS journal, incremental
update, persistence, or 10M cost is measured by this baseline.

## Legacy literal queries with extended query support

The [paired measurements and replay script](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/query-literal.zip)
cover the public literal cursor before and after the addition of filters and
term composition. All four Windows x64 Release comparisons on 100,000
synthetic entries agreed on ordered IDs and result counts. The first
filter-only comparison flagged two cold Unicode metrics, which did not
recur in the ten-block repeat. The final ten- and twenty-block comparisons
stayed within the paired regression thresholds. Timing variation limits
what these measurements can establish about latency.

## How to replay an archived experiment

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

## When do parallel scans help? (2026-12-22 UTC)

The DLL scans names on one thread. Workers helped when few names matched,
but they delayed the first page and took longer to return dense results.
Those costs exceeded the variation between baseline runs at both 100K and
1M. Catalogue size alone can't predict how many results a query will return.
We didn't test a workload classifier or shared worker pool.

We used the same seven queries, seed 42, page size of 50 and Release build
on the machine described in [machine.json](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/machine.json).
The prototype requested either two workers or the machine limit of eight.
The baseline used the public C API with one reader and no background workers.
Each batch ran one or two independent readers. First-page timing ends when
every reader has a page. Total time ends when the last reader
releases its query. These times include thread startup, scheduling and joins.

The harness prepares matching options, output buffers and expected results
before timing. Afterward it compares every ID in order against the scalar
reference. Each row also records the corpus hash and hit count.

For each query and reader count, one warmup precedes 30 rounds. Each round
runs serial A (0), two workers (1), eight workers (2) and serial B (3).
`workers` records the request. `granted_min/max` gives the smallest and largest
allocation to any cursor in the batch. All cursors share a cap of eight.
If the first reader takes all eight, the second runs a serial scan.

You can find the raw samples in [parallel-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/parallel-100k.csv) and [parallel-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/parallel-1m.csv) (1,680 rows
each). [parallel-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/parallel-summary.csv) has nearest-rank p50/p95, baseline min/max spread,
CPU, memory and actual worker ranges for each query class and reader count. Run the summary script to reproduce the figures.

[Summary script](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/summarize_parallel.py)

```powershell
python docs/measurements/summarize_parallel.py > docs/measurements/parallel-summary.csv
```

CPU time includes all readers and workers. A short scan can register zero.
The private memory and peak working set include reference IDs, results,
runtime allocations and, for the lifetime peak, earlier trials. Each worker
can queue 128 IDs and keep another 128 locally. That limit excludes the deque
itself, thread stacks and synchronization objects.

Workers share the query snapshot. Their state lasts only for the query, so
the prototype adds no index or refresh step. `build_ms` still covers name
generation, validation and sorting. We didn't repeat the NTFS update timings.

Use [parallel-prototype.zip](https://github.com/LuganoPlanB/libffssw/raw/main/docs/measurements/parallel-prototype.zip) with the archived experiment instructions above. The archive includes the benchmark and concurrency tests.

```powershell
./out/build/release/Release/winsearch_bench_parallel.exe 100000 parallel-100k.csv
./out/build/release/Release/winsearch_bench_parallel.exe 1000000 parallel-1m.csv
```

The normal build excludes the archived patch.
`parallel_policy` verifies the retained serial behavior through the actual C ABI
across all seven densities, tiny and normal pages, cancelled cursors and concurrent
independent readers. Existing cursor/scalar tests retain the allocation, Unicode
and lifetime checks. The archived `parallel_scan` test additionally checks blocked
producer/consumer shutdown and ordered draining when the earliest range finishes
last.

The table gives p95 times in milliseconds for one reader.

| Entries / term | Serial-A / B first | 2 / 8 workers first | Serial-A / B all | 2 / 8 workers all |
| --- | ---: | ---: | ---: | ---: |
| 100K short/all-hit | 0.0118 / 0.0211 | 0.2362 / 0.3290 | 4.630 / 5.841 | 11.436 / 24.036 |
| 1M short/all-hit | 0.0422 / 0.0343 | 0.3582 / 0.3355 | 157.938 / 166.649 | 177.675 / 287.593 |
| 1M absent | 152.215 / 145.915 | 86.628 / 34.727 | 152.218 / 145.917 | 86.649 / 34.781 |

On this machine, the first page arrived later than in either serial run,
even on the larger corpus. The gain for absent terms didn't justify starting
workers before knowing how many matches to expect.

At 1M, dense-query exhaustion p95 CPU was 140.625 / 171.875 ms for serial-A / B,
250 ms for two workers and 703.125 ms for eight workers. Serial exhaustion ranges
were 136.331–158.187 / 136.245–181.857 ms, versus 159.654–208.440 and
236.293–294.834 ms for the prototypes. Private process usage across the 1M run
was 114,696,192–123,535,360 bytes, with peak working set 123,858,944 bytes.
100K peak was 17,227,776 bytes. Corpus build took 50.8798 / 906.933 ms at
100K / 1M. Memory counters are process-level observations with the limitations
above, not evidence that worker stacks cost nothing. All 3,360 measured batches
completed exact ordered-vector checks (5,040 cursor scans), plus warmups.

## Does reusing earlier results help while you type?

The baseline starts a new search for each edit. Reusing an earlier result
helped when the user extended a prefix, but the advantage rarely survived
the final edit. Only one interrupted trace at 100K beat the variation
between ordinary scans, and that gain disappeared at 1M.

The table shows p95 times in milliseconds from the final edit to the first page, with 30 samples per cell.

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

The clearest win came midway through a search. When the prefix reached
`abc`, p95 fell from 0.797/0.724 to 0.0585 ms at 100K and from 1.645/1.518
to 0.1042 ms at 1M. Each size had 120 edits that could reuse earlier results.
The final edit invalidated the cache. At 1M the gain fell within the A/B
spread. At 100K the complete traces got slower. The interrupted trace that
improved at 100K showed no consistent gain at 1M.

The cache held up to 400,020 / 4,000,020 bytes at 100K / 1M. The process
peaked at 26,742,784 / 219,090,944 bytes of working set and
25,288,704 / 238,415,872 bytes of private memory. The highest p95 CPU time
for any step was 15.625 / 171.875 ms. The CSV gives the p95 CPU time and
time to read all results for each step.

Building the two corpora took 51.348 / 938.816 ms. Adding a name and
rebuilding took 37.211 / 774.551 ms. These are single observations from
the same MSVC Release setup as the baseline. The 1M replay ran after the
builds and tests finished. We excluded an earlier run that overlapped them.

Scenario 0 (L4) replays `a, ar, arc, ar, ax`. Scenario 1 (plan) uses
`a, ab, abc, ab, ax`. Scenarios 2 and 3 repeat those traces but cancel the
first query after one page. Before step 2 the harness adds `abc_arc_new`
to a new snapshot so that reusing stale results would miss a match.
Only completed queries can populate the cache. Each scenario uses exact
matching, 50 IDs per page and the same version-1 seed-42 corpora at 100K
and 1M. One warmup precedes 30 paired trials in the order scalar A,
reuse, scalar B.

Timing starts when each input arrives. The harness records the first page
and the end of the query, whether the reader finishes or cancels it. The
final edit uses `first_ms` from step 4, excluding earlier requests. First-page
time includes query setup and cache allocation. Total time includes writing
the IDs and, for the scalar scan, releasing the query.

Outside the timed interval, the harness compares each result with a fresh
scan in the same order. For cancelled queries it compares the prefix already
returned. It computes checksums last. This synchronous replay controls when
queries stop. Real keystrokes can arrive at any time.

The 4 MiB limit covers allocated ID slots and space for the copied search
term, including its terminator. The prototype reserves at most one slot per
entry. It narrows the list in place and discards results that overflow the
buffer. A weak reference lets old snapshots expire. The budget excludes the
active query, its matcher and snapshot, and fixed object overhead.

Process memory includes both generations, reference results, output and the
runtime. Windows reports process CPU time in coarse steps. `build_ms` measures
corpus construction. `refresh_ms` measures a synthetic insertion and rebuild.
Neither measures NTFS replay. The DLL maintains no session cache.

The raw samples and nearest-rank summaries for each step are in
[typing-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/typing-100k.csv), [typing-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/typing-1m.csv) and [typing-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/typing-summary.csv). Generate
the summary from the repository root.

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

The archived `refine` test covers eviction, oversized terms, UTF-16 surrogate
pairs and isolated halves, query options, cancellation, incomplete pages,
edits and the lifetime of old snapshots. The current `typing_trace` test runs
both traces and both match modes through the C API. It adds a match in a new
snapshot, reads small partial pages and cancels 100 queries in quick succession.

## Why the AVX2 filter was slower

The prototype used AVX2 to filter names by their first matching code unit.
We tested it on its own after removing the worker and typing experiments.
Each workload ran 30 rounds of scalar A, AVX2 and scalar B on the seed-42
corpus. The machine had an Intel Core Ultra 7 258V with eight logical
processors and ran Windows x64 with MSVC 14.42 in Release mode. The comparison
test exercised AVX2 directly and included guard pages and forced fallback
among its 26,968 comparisons.

The 100K and 1M corpora retain checksums 2308702602871994704 and
13516740262262335517. We kept the original seven queries and their options.
Additional common-first (`a`) and absent rare-first (`q`) probes scan the same
ordered corpus with names <=32 and >32 UTF-16 units selected separately. These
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

At 1M, an absent term took 134.814–145.951 and 135.455–141.839 ms in the
two scalar runs. AVX2 took 230.510–248.041 ms. When every name matched,
AVX2 fell within the scalar ranges (133.966–181.153 and 134.792–167.549 ms).
First-page differences varied between runs. The long-name probe with a common
first character also overlapped the baseline.

At 100K, the rare term took 7.549 ms at p95 with AVX2 and 3.547 / 4.284 ms
with scalar matching. We tested fallback with simulated CPU features and by
disabling AVX2, but didn't measure hardware without AVX2.

CPU accounting uses process kernel+user time and is coarse (15.625 ms steps).
At 1M, absent CPU p95 was 140.625 / 140.625 ms scalar versus 250 ms AVX2.
Process peak working set was 16,584,704 bytes at 100K and 122,589,184 at 1M.
Private usage includes vectors, corpus and runtime, and is reported per sample.
These are shared-process observations, not isolated accelerator memory estimates.
Neither variant has a per-entry accelerator index: extra snapshot bytes and
accelerator-specific update work are zero. Corpus generation, validation and sort
cost 52.520 / 903.807 ms at 100K / 1M, shared by both variants. Query matcher state
contains an extra copied literal in the prototype. NTFS update and compiler wall
time were not remeasured. Removal leaves their production implementation and
build sources unchanged. The experimental build added two translation units.

Both scans start timing after matcher construction and output allocation.
The harness records the 50th hit, or the end of the scan if there are fewer
matches, then reads any remaining hits. Even without C API overhead, query
setup, cancellation or delays between pages, the filter slowed the scan.

The following files contain the samples and summaries for latency, CPU and memory.
[simd-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/simd-100k.csv), [simd-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/simd-1m.csv), [simd-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/simd-summary.csv). Use the summary script to regenerate the figures.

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

The DLL uses scalar matching on every CPU. The archive is separate from the
build. The `simd_fallback` test compares scalar and paged C results with an
independent reference for all seven workloads in both match modes, including
non-ASCII names.

## What a trigram index costs

A trigram index made rare searches much faster. It also used nearly 96 extra
bytes per entry at 1M and took nearly three seconds to rebuild after a change.
The DLL uses scalar matching. To try the index offline, enable `BUILD_TESTING`
and build `ffssw_trigram`, `trigram_bench` and `trigram_diff`. The internal
C++ experiment constructs `experimental::TrigramIndex` with a non-null shared
snapshot and passes the same snapshot to `scan`. The SDK exposes no such API.

Each 48-bit key holds three UTF-16 code units. For each key, the index
stores a sorted list of unique ranks. It intersects the shortest list first,
then checks each remaining name with the scalar matcher. The index keeps
its source snapshot alive. A different snapshot, a term shorter than three
units or a case-insensitive query falls back to a scalar scan.

The prototype collects every hit before returning the first page. That cost
includes the full intersection and verification even when most names match.
We didn't test a cursor that returns matches as it finds them.

We ran 30 rounds of scalar A, trigram and scalar B for each original query.
Two extra exact searches used `000` (very common) and `QQQ` (absent).
The seed-42 100K and 1M checksums remain 2308702602871994704 and
13516740262262335517. All 1,620 timed scans checked complete ordered IDs against
a scalar warmup outside timing. Baselines use the retained public cursor in
50-hit pages, including creation and exhaustion. Variants use the eager internal
interface including matcher construction. Both reserve output before timing.
Process CPU uses coarse 15.625 ms accounting, so zero means below its resolution.
These runs used the same Intel Core Ultra 7 258V, Windows x64 and MSVC 14.42
Release build settings as the AVX2 experiment.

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
p95 was 0 ms at accounting resolution versus 140.625–156.250 ms baseline.
`000` CPU p95 was 171.875 ms versus 187.500 ms. Raw samples and all category
min/max/p95/CPU/memory values are in [trigram-100k.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-100k.csv), [trigram-1m.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-1m.csv), [trigram-summary.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-summary.csv).

The cost observations in [trigram-costs.csv](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/trigram-costs.csv) are single builds,
not 30-run build distributions. At 100K / 1M, index construction took
242.389 / 2803.790 ms and retained posting/list capacity was
9,443,520 / 95,855,880 bytes (94.44 / 95.86 extra bytes per entry, excluding
the pinned shared snapshot and object header). Exact reservation bounds builder
postings and final arrays. Peak still includes both simultaneously. Initial
process peak working set was 62,926,848 / 585,793,536 bytes. Private process
usage rose from 12,070,912 / 111,927,296 before indexing to
21,573,632 / 207,855,616 bytes after it. These figures cover the whole process. Runtime, output and warmup vectors also count.

Refresh copied the same catalogue plus one insertion, validated and sorted it,
then rebuilt all postings while the old snapshot and index remained pinned.
At 100K / 1M this cost 39.981 / 825.435 ms for catalogue rebuild plus
226.937 / 2887.760 ms for indexing, totaling 266.917 / 3713.200 ms before a
replacement could be published. Pinned old/new private usage reached
42,958,848 / 415,236,096 bytes and cumulative peak working set
82,227,200 / 779,313,152 bytes. Index maintenance dominates these updates.
The benchmark covers in-memory publication readiness, not NTFS I/O or lock time.
The prototype rebuilds every list on each refresh.

How many searches pay for the extra build time? For each term, subtract
the slowest indexed scan from the fastest scalar scan. Divide the index
build time by that saving and round up. At 100K / 1M the estimate is
97 / 23 rare queries or 69 / 21 absent queries.

Every refresh starts that count over. Repeated searches don't reduce memory
use or get the first page of a dense query to the reader any sooner. The
best case for the index is a stable catalogue with many selective searches.

Run these commands from the source tree in a Visual Studio 2022 developer shell.

[Trigram summary script](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/summarize_trigram.py)

```powershell
cmake --preset release
cmake --build --preset release --target trigram_bench trigram_diff
ctest --preset release --output-on-failure --no-tests=error -R trigram_diff
./out/build/release/Release/trigram_bench.exe 100000 30 docs/measurements/trigram-100k.csv
./out/build/release/Release/trigram_bench.exe 1000000 30 docs/measurements/trigram-1m.csv
python docs/measurements/summarize_trigram.py > docs/measurements/trigram-summary.csv
```

The benchmark prints the build and refresh figures used in the cost table. `trigram_diff` covers repeated grams, forward and reverse out-of-order
grams (`abcXbcd`, `bcdXabc` versus `abcd`), surrogate windows, Unicode,
short/insensitive fallback and replacement snapshots. `trigram_fallback` checks
production C ABI pages against the independent oracle with the index disabled,
including pathological names, unsupported modes for the accelerator, and refresh.

## Paired performance baseline

The hierarchical workload has 100,000, 1 million and 10 million entry scales.
Each seed produces the same topology, UTF-16 names and identities. Groups have
a 16-level branch and uneven fanout. They include long paths, repeated basenames
and hard-link aliases. The edit fixture moves and renames one alias per selected
group and preserves its file identity. The optional native fixture reports
aggregate path and identity parity for a separate disposable NTFS tree.

Run the workload checks and reproduce the Windows x64 Release baseline from
the repository root. [Paired measurement runner](https://github.com/LuganoPlanB/libffssw/blob/main/bench/compare.py)

```powershell
cmake --preset release
cmake --build --preset release --target ffssw_measure bench_fixture
ctest --preset release --output-on-failure --no-tests=error -R '^(bench_fixture|bench_compare)$'
$release = './out/build/release/Release'
foreach ($entries in 100000, 1000000, 10000000) {
    & "$release/bench_fixture.exe" $entries
}
$binary = "$release/ffssw_measure.exe"
$revision = git rev-parse HEAD
python bench/compare.py --baseline $binary --candidate $binary `
    --baseline-revision $revision --candidate-revision $revision `
    --build-flags '/D NDEBUG /GL /MD /O2 /Ob2 /std:c++latest /LTCG:incremental /OPT:ICF /OPT:REF' `
    --entries 100000 --seed 42 --blocks 5 --samples-per-block 20 --controls `
    --output out/paired-summary.json --raw out/paired-samples.json
```

The archived run used the same optimized engine in both arms. It records five
blocks in baseline–candidate–baseline order, seven query classes, 100 warm
queries per class per arm and five process-first queries per class per arm.
The summary identifies the Windows host, MSVC configuration, executable digests,
sample counts and ordered result digests. The measured slowdown and wrong-ID
controls are retained with their rejection decisions. [Windows x64 summary](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/paired-windows-x64.json)

Each class starts in a fresh process. Process-first timings start with the first
query against the newly built snapshot. Warm timings use fresh queries against
that same snapshot. First-page time includes query creation and the first call
for up to 50 IDs. Traversal time includes paging to exhaustion. The summary
pools query samples within each role for its p50 and p95 distributions.

Build time includes fixture generation and catalogue construction. Logical bytes
include entry records, name units and ordered IDs. Ingestion peak private bytes
are the process commit high-water mark at build completion. Total peak includes
the subsequent benchmark work and steady working set is sampled after the warm
queries. [Windows process memory counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex)

The absent class times a synthetic file creation through journal replay,
publication and lookup. It also times checkpoint read, validation and restore
against the synthetic journal, on the first read and on a second read. Windows
file cache state is uncontrolled. The checkpoint codec's memory limit can make
restore unavailable at the larger scales. The runner records that reason and
continues the other measurements. Cancellation measures a cancellation request
through observation by a ready reader. The reader enters the query after the
request is set.

To compare an experiment, pass two Release executables built on the same host
with matching compiler settings. Supply `--primary` with a metric key from the
summary, such as `common/warm/first50_p95_ms`. The comparison uses the midpoint
of each block's two baseline readings. It reports the median candidate change
from those midpoints. Repeat noise is the 95th percentile of the absolute
baseline differences divided by their midpoints. An optimization passes when
its primary metric improves by more than that metric's repeat noise and each
key metric stays within the larger of 5% or its repeat noise. Any result drift
rejects the experiment. Keep the summary and raw samples for either outcome.

## Catalogue layout experiment

The experiment split each snapshot entry into a 16-byte aligned row for the
name offset, length, kind and parent, plus a separate identity table. The
identity table stores the full 64-bit low word when every searchable entry
shares the same scope and high word. Mixed catalogues keep the full identity
per entry. The synthetic root has its own identity, and parent IDs and
checked name offsets keep their existing ranges. The builder still creates
full entries and releases them after the split arrays are populated.

The measurements compare the retained layout and the split layout at 100,000,
1 million and 10 million synthetic entries. Both binaries include the same
measurement changes. Logical bytes count the snapshot object, live table
elements, arena units with the terminator and ordered IDs. Capacity bytes
count reserved table, arena and ordered-ID storage instead. The small-string
inline allowance is included in both counts. Private bytes report process
commit, including memory outside the snapshot.

The table shows role medians for the absent query class. The acceptance gate
uses paired changes across all seven classes.

| Entries | Logical bytes per entry | Reserved snapshot MiB | Ingestion peak private MiB | Steady private MiB |
| ---: | ---: | ---: | ---: | ---: |
| 100,000 | 75.53 → 59.53 | 9.15 → 6.44 | 13.73 → 13.52 | 10.78 → 8.03 |
| 1,000,000 | 75.53 → 59.53 | 86.76 → 69.65 | 113.40 → 113.99 | 91.77 → 74.62 |
| 10,000,000 | 75.53 → 59.53 | 1,004.29 → 593.17 | 1,290.27 → 1,290.86 | 1,045.43 → 634.71 |

The existing layout stays in production. For the case-insensitive query,
warm first-page latency exceeded the paired limit at 100,000 entries at p95
and at 10 million entries at p50. The 1 million-entry runs passed the gate.
The JSON summary records the query distributions, repeat noise, ordered
result digests and negative controls. The ZIP contains the two source patches.
[Windows x64 layout results](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/compact-layout-windows-x64.json)

Reproduce the two builds from the measured revision in separate worktrees.
The first patch adds accounting. The second includes that accounting and
implements the split. [Archived layout patches](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/compact-layout-prototype.zip)

```powershell
$revision = '012d1d9e50f5b1577ad4d1f2bf222a010bc41c43'
$measurements = Join-Path $PWD 'out/compact-layout-patches'
Expand-Archive docs/measurements/compact-layout-prototype.zip $measurements -Force
$flags = '/D NDEBUG /GL /MD /O2 /Ob2 /std:c++latest /LTCG:incremental /OPT:ICF /OPT:REF'
foreach ($variant in 'accounting', 'experiment') {
    $worktree = "out/compact-layout-$variant"
    git worktree add --detach $worktree $revision
    Push-Location $worktree
    git apply (Join-Path $measurements "compact-layout-$variant.patch")
    cmake --preset release
    cmake --build --preset release --target ffssw_measure
    Pop-Location
}
$baseline = 'out/compact-layout-accounting/out/build/release/Release/ffssw_measure.exe'
$candidate = 'out/compact-layout-experiment/out/build/release/Release/ffssw_measure.exe'
$runner = 'out/compact-layout-experiment/bench/compare.py'
foreach ($entries in 100000, 1000000, 10000000) {
    python $runner --baseline $baseline --candidate $candidate --build-flags $flags `
        --entries $entries --seed 42 --blocks 5 --samples-per-block 20 `
        --primary absent/logical_bytes_per_entry --output "out/layout-$entries.json" `
        --raw "out/layout-$entries-raw.json"
}
python $runner --baseline $baseline --candidate $baseline --build-flags $flags `
    --entries 256 --seed 42 --blocks 5 --samples-per-block 20 --controls `
    --output out/layout-controls.json --raw out/layout-controls-raw.json
```

## NTFS ingestion experiment

The experiment tested two changes together. It released inventory records and
source maps before snapshot validation and ordering, and reused a fixed
256-entry array for the directory page's borrowed name views. Each append kept
the existing checked ID and offset ranges. A scan that stops mid-page discards
its private builder. An exploratory run isolated early release from batching.

The synthetic source uses a real NTFS reconciliation call with generated
records and pages of up to 16,384 entries. Each scale ran in five
baseline–candidate–baseline blocks. The build timer begins after the input
records are prepared. Ingestion peak is the process commit high-water mark
through return from reconciliation. The steady measurements follow that return
and precede traversal to check the ordered result digest. The directory
sampling points help locate the peak within the scan. The table shows role
medians. The paired gate uses changes within each block.

| Entries | Peak private MiB | Steady private MiB | Build ms |
| ---: | ---: | ---: | ---: |
| 100,000 | 48.89 → 46.22 | 11.47 → 11.59 | 127.14 → 127.36 |
| 1,000,000 | 437.83 → 436.88 | 102.21 → 102.64 | 1,303.11 → 1,330.53 |
| 10,000,000 | 4,759.13 → 4,758.00 | 1,330.40 → 1,330.34 | 14,786.71 → 15,243.86 |

At 10 million entries the diagnostic counted 42 UTF-16 arena growth
operations. The arena held 249,992,668 units with capacity for 335,443,537.
Snapshot validation and the ordered-ID buffer used 10,000,001 and 40,000,000
bytes. The scan built an object map with 10,000,000 nodes, tracked 10,000,001
primary references and reused 256 batch slots. At 1 million entries, the
early-release-only comparison measured peak commit of 437.83 → 437.81 →
437.84 MiB.

The shared query benchmark also ran with a fresh process for each class and
arm, five A/B/A blocks, and 100 warm observations per class and arm. Its
direct-builder workload and journal lifecycle are separate from the adapter
ingestion fixture.

All ordered query results agreed across arms. At 1 million entries, the first
query for a repeated basename exceeded the latency limit both for the first 50
results and for the full traversal. The existing ingestion path stays in
production.

The JSON archive contains summaries and verification counts. The ZIP contains
the benchmark source, replay script and experiment patches.
[Windows x64 ingestion results](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/ingestion-peak-windows-x64.json) · [Archived ingestion experiment](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/ingestion-peak-prototype.zip)

```powershell
$revision = '012d1d9e50f5b1577ad4d1f2bf222a010bc41c43'
$archive = Join-Path $PWD 'out/ingestion-peak-archive'
Expand-Archive docs/measurements/ingestion-peak-prototype.zip $archive -Force
foreach ($variant in 'baseline', 'early', 'experiment') {
    $worktree = "out/ingestion-peak-$variant"
    git worktree add --detach $worktree $revision
    Push-Location $worktree
    git apply (Join-Path $archive 'benchmark-cmake.patch')
    Copy-Item (Join-Path $archive 'ingestion_peak.cpp') bench/ingestion_peak.cpp
    Copy-Item (Join-Path $archive 'ingestion_fixture.h') tests/support/ingestion_fixture.h
    if ($variant -ne 'baseline') {
        git apply (Join-Path $archive "$variant.patch")
    }
    cmake --preset release
    cmake --build --preset release --target ffssw_ingestion_measure ffssw_measure
    Pop-Location
}
$flags = '/D NDEBUG /GL /MD /O2 /Ob2 /std:c++latest /LTCG:incremental /OPT:ICF /OPT:REF'
$patchDigest = (Get-FileHash (Join-Path $archive 'experiment.patch')).Hash.ToLowerInvariant()
$release = 'out/build/release/Release'
$baseline = "out/ingestion-peak-baseline/$release"
$early = "out/ingestion-peak-early/$release"
$candidate = "out/ingestion-peak-experiment/$release"
python (Join-Path $archive 'run_ingestion.py') `
    --baseline "$baseline/ffssw_ingestion_measure.exe" `
    --early "$early/ffssw_ingestion_measure.exe" `
    --candidate "$candidate/ffssw_ingestion_measure.exe" --output-dir out
foreach ($entries in 100000, 1000000, 10000000) {
    python bench/compare.py --baseline "$baseline/ffssw_measure.exe" `
        --candidate "$candidate/ffssw_measure.exe" --build-flags $flags `
        --baseline-revision $revision --candidate-revision "$revision+$patchDigest" `
        --entries $entries --seed 42 `
        --blocks 5 --samples-per-block 20 --output "out/ingestion-query-$entries.json" `
        --raw "out/ingestion-query-$entries-raw.json"
}
```

For the storage diagnostics, run the archived `profile_storage.py` from the
experiment worktree after collecting paired timings. Rebuild
`ffssw_ingestion_measure` and run it with each entry count to capture arena
growth, source map sizes, validation storage and the ordered-ID buffer.

## Path rendering and result buffers

`bench/compare.py --paths` measures a fresh query and its path copies together.
It renders each page into a reusable buffer before recording the first 50
results or full traversal. An untimed oracle reconstructs the complete path
from the snapshot's names and parents, then compares every UTF-16 unit and
the required size. Timed samples record a signature of the result IDs, path
lengths and boundary units.

The scratch trial stored up to 64 ancestor IDs in a local array and rewalked
the remaining ancestors on deeper paths. The counted fixture required 32
parent reads for an exact copy at a depth of 32. It also checked exact and
one-unit-short buffers, paths beyond the scratch boundary, and a shorter
path in a reused buffer.

The synthetic path comparisons used seed 42, five baseline–candidate–baseline
blocks and 100 warm observations per query class and arm. Neither scratch
trial cleared the latency gate. Both implementations are available in the
experiment archive.

| Workload | Warm common traversal p95 change | Baseline repeat noise |
| --- | ---: | ---: |
| 100,000 entries, first trial | +6.3% | 77.9% |
| 100,000 entries, revised trial | −4.7% | 56.4% |
| 1,000,000 entries, revised trial | −9.4% | 51.8% |

The example now retains its query page, UTF-16 path buffer and redirected
UTF-8 buffer. The allocation-control fixture returned 130 results with paths
that grow and then shrink across several pages. The original loop allocated
390 result buffers. The revised loop allocated four while growing the two
buffers.

A separate 1,600-file run compared the example processes over 100 warm
observations per arm. Full-output p50 improved by 11.0% against 7.2% repeat
noise. The first-50 and full-output p95 changes were 6.6% and 13.5% faster,
within the respective repeat noise of 13.0% and 14.8%. Every output byte
agreed across versions.

[Windows x64 path results](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/path-reuse-windows-x64.json) · [Path trial patches and raw samples](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/path-reuse-prototype.zip)

Extract the archive and follow `l10-path-replay.md` to build both variants and
replay the paired comparisons.

## Batched NTFS refresh and full rebuild

The synthetic NTFS fixture starts with 20,000 files across 160 directories.
It adds 1, 100 or 10,000 files across those directories before each measured
operation. The timer starts at `ffssw_refresh` or `ffssw_rebuild` and stops
when a fresh query returns the new marker. A reader pins the original
snapshot in every arm. A fresh NTFS scan supplies the complete path, identity
and kind digest for each edit size.

Each edit size ran in five rebuild–refresh–rebuild blocks with a fresh process
per arm and 100 warm observations per arm. The first observation follows
fixture setup and has its own measurement. Private commit is the process
high-water mark through the measured operations, including fixture setup. The
table gives paired role medians.

| Edits | Rebuild visibility p95 (ms) | Refresh visibility p95 (ms) | Rebuild peak private (MiB) | Refresh peak private (MiB) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 28.15 | 6.89 | 17.50 | 15.20 |
| 100 | 30.16 | 13.19 | 17.33 | 15.20 |
| 10,000 | 44.11 | 22.53 | 23.84 | 20.29 |

The current refresh path cleared the paired latency and peak-memory gates at
all three sizes. Within parent reconciliation, a separate diagnostic
attributed 27% to 41% of the time to catalogue reconstruction, including
traversal, lookups, allocation and copying. That puts an upper bound on the
share attributable to copying and leaves the block-sharing trial unwarranted.

The equivalence test compares full paths, object identities and kinds after
single edits, a burst, a new hard link, a subtree rename and journal
overflow. It confirms the rename uses a full scan, the overflow requires an
explicit rebuild, and four pinned generations keep their original contents.
Each superseded snapshot expires when its reader closes.

[Windows x64 refresh results](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/delta-refresh-windows-x64.json) · [Raw samples and phase instrumentation](https://github.com/LuganoPlanB/libffssw/blob/main/docs/measurements/delta-refresh-prototype.zip)

```powershell
cmake --preset release
cmake --build --preset release --target ffssw_delta_measure
python bench/compare_delta.py out/build/release/Release/ffssw_delta_measure.exe `
    --population 20000 --blocks 5 --samples-per-block 20 `
    --build-flags 'VS2022 x64 Release /O2 /GL /LTCG C++latest' `
    --output out/delta.json --raw out/delta-raw.json
```
