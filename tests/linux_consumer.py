"""Exercise C and C++23 downstream clients against relocated SDKs."""
import argparse
import os
from pathlib import Path
import shutil
import sys
import tempfile

sys.dont_write_bytecode = True
from linux_package import run


def encoded(text):
    data = text.encode("utf-16-be", "surrogatepass")
    return data.hex()


def fixture(path, partial):
    path.mkdir()
    (path / "nested").mkdir()
    (path / "nested" / os.fsdecode(b"raw-\xff")).write_bytes(b"x")
    (path / "plain").write_bytes(b"x")
    (path / "denied").mkdir()
    (path / "denied/hidden").write_bytes(b"x")
    if partial:
        (path / "denied").chmod(0)
    paths = {"denied", "nested", "nested/raw-\udcff", "plain"}
    if not partial:
        paths.add("denied/hidden")
    return {encoded(p) for p in paths}


def verify(a, root, build, libdir, datadir, hide=False):
    original = root / "prefix"
    moved = root / "relocated sdk"
    run(a.cmake, "--install", build, "--prefix", original)
    original.rename(moved)
    library = moved / libdir / "libffssw.so.2"
    dynamic = run("readelf", "-d", library)
    sanitizers = [flag for name, flag in (("libasan", "address"), ("libubsan", "undefined"))
                  if name in dynamic]
    compiler_flags = []
    if shutil.which("ccache"):
        compiler_flags += ["-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache"]
    if sanitizers:
        flags = "-fsanitize=" + ",".join(sanitizers)
        compiler_flags += ["-DCMAKE_C_FLAGS=" + flags, "-DCMAKE_CXX_FLAGS=" + flags,
                           "-DCMAKE_EXE_LINKER_FLAGS=-no-pie"]
    env = {k: v for k, v in os.environ.items()
           if k not in ("LD_LIBRARY_PATH", "CMAKE_PREFIX_PATH", "libffssw_DIR",
                        "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "LIBRARY_PATH")}
    source = root / "downstream"
    source.mkdir()
    # Copy the installed C example and independent C++ fixture into fresh sources.
    shutil.copytree(moved / datadir / "libffssw/examples/linux", source / "c")
    shutil.copytree(Path(a.source) / "tests/linux_consumer", source / "cpp")
    hidden = root / "hidden-producer"
    if hide:
        Path(build).rename(hidden)
    try:
        for language, executable in (("c", "ffssw_linux_search"), ("cpp", "consumer_cpp23")):
            consumer_build = root / (language + "-build")
            run(a.cmake, "-S", source / language, "-B", consumer_build, "-G", "Ninja",
                "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
                "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF", "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF",
                "-Dlibffssw_DIR=" + str(moved / libdir / "cmake/libffssw"),
                *compiler_flags, env=env)
            run(a.cmake, "--build", consumer_build, "--verbose", env=env)
            commands = (consumer_build / "compile_commands.json").read_text()
            assert str(Path(a.source) / "include") not in commands
            assert str(build) not in commands
            client = consumer_build / executable
            assert str(library) in run("ldd", client, env=env)
            for partial in ([False, True] if os.geteuid() else [False]):
                tree = root / (language + ("-partial" if partial else "-complete"))
                expected = fixture(tree, partial)
                exercise(a, root, client, tree, expected, language, partial, env)
        print(f"Verified installed C/C++23 consumers, loaded {library}, partial={os.geteuid() != 0}")
    finally:
        if hide:
            hidden.rename(build)


def exercise(a, root, client, tree, expected, language, partial, env):
    try:
        if language == "c":
            result = run(client, tree, env=env)
            status = "FFSSW_PARTIAL skipped=1" if partial else "FFSSW_OK skipped=0"
            assert "open=" + status in result
            filtered = run(client, tree, "plain", env=env)
            assert {line[5:] for line in filtered.splitlines() if line.startswith("PATH ")} == {encoded("plain")}
        else:
            cache = root / ("private-cache-partial" if partial else "private-cache-complete")
            cache.mkdir(mode=0o700)
            result = run(client, tree, encoded(os.fsdecode(os.fsencode(cache / "checkpoint"))),
                         "partial" if partial else "complete", encoded(os.fsdecode(os.fsencode(tree))), env=env)
            expected.update((encoded("added"), encoded("after-restore")))
            assert "refresh checkpoint restore passed" in result
        actual = [line[5:] for line in result.splitlines() if line.startswith("PATH ")]
        assert len(actual) == len(set(actual)) and set(actual) == expected, (actual, expected)
    finally:
        (tree / "denied").chmod(0o700)


def main():
    parser = argparse.ArgumentParser()
    for name in ("cmake", "build", "source", "libdir", "datadir"):
        parser.add_argument("--" + name, required=True)
    a = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="linux-consumer-", dir=Path(a.build).parent) as temp:
        root = Path(temp)
        default = root / "default"
        default.mkdir(mode=0o700)
        verify(a, default, a.build, a.libdir, a.datadir)
        custom = root / "tests-off"
        custom.mkdir(mode=0o700)
        build = custom / "producer"
        cache_flags = (["-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache"]
                       if shutil.which("ccache") else [])
        run(a.cmake, "-S", a.source, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
            "-DBUILD_TESTING=OFF", "-DCMAKE_INSTALL_LIBDIR=lib/sdk runtime",
            "-DCMAKE_INSTALL_INCLUDEDIR=sdk/headers", "-DCMAKE_INSTALL_DATADIR=share/sdk data", *cache_flags)
        run(a.cmake, "--build", build, "--target", "ffssw", "--parallel", "2")
        verify(a, custom, build, "lib/sdk runtime", "share/sdk data", hide=True)


if __name__ == "__main__":
    main()
