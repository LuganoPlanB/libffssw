"""Install, relocate and inspect the Linux SDK without build-tree consumers."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def run(*args, **kwargs):
    result = subprocess.run([str(x) for x in args], check=False,
                            text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, **kwargs)
    print(result.stdout, end="", flush=True)
    result.check_returncode()
    return result.stdout


def verify(a, root, build, version, libdir, includedir, datadir):
    prefix = root / "install"
    moved = root / "moved"
    run(a.cmake, "--install", build, "--prefix", prefix)
    prefix.rename(moved)
    manifest = moved / datadir / "libffssw/linux-installed-files.txt"
    expected = set(manifest.read_text().splitlines())
    actual = {str(p.relative_to(moved)) for p in moved.rglob("*") if not p.is_dir()}
    assert actual == expected, (actual - expected, expected - actual)
    fixed = {f"{libdir}/libffssw.so", f"{libdir}/libffssw.so.2",
             f"{libdir}/libffssw.so.{version}", f"{includedir}/libffssw.h",
             f"{includedir}/libffssw.hpp"}
    fixed.update(f"{datadir}/libffssw/{name}" for name in
                 ("LICENSE", "NOTICE", "abi-exports.txt", "linux-installed-files.txt"))
    fixed.update(f"{libdir}/cmake/libffssw/{name}.cmake" for name in
                 ("libffsswTargets", "libffsswConfig", "libffsswConfigVersion"))
    fixed.update(f"{datadir}/libffssw/examples/linux/{name}" for name in ("CMakeLists.txt", "search.c"))
    assert fixed.issubset(actual) and len(actual) == 15
    assert len(list((moved / libdir / "cmake/libffssw").glob("libffsswTargets-*.cmake"))) == 1
    library = moved / libdir / "libffssw.so.2"
    assert library.resolve() == moved / libdir / ("libffssw.so." + version)
    assert (moved / libdir / "libffssw.so").resolve() == library.resolve()
    dynamic = run("readelf", "-d", library)
    assert "Library soname: [libffssw.so.2]" in dynamic
    assert "RPATH" not in dynamic and "RUNPATH" not in dynamic
    sanitizers = [flag for name, flag in (("libasan", "address"), ("libubsan", "undefined"))
                  if name in dynamic]
    run("ldd", "-r", library)
    deps = run("ldd", library)
    assert "not found" not in deps
    exports = run("nm", "-D", "--defined-only", "--format=posix", library)
    symbols = {line.split()[0] for line in exports.splitlines()}
    abi = moved / datadir / "libffssw/abi-exports.txt"
    assert len(symbols) == 20
    assert symbols == {x for x in abi.read_text().splitlines() if x.startswith("ffssw_")}
    forbidden = [str(Path(a.source).resolve()).encode(), str(Path(build).resolve()).encode(),
                 str(prefix).encode()]
    for path in moved.rglob("*"):
        if path.is_file():
            data = path.read_bytes()
            tokens = forbidden[1:] if sanitizers and path.resolve() == library.resolve() else forbidden
            assert not any(token in data for token in tokens), path
    if sanitizers:
        print("Instrumented ELF may retain sanitizer source locations; build/config paths remain forbidden")
    # Strip only the installed image; maintain debugging in the producer.
    build_sections = run("readelf", "-S", Path(build) / ("libffssw.so." + version))
    cache = (Path(build) / "CMakeCache.txt").read_text()
    if "CMAKE_BUILD_TYPE:STRING=Debug\n" in cache:
        assert ".debug_info" in build_sections
    assert ".debug_info" not in run("readelf", "-S", library)
    consumer = root / "consumer"
    consumer.mkdir()
    (consumer / "main.c").write_text(
        '#include <libffssw.h>\nint main(void) { uint32_t v = 0; '
        'return ffssw_get_abi_version(&v) != FFSSW_OK || v != 2; }\n')
    (consumer / "CMakeLists.txt").write_text(
        'cmake_minimum_required(VERSION 3.25)\nproject(consumer C)\n'
        f'find_package(libffssw {version} EXACT CONFIG REQUIRED)\n'
        'get_property(imports DIRECTORY PROPERTY IMPORTED_TARGETS)\n'
        'if(NOT imports STREQUAL "libffssw::ffssw")\nmessage(FATAL_ERROR "Private exports: ${imports}")\nendif()\n'
        'add_executable(client main.c)\ntarget_link_libraries(client PRIVATE libffssw::ffssw)\n')
    clean_env = {k: v for k, v in os.environ.items()
                 if k not in ("LD_LIBRARY_PATH", "CMAKE_PREFIX_PATH", "libffssw_DIR")}
    run(a.cmake, "-S", consumer, "-B", root / "client-build", "-G", "Ninja",
        *(["-DCMAKE_C_COMPILER_LAUNCHER=ccache"] if shutil.which("ccache") else []),
        *(["-DCMAKE_C_FLAGS=-fsanitize=" + ",".join(sanitizers),
           "-DCMAKE_EXE_LINKER_FLAGS=-no-pie"] if sanitizers else []),
        "-DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF",
        "-DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF",
        "-Dlibffssw_DIR=" + str(moved / libdir / "cmake/libffssw"), env=clean_env)
    run(a.cmake, "--build", root / "client-build", env=clean_env)
    client = root / "client-build/client"
    run(client, env=clean_env)
    assert str(library) in run("ldd", client, env=clean_env)
    print(f"Verified relocated SDK: {version}, {len(actual)} files, 20 exports, {libdir}")


def main():
    parser = argparse.ArgumentParser()
    for name in ("cmake", "build", "source", "version", "libdir", "includedir", "datadir"):
        parser.add_argument("--" + name, required=True)
    a = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="linux-package-", dir=Path(a.build).parent) as temp:
        root = Path(temp)
        default = root / "default"
        default.mkdir()
        verify(a, default, a.build, a.version, a.libdir, a.includedir, a.datadir)
        custom = root / "custom"
        custom.mkdir()
        build = custom / "producer"
        run(a.cmake, "-S", a.source, "-B", build, "-G", "Ninja",
            "-DCMAKE_BUILD_TYPE=Debug", "-DBUILD_TESTING=OFF", "-DFFSSW_VERSION=7.8.9",
            *(["-DCMAKE_C_COMPILER_LAUNCHER=ccache", "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache"]
              if shutil.which("ccache") else []),
            "-DCMAKE_INSTALL_LIBDIR=lib/custom", "-DCMAKE_INSTALL_INCLUDEDIR=sdk/headers",
            "-DCMAKE_INSTALL_DATADIR=sdk/data")
        run(a.cmake, "--build", build, "--target", "ffssw", "--parallel", "2")
        verify(a, custom, build, "7.8.9", "lib/custom", "sdk/headers", "sdk/data")


if __name__ == "__main__":
    main()
