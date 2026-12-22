# Disposable NTFS tests

`ntfs_records`, `ntfs_inventory`, `ntfs_pipe_protocol` and
`ntfs_pipe_transport` run synthetic tests without privileged filesystem access.
The transport test uses a real local pipe, delayed reads, acknowledgements and
reconnects. Its default ACL grants the launching user only; the optional
`ntfs_pipe_transport --runner` additionally tests the local fixture account
when installed.

`ntfs_inventory_live` is separate and returns skip code 77 unless
`FFSSW_TEST_NTFS_DRIVE=D` explicitly designates the disposable NTFS target.
It creates a new child of `D:\libwinsearch-fixture`, tests seven paths including
two hard links, Unicode and nested directories, and removes only that child.
It compares path and full object identity sets. A passing fixture comparison
does not imply complete visibility of protected volume metadata; the output
reports those coverage issues separately. Never designate a system drive.

The test-only [ntfs_test_daemon](https://github.com/LuganoPlanB/libffssw/blob/main/tests/ntfs_test_daemon.cpp) is a standalone static CRT executable with
only Windows system DLL dependencies. A user may manually launch one copy in
an administrator shell when direct USN access is denied to the test process:

```powershell
mountvol D:\ /L
& .\ntfs_test_daemon.exe '\\?\Volume{EXPECTED-GUID}\' --allow-fixture-runner
```

The executable checks the supplied GUID against D:, opens that GUID once for
read access, checks NTFS and pins the handle. The optional switch resolves only
the local `COMPUTER\CodexSandboxOffline` user, discloses metadata sharing on the
console, and grants that account read/write pipe data, attributes and
synchronization rights (0x12019B). It cannot change the pipe ACL or create an
instance. The owner retains full pipe rights. Without the switch only the owner
can connect. No broad groups or arbitrary account options are accepted.

The first-instance pipe rejects remote clients, has a medium integrity label,
and uses fixed 32-byte versioned requests. Clients use identification-level
security quality of service so the broker cannot impersonate them. Allowed
operations are fixed NTFS volume data, existing journal state, MFT enumeration,
nonblocking journal reads with a checked journal ID and cursor, and shutdown.
The broker constructs every FSCTL input; clients cannot supply paths, raw
control codes, sizes, writes or commands. Responses are capped at 64 KiB.
Reads, writes and response acknowledgements have five-second deadlines.
Idle shutdown occurs after two hours; Ctrl+C also stops the process. It never
installs a service, executes client code or changes journal settings.

The broker exposes disposable D: metadata to its allowed users. Use it only
for this fixture, run its reviewed binary from a separate run directory, and
stop it after the authorized tests. Production code always uses direct I/O;
only the test executable injects the pipe adapter.

With the broker showing READY:

```powershell
$env:FFSSW_TEST_NTFS_DRIVE='D'
ctest --preset debug --output-on-failure --no-tests=error -V -R '^ntfs_inventory_live$'
```

The live check also verifies denial of an unknown protocol operation, a
nonblocking journal read and rejection of a wrong journal ID. To exercise the
production direct adapter in a separately authorized shell, run
`ntfs_inventory.exe --live-direct` with the same explicit environment variable.
No test executable is run elevated by this repository.

`journal_replay` and `journal_live` are deterministic injected tests. They cover
duplicate batches, split renames, links, reference reuse, scan-time changes,
parent moves, journal gaps, immutable publication, cancellation and shutdown
races. The 20k-entry fixture checks parent-local updates and no-op snapshot reuse.
`journal_replay_live` and `journal_live_ntfs` inject the same read-only pipe
adapter, create only new children of `D:/libwinsearch-fixture`, and compare
fixture paths and identities after changes. The publication test reports
change-to-visible latency in milliseconds (rename plus synchronous refresh;
there is no polling delay) and verifies rebuild parity. Coverage issues for
protected volume metadata remain separate from fixture parity and freshness.
