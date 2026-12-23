"""Search a folder with the Windows x64 libffssw SDK."""

import argparse
import ctypes as c
from pathlib import Path
import sys


OK = 0
BUFFER_TOO_SMALL = 4
FILES_ONLY = 1
DIRECTORIES_ONLY = 2
LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR = 0x0100
LOAD_LIBRARY_SEARCH_SYSTEM32 = 0x0800
Utf16 = c.POINTER(c.c_uint16)
Handle = c.c_void_p
Size = c.c_size_t


class Term(c.Structure):
    _fields_ = [("text", Utf16), ("units", Size)]


class Options(c.Structure):
    _fields_ = [
        ("size", c.c_uint32), ("flags", c.c_uint32), ("mode", c.c_uint32),
        ("reserved", c.c_uint32), ("terms", c.POINTER(Term)),
        ("term_count", c.c_uint32), ("combination", c.c_uint32),
        ("extension", Utf16), ("extension_units", Size),
    ]


def load_sdk(sdk):
    if sys.platform != "win32" or c.sizeof(Handle) != 8 or c.sizeof(Options) != 48:
        raise RuntimeError("The example requires Windows x64 Python and SDK.")
    dll_path = sdk.resolve() / "bin" / "ffssw.dll"
    dll = c.CDLL(str(dll_path),
                 winmode=LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)

    def bind(name, result, *args):
        function = getattr(dll, name)
        function.argtypes = args
        function.restype = result

    bind("ffssw_status_string", c.c_char_p, c.c_int32)
    bind("ffssw_open_folder", c.c_int32, Utf16, Size, c.c_void_p, c.c_void_p,
         c.POINTER(Handle), c.POINTER(c.c_uint64))
    bind("ffssw_query_create_ex", c.c_int32, Handle, c.POINTER(Options), c.POINTER(Handle))
    bind("ffssw_query_next", c.c_int32, Handle, c.POINTER(c.c_uint32), Size, c.POINTER(Size))
    bind("ffssw_name_copy", c.c_int32, Handle, c.c_uint32, Utf16, Size, c.POINTER(Size))
    bind("ffssw_query_release", None, Handle)
    bind("ffssw_index_release", None, Handle)
    return dll


def utf16(text):
    encoded = text.encode("utf-16-le")
    return (c.c_uint16 * (len(encoded) // 2)).from_buffer_copy(encoded)


def require(dll, operation, status, expected=OK):
    if status != expected:
        name = dll.ffssw_status_string(status).decode("ascii")
        raise RuntimeError(f"{operation}: {name} ({status})")


def search(dll, root, needle, flags):
    index = Handle()
    query = Handle()
    try:
        skipped = c.c_uint64()
        require(dll, "open folder", dll.ffssw_open_folder(
            root, len(root), None, None, c.byref(index), c.byref(skipped)))
        term = Term(needle, len(needle))
        options = Options(size=c.sizeof(Options), flags=flags, terms=c.pointer(term), term_count=1)
        require(dll, "create query", dll.ffssw_query_create_ex(
            index, c.byref(options), c.byref(query)))
        ids = (c.c_uint32 * 64)()
        written = Size()
        needed = Size()
        while True:
            require(dll, "read query", dll.ffssw_query_next(query, ids, len(ids), c.byref(written)))
            if not written.value:
                return
            for entry_id in ids[:written.value]:
                require(dll, "measure basename", dll.ffssw_name_copy(
                    query, entry_id, None, 0, c.byref(needed)), BUFFER_TOO_SMALL)
                name = (c.c_uint16 * needed.value)()
                require(dll, "copy basename", dll.ffssw_name_copy(
                    query, entry_id, name, len(name), c.byref(needed)))
                text = bytes(name)[:(needed.value - 1) * 2].decode("utf-16-le")
                sys.stdout.buffer.write((text + "\n").encode("utf-8"))
    finally:
        dll.ffssw_query_release(query)
        dll.ffssw_index_release(index)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sdk", type=Path)
    parser.add_argument("folder", type=Path)
    parser.add_argument("term")
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--invalid-options", action="store_true")
    args = parser.parse_args()
    if args.repeat < 1:
        parser.error("--repeat must be positive")
    try:
        dll = load_sdk(args.sdk)
        root = utf16(str(args.folder.resolve()))
        needle = utf16(args.term)
        flags = FILES_ONLY | DIRECTORIES_ONLY if args.invalid_options else FILES_ONLY
        for _ in range(args.repeat):
            search(dll, root, needle, flags)
    except (OSError, RuntimeError, UnicodeError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
