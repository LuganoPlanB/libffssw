# Test NTFS indexing

Most tests run without administrator rights. Start with a Debug build and run
the following commands from the repository root.

```powershell
ctest --preset debug --output-on-failure --no-tests=error -R 'ntfs_|journal_|cache_'
```

Four tests need a disposable NTFS volume. They return skip code 77 unless you
set `FFSSW_TEST_NTFS_DRIVE=D`. A skipped test tells you nothing about live
volume access.

## What you can test without a volume

- `ntfs_records`, `ntfs_inventory` and `ntfs_pipe_protocol` use synthetic data.
- `ntfs_pipe_transport` uses a local pipe to test delayed reads, acknowledgements
  and reconnects. By default only the user who starts the test can connect.
  Run `ntfs_pipe_transport --runner` to include the local fixture account if installed.
- `journal_replay` and `journal_live` simulate duplicate batches, split renames,
  hard links, reused references, changes during a scan, parent moves and gaps
  in journal history. They also test publication, cancellation and shutdown
  races. A 20,000-entry case checks that a change affects only the relevant
  parents and that a refresh with no changes reuses the snapshot.
- Run `ctest --preset debug --output-on-failure -R cache` to focus on checkpoints.
  With a Release build, `out/build/release/Release/cache_restore.exe --bench`
  compares reading and validating a checkpoint with building the million-entry
  seed-42 corpus. The numbers describe one process with an uncontrolled disk
  cache. They can't establish a general speedup.

## Run the four live tests

Use a disposable NTFS drive mounted at `D:` with an active USN journal and a
writable `D:\libwinsearch-fixture` directory. **Never use a system drive.**
The tests create their own subdirectories and remove only those they created.
The helper can see metadata across the volume, including names outside the
fixture directory.

Build the [test helper](https://github.com/LuganoPlanB/libffssw/blob/main/tests/ntfs_test_daemon.cpp)
and put the reviewed executable in a separate run directory. Open an
administrator shell there. Run `mountvol` first, check the volume identity,
then substitute the GUID it reports in the second command.

```powershell
mountvol D:\ /L
& .\ntfs_test_daemon.exe '\\?\Volume{EXPECTED-GUID}\'
```

By default only the owner can connect. If the tests run under the local
`COMPUTER\CodexSandboxOffline` account, add `--allow-fixture-runner` to the
second command. The helper announces that it will share metadata with that
account. It accepts no other account names or groups.

Wait for `READY`. In your ordinary Developer PowerShell, run the tests from
the repository root.

```powershell
$env:FFSSW_TEST_NTFS_DRIVE = 'D'
ctest --preset debug --output-on-failure --no-tests=error -V -R '^(ntfs_inventory_live|journal_replay_live|journal_live_ntfs|cache_restore_live)$'
Remove-Item Env:FFSSW_TEST_NTFS_DRIVE
```

The helper waits indefinitely between clients. Stop it with Ctrl+C when
you're done or send a shutdown request. Only the helper needs administrator
rights for these tests. The project never installs a service.

## Read the results

`ntfs_inventory_live` compares paths and full object identities for seven
paths, including two hard links, Unicode names and nested directories. It also
checks a nonblocking journal read and rejection of an unknown operation and
a mismatched journal ID.

`journal_replay_live` and `journal_live_ntfs` compare paths and identities after
changes. The publication test times a rename plus a synchronous refresh in
milliseconds, without polling, and compares the result with a rebuild.
`cache_restore_live` checks that restoring a checkpoint catches up with changes.

A test can find every fixture entry and still report gaps elsewhere on the
volume. Check the skipped count separately from journal freshness. To exercise
the production adapter directly, use a shell with volume access, set the same
drive variable and run `ntfs_inventory.exe --live-direct`.

## What the helper allows

The standalone helper links the C runtime statically and uses only Windows
system DLLs. It checks the GUID against D:, opens the volume once for reading,
checks that it uses NTFS and holds that handle for the session. Only tests use
the pipe adapter. The library accesses the volume directly.

The owner retains full pipe rights. The optional runner can read and write
pipe data and attributes and synchronize (mask `0x12019B`). It can't change
the ACL or create a pipe instance. The pipe requires the first instance,
rejects remote clients and uses a medium integrity label. Clients request
identification only, so the helper can't impersonate them.

Each versioned request occupies 32 bytes. Clients can request NTFS volume
information, journal state, MFT enumeration, nonblocking journal reads with
a checked cursor and journal ID, or shutdown. The helper constructs the
filesystem control requests itself. Clients can't supply paths, control codes,
sizes, writes or commands. The helper never changes journal settings.
Responses are limited to 64 KiB. Reads, writes and acknowledgements each
have a five-second deadline.
