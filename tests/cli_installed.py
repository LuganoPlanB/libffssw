"""Build and run the CLI with an extracted SDK and a clean DLL search path."""

import argparse
import ctypes as c
from ctypes import wintypes as w
import msvcrt
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time


kernel = c.WinDLL('kernel32', use_last_error=True)
SEM_FAILCRITICALERRORS = 0x0001
SEM_NOGPFAULTERRORBOX = 0x0002
STATUS_DLL_NOT_FOUND = 0xC0000135
CTRL_C_EVENT = 0


def require(result):
    if not result:
        raise c.WinError(c.get_last_error())


def interrupt(exe, fixture):
    """Run only in the private console created by the parent test process."""
    peek = kernel.PeekNamedPipe
    peek.argtypes = [w.HANDLE, c.c_void_p, w.DWORD, c.POINTER(w.DWORD),
                     c.POINTER(w.DWORD), c.POINTER(w.DWORD)]
    get_processes = kernel.GetConsoleProcessList
    get_processes.argtypes = [c.POINTER(w.DWORD), w.DWORD]
    get_processes.restype = w.DWORD
    set_handler = kernel.SetConsoleCtrlHandler
    set_handler.argtypes = [c.c_void_p, w.BOOL]
    send_control = kernel.GenerateConsoleCtrlEvent
    send_control.argtypes = [w.DWORD, w.DWORD]

    # A host may have disabled Ctrl+C before starting this console.
    require(set_handler(None, False))
    with subprocess.Popen([exe, '--folder', fixture, 'needle'], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as search:
        try:
            # Set the ignore flag only after starting the search because children inherit it.
            require(set_handler(None, True))
            deadline = time.monotonic() + 10
            pipe = msvcrt.get_osfhandle(search.stdout.fileno())
            prefix = c.create_string_buffer(512)
            seen = w.DWORD()
            while time.monotonic() < deadline:
                require(peek(pipe, prefix, len(prefix), c.byref(seen), None, None))
                if b'\n' in prefix.raw[:seen.value]:
                    break
                time.sleep(0.01)
            else:
                raise AssertionError('CLI did not stream a complete row before Ctrl+C')
            # The pipe remains undrained. The fixture exceeds its capacity by a wide margin.
            time.sleep(0.1)
            assert search.poll() is None, 'CLI finished before the interrupt'
            members = (w.DWORD * 3)()
            count = get_processes(members, len(members))
            require(count)
            if count != 2 or set(members[:count]) != {os.getpid(), search.pid}:
                raise RuntimeError('Refusing to send Ctrl+C because other processes share the console')
            require(send_control(CTRL_C_EVENT, 0))
            try:
                code = search.wait(timeout=5)
            except subprocess.TimeoutExpired as error:
                raise AssertionError('CLI stayed blocked on stdout after isolated Ctrl+C') from error
            output, diagnostic = search.communicate(timeout=5)
            assert code == 130, (code, diagnostic)
            assert output.startswith(prefix.raw[:seen.value].splitlines(keepends=True)[0]), output[:512]
            assert output.count(b'\n') < 2048, 'CLI printed the entire query before cancellation'
            print('Isolated Ctrl+C stopped the CLI while stdout was undrained.')
        finally:
            if search.poll() is None:
                search.kill()
                search.communicate(timeout=5)


def build_and_test(args, work):
    stage = work / 'stage'
    sdk = work / 'sdk'
    source = work / 'source'
    build = work / 'build'
    runtime = work / 'runtime'
    runtime.mkdir()
    cmake = args.cmake

    def run(command, **kwargs):
        print(ascii(subprocess.list2cmdline(list(map(str, command)))), flush=True)
        return subprocess.run(command, cwd=runtime, check=True, timeout=60, **kwargs)

    run([cmake, '--install', args.build, '--config', args.config, '--prefix', stage])
    archive = shutil.make_archive(str(work / 'sdk'), 'zip', stage)
    shutil.rmtree(stage)
    shutil.unpack_archive(archive, sdk)
    shutil.copytree(args.source, source)

    generator = ['-G', args.generator, '-A', args.platform]
    if args.generator_instance:
        generator.append(f'-DCMAKE_GENERATOR_INSTANCE={args.generator_instance}')
    if args.generator_toolset:
        generator.extend(['-T', args.generator_toolset])
    package = sdk / 'lib' / 'cmake' / 'libffssw'
    assert (package / 'libffsswConfig.cmake').is_file(), 'Extracted SDK package config is missing'
    run([cmake, '-S', source, '-B', build, *generator, f'-Dlibffssw_DIR={package}'])
    run([cmake, '--build', build, '--config', args.config])
    exe = build / args.config / 'ffssw_search.exe'

    fixture = work / 'fixture directory'
    fixture.mkdir()
    filename = 'caf\u00e9 \U0001f408.txt'
    (fixture / filename).touch()
    command = [exe, '--folder', fixture, '\U0001f408']
    dll = sdk / 'bin' / 'ffssw.dll'
    windows = Path(os.environ['SystemRoot'])
    system_path = os.pathsep.join(map(str, (windows / 'System32', windows)))
    env = dict(os.environ, PATH=os.pathsep.join((str(dll.parent), system_path)))
    assert dll.is_file() and not (exe.parent / dll.name).exists(), 'Expected SDK DLL only in extracted bin'
    redirected = runtime / 'redirected.txt'
    with redirected.open('wb') as stdout:
        run(command, env=env, stdout=stdout)
    assert redirected.read_bytes() == (filename + '\n').encode('utf-8'), redirected.read_bytes()

    # The child inherits this error mode and reports loader failure without a desktop popup.
    held_dll = dll.with_suffix('.off')
    dll.rename(held_dll)
    old_mode = kernel.SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX)
    try:
        missing = subprocess.run(command, cwd=runtime, env=env, capture_output=True, timeout=10)
    finally:
        kernel.SetErrorMode(old_mode)
        held_dll.rename(dll)
    assert missing.returncode == STATUS_DLL_NOT_FOUND and not missing.stdout, missing
    print('Missing SDK DLL produced STATUS_DLL_NOT_FOUND.')

    large = work / 'large fixture'
    large.mkdir()
    for i in range(2048):
        (large / f'needle {i:04d} {"x" * 100}.txt').touch()
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = subprocess.SW_HIDE
    control = subprocess.run([sys.executable, Path(__file__).resolve(), '--interrupt', exe, large],
                             env=env, cwd=runtime, creationflags=subprocess.CREATE_NEW_CONSOLE,
                             startupinfo=startup, capture_output=True, timeout=30)
    assert control.returncode == 0, control.stderr.decode(errors='replace')
    print(control.stdout.decode(errors='replace').strip())


def main():
    if len(sys.argv) > 1 and sys.argv[1] == '--interrupt':
        interrupt(*sys.argv[2:])
        return
    parser = argparse.ArgumentParser()
    for arg in ('cmake', 'build', 'config', 'source', 'test-root', 'generator'):
        parser.add_argument('--' + arg, required=True)
    parser.add_argument('--platform', choices=['x64'], required=True)
    for arg in ('generator-instance', 'generator-toolset'):
        parser.add_argument('--' + arg)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='ffssw-cli-installed-', dir=args.test_root) as temp:
        build_and_test(args, Path(temp))


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run cli_installed with Python assertions enabled.')
    main()
