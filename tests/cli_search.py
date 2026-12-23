"""Exercise the search CLI and compare default results with the public C API."""

import ctypes as c
from pathlib import Path
import subprocess
import sys
import tempfile


def bind(dll, name, args, result=c.c_int32):
    function = getattr(dll, name)
    function.argtypes = args
    function.restype = result
    return function


def api_paths(dll_path, folder, term):
    dll = c.CDLL(dll_path)
    pointer = c.c_void_p
    ref = c.POINTER(pointer)
    count = c.POINTER(c.c_size_t)
    ids = c.POINTER(c.c_uint32)
    text = c.POINTER(c.c_uint16)
    open_folder = bind(dll, 'ffssw_open_folder',
                       [c.c_wchar_p, c.c_size_t, pointer, pointer, ref, pointer])
    release_index = bind(dll, 'ffssw_index_release', [pointer], None)
    create = bind(dll, 'ffssw_query_create', [pointer, c.c_wchar_p, c.c_size_t, c.c_uint32, ref])
    release_query = bind(dll, 'ffssw_query_release', [pointer], None)
    advance = bind(dll, 'ffssw_query_next', [pointer, ids, c.c_size_t, count])
    copy_path = bind(dll, 'ffssw_path_copy', [pointer, c.c_uint32, text, c.c_size_t, count])

    index = pointer()
    root = str(folder)
    skipped = c.c_uint64()
    assert open_folder(root, len(root.encode('utf-16-le')) // 2, None, None,
                       c.byref(index), c.byref(skipped)) == 0
    try:
        query = pointer()
        assert create(index, term, len(term.encode('utf-16-le')) // 2, 0, c.byref(query)) == 0
        try:
            entries = (c.c_uint32 * 8)()
            buffer = (c.c_uint16 * 1024)()
            written = c.c_size_t()
            paths = []
            while True:
                assert advance(query, entries, len(entries), c.byref(written)) == 0
                if not written.value:
                    return paths
                for entry in entries[:written.value]:
                    assert copy_path(query, entry, buffer, len(buffer), c.byref(written)) == 0
                    paths.append(bytes(buffer)[:2 * (written.value - 1)].decode('utf-16-le'))
        finally:
            release_query(query)
    finally:
        release_index(index)


def check(exe, folder, args, code, paths=(), diagnostic=b''):
    result = subprocess.run([exe, *args], cwd=folder, capture_output=True, timeout=10)
    expected = ''.join(path + '\n' for path in paths).encode('utf-8')
    assert result.returncode == code, (args, code, result)
    assert result.stdout == expected, (args, expected, result.stdout)
    if diagnostic:
        assert diagnostic in result.stderr, result.stderr
    else:
        assert not result.stderr, result.stderr


def main(exe, dll, parent):
    with tempfile.TemporaryDirectory(prefix='ffssw cli ', dir=parent) as temp:
        folder = Path(temp)
        sub = folder / 'sub dir'
        sub.mkdir()
        cat = 'A [match] caf\u00e9 \U0001f408.txt'
        note = 'B [match].MD'
        other = 'C [match].txt'
        for path in (sub / cat, folder / note, folder / other):
            path.touch()
        (folder / 'D [match].txt').mkdir()

        expected = ['sub dir\\' + cat, note, other, 'D [match].txt']
        assert api_paths(dll, folder, '[match]') == expected
        check(exe, folder, ['[match]'], 0, expected)
        check(exe, folder, ['--folder', str(folder), '--files', '--extension', 'txt',
                            '--limit', '1', '[match]'], 0, expected[:1])
        check(exe, folder, ['--folder', 'sub dir', '--files', '--ignore-case', '[MATCH]'], 0, [cat])
        check(exe, folder, ['--dirs', '--extension', 'txt', '[match]'], 0, expected[-1:])
        check(exe, folder, ['--path', 'sub dir\\A'], 0, expected[:1])
        check(exe, folder, ['', '--files'], 0, expected[:3])
        check(exe, folder, ['--', '-missing'], 1)
        for invalid in ([], ['--nonesuch', 'x'], ['--limit', '0', 'x'],
                        ['--limit', '18446744073709551616', 'x'], ['--extension', '.txt', 'x'],
                        ['--dirs', '--files', 'x'], ['--ntfs', 'AB', 'x'],
                        ['--folder', '.', '--ntfs', 'C:', 'x']):
            check(exe, folder, invalid, 2, diagnostic=b'Usage:')
        for inaccessible in ('does not exist', other):
            check(exe, folder, ['--folder', inaccessible, 'x'], 3, diagnostic=b'Could not open folder')


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run cli_search with Python assertions enabled.')
    main(*sys.argv[1:])
