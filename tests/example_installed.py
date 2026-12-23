"""Compare foreign-language examples against a C client of the extracted SDK."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def build_and_test(args, work):
    stage = work / "stage"
    sdk = work / "sdk"
    runtime = work / "runtime"
    runtime.mkdir()
    system = Path(os.environ["SystemRoot"])
    clean_env = dict(os.environ, PATH=os.pathsep.join(map(str, (system / "System32", system))))

    def run(command, **kwargs):
        argv = list(map(str, command))
        print(ascii(subprocess.list2cmdline(argv)), flush=True)
        return subprocess.run(argv, cwd=runtime, timeout=60, **kwargs)

    run([args.cmake, "--install", args.build, "--config", args.config, "--prefix", stage], check=True)
    archive = shutil.make_archive(str(work / "sdk"), "zip", stage)
    shutil.rmtree(stage)
    shutil.unpack_archive(archive, sdk)
    dll = sdk / "bin" / "ffssw.dll"
    if not dll.is_file():
        raise AssertionError("The extracted SDK is missing bin/ffssw.dll")
    fixture_source = work / "fixture-source"
    shutil.copytree(args.fixture, fixture_source)
    generator = ["-G", args.generator, "-A", "x64"]
    if args.generator_instance:
        generator.append(f"-DCMAKE_GENERATOR_INSTANCE={args.generator_instance}")
    if args.generator_toolset:
        generator.extend(["-T", args.generator_toolset])
    build = work / "fixture-build"
    package = sdk / "lib" / "cmake" / "libffssw"
    run([args.cmake, "-S", fixture_source, "-B", build, *generator,
         f"-Dlibffssw_DIR={package}"], check=True)
    run([args.cmake, "--build", build, "--config", args.config], check=True)

    reference = build / args.config / "example_fixture.exe"
    if (reference.parent / dll.name).exists():
        raise AssertionError("The C fixture must load the DLL from the extracted SDK")
    reference_env = dict(clean_env, PATH=str(dll.parent) + os.pathsep + clean_env["PATH"])
    example_source = runtime / Path(args.source).name
    if args.language == "rust":
        shutil.copyfile(args.source, example_source)
        exe = runtime / "search.exe"
        # A shell can already have an SDK LIB setting without the VC runtime libraries.
        vc_lib = Path(args.msvc_linker).parents[3] / "lib" / "x64"
        run([args.tool, "--edition", "2021", "--target", "x86_64-pc-windows-msvc",
             "-L", f"native={vc_lib}", "-L", f"native={sdk / 'lib'}", "-o", exe, example_source],
            check=True)
        example = [exe]
        example_env = reference_env
    elif args.language == "dotnet":
        shutil.copytree(args.source, example_source, ignore=shutil.ignore_patterns("bin", "obj"))
        output = work / "dotnet-build"
        example_env = dict(clean_env, DOTNET_CLI_HOME=str(work / "dotnet-home"),
                           DOTNET_CLI_TELEMETRY_OPTOUT="1", DOTNET_NOLOGO="1",
                           DOTNET_GENERATE_ASPNET_CERTIFICATE="false",
                           NUGET_PACKAGES=str(work / "nuget-packages"))
        run([args.tool, "build", example_source / "Search.csproj", "--configuration", args.config,
             "--output", output, "--disable-build-servers", "-p:NuGetAudit=false"],
            env=example_env, check=True)
        example = [args.tool, output / "Search.dll", sdk]
    else:
        shutil.copyfile(args.source, example_source)
        example = [sys.executable, "-I", example_source, sdk]
        example_env = clean_env

    root = work / "folder \U0001f408"
    nested = root / "nested"
    nested.mkdir(parents=True)
    filename = "caf\u00e9 \U0001f408.txt"
    (nested / filename).touch()
    (nested / "other \U0001f415.txt").touch()
    (root / "plain.txt").touch()
    (root / "directory \U0001f408").mkdir()
    row = (filename + "\n").encode("utf-8")
    invalid = b"create query: FFSSW_INVALID_ARGUMENT (1)"
    cases = [
        ("Unicode basename", "\U0001f408", [], (0, row, b"")),
        ("zero matches", "missing", [], (0, b"", b"")),
        ("invalid options", "\U0001f408", ["--invalid-options"], (1, b"", invalid)),
        ("repeated teardown", "\U0001f408", ["--repeat", "32"], (0, row * 32, b"")),
    ]
    for label, term, options, expected in cases:
        trailing = [root, term, *options]
        for client, command, env in (("C", [reference, sdk], reference_env),
                                     (args.language, example, example_env)):
            result = run([*command, *trailing], env=env, capture_output=True)
            observed = result.returncode, result.stdout, result.stderr.rstrip(b"\r\n")
            if observed != expected:
                raise AssertionError(f"{label} ({client}): expected {expected!r}, got {observed!r}")
        print(f"{label}: C and {args.language} matched", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("cmake", "build", "config", "source", "fixture", "test-root", "generator"):
        parser.add_argument("--" + name, required=True)
    for name in ("generator-instance", "generator-toolset"):
        parser.add_argument("--" + name)
    parser.add_argument("--language", choices=("python", "rust", "dotnet"), required=True)
    parser.add_argument("--tool")
    parser.add_argument("--msvc-linker")
    args = parser.parse_args()
    if args.language != "python" and (not args.tool or not Path(args.tool).is_file()):
        print(f"The {args.language} example requires its language toolchain.")
        return 77
    if args.language == "dotnet":
        sdks = subprocess.check_output([args.tool, "--list-sdks"], timeout=15)
        if not re.search(rb"^10\.\d+\.\d+ \[", sdks, re.MULTILINE):
            print("The C# example requires the .NET 10 SDK.")
            return 77
    with tempfile.TemporaryDirectory(prefix="ffssw-example-", dir=args.test_root) as temp:
        build_and_test(args, Path(temp))
    return 0


if __name__ == "__main__":
    sys.exit(main())
