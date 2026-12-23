"""Compare a candidate DLL and header with a locally acquired stable SDK."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile


class ComparisonError(Exception):
    pass


def reference_archive(directory, arch):
    receipt = directory / f"{arch}.json"
    if not receipt.is_file():
        raise ComparisonError(
            f"Missing stable SDK receipt: {receipt}. Acquire it with "
            f'python tests/abi/acquire_stable.py --arch {arch} --directory "{directory}"'
        )
    metadata = json.loads(receipt.read_text(encoding="utf-8"))
    if not isinstance(metadata, dict):
        raise ComparisonError(f"Invalid stable SDK receipt: {receipt}")
    tag, digest = metadata.get("tag", ""), metadata.get("sha256", "")
    if (not isinstance(tag, str) or not re.fullmatch(r"v\d+\.\d+\.\d+", tag)
            or not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest)):
        raise ComparisonError(f"Invalid stable SDK receipt: {receipt}")
    archive = directory / f"libffssw-{tag[1:]}-windows-{arch}.zip"
    if not archive.is_file():
        raise ComparisonError(f"Missing stable SDK archive: {archive}")
    if hashlib.sha256(archive.read_bytes()).hexdigest() != digest:
        raise ComparisonError(f"Checksum mismatch for stable SDK archive: {archive}")
    return tag, archive


def run(*command):
    result = subprocess.run(command, capture_output=True, text=True, errors="replace")
    if result.returncode:
        raise ComparisonError(
            f"{subprocess.list2cmdline(command)} exited {result.returncode}\n"
            f"{result.stdout}{result.stderr}"
        )
    return result.stdout


def exports(dumpbin, dll):
    output = run(dumpbin, "/exports", dll)
    names = set(re.findall(r"^\s*\d+ +[0-9A-Fa-f]+ +[0-9A-Fa-f]+ +(\w+)\b", output, re.MULTILINE))
    if not names:
        raise ComparisonError(f"No named exports found in {dll}")
    return names


def layout_checks(header):
    source = re.sub(r"/\*.*?\*/|//[^\n]*", " ", header, flags=re.DOTALL)
    records = list(re.finditer(r"\btypedef\s+(?:struct|union)\s*(?:\w+\s*)?\{", source))
    if not records:
        raise ComparisonError("Stable header declares no concrete ABI records")
    checks = {}
    for record in records:
        body = re.match(r"([^{}]*)\}\s*(\w+)\s*;", source[record.end():], re.DOTALL)
        if not body:
            raise ComparisonError("Unsupported ABI record declaration in stable header")
        kind = body[2]
        checks[f"{kind}.size"] = f"sizeof({kind})"
        checks[f"{kind}.alignment"] = f"_Alignof({kind})"
        for field in filter(str.strip, body[1].split(";")):
            member = re.search(r"\b(\w+)\s*(?:\[[^\]]+\]\s*)*$", field)
            if not member or any(mark in field for mark in ("#", ":", ",", "(")):
                raise ComparisonError(f"Unsupported field in stable ABI record {kind}: {field.strip()}")
            name = member[1]
            checks[f"{kind}.{name}.offset"] = f"offsetof({kind}, {name})"
            checks[f"{kind}.{name}.size"] = f"sizeof((({kind} *)0)->{name})"
    return checks


def write_probe(path, checks):
    with path.open("w", encoding="utf-8") as source:
        source.write("#include <stddef.h>\n#include <stdio.h>\n#include <libffssw.h>\nint main(void) {\n")
        for label, expression in checks.items():
            source.write(f'    printf("{label}=%zu\\n", {expression});\n')
        source.write('    printf("abi.version=%u\\n", (unsigned)FFSSW_ABI_VERSION);\n')
        source.write("    return 0;\n}\n")


def compare(reference_exports, actual_exports, documented_exports, reference_layout, actual_layout):
    missing = reference_exports - actual_exports
    if missing:
        raise ComparisonError(f"Missing stable ABI exports: {', '.join(sorted(missing))}")
    additions = actual_exports - reference_exports
    undocumented = additions - documented_exports
    if undocumented:
        raise ComparisonError(f"Undocumented ABI exports: {', '.join(sorted(undocumented))}")
    reference_version = reference_layout.get("abi.version")
    candidate_version = actual_layout.get("abi.version")
    if reference_version != candidate_version and (reference_version, candidate_version) != ("1", "2"):
        raise ComparisonError("Unexpected ABI version transition")
    for field, expected in reference_layout.items():
        if field == "abi.version":
            continue
        actual = actual_layout.get(field)
        if actual != expected:
            raise ComparisonError(f"ABI layout changed: {field} was {expected}, now {actual}")
    return additions


def reject(control, expected, action):
    try:
        action()
    except ComparisonError as error:
        if str(error).startswith(expected):
            print(f"{control} rejected: {error}")
            return
        raise
    raise ComparisonError(f"{control} unexpectedly passed")


def check_upgrade(args):
    tag, archive = reference_archive(args.sdk_directory, args.arch)
    with TemporaryDirectory(prefix="libffssw-upgrade-", dir=args.test_root) as directory:
        work = Path(directory)
        with ZipFile(archive) as sdk:
            for entry in ("include/libffssw.h", "bin/ffssw.dll"):
                sdk.extract(entry, work / "reference")
        reference_include = work / "reference/include"
        original = (reference_include / "libffssw.h").read_text(encoding="utf-8")
        reference_names = exports(args.dumpbin, work / "reference/bin/ffssw.dll")
        candidate_names = exports(args.dumpbin, args.dll)
        documented = set(re.findall(r"^ffssw_\w+$", args.manifest.read_text(encoding="utf-8"), re.MULTILINE))
        checks = layout_checks(original)
        write_probe(work / "layout.c", checks)

        # Both controls use the pinned ABI 1 fields present in every stable SDK.
        new_symbol = "ffssw_abi_test_added"
        extension = ("\ntypedef struct { int value; } abi_fixture_extension;\n"
                     f"FFSSW_API ffssw_status {new_symbol}(abi_fixture_extension *out);\n")
        generation = re.search(r"\btypedef\s+struct\s+ffssw_generation\s*\{[^{}]*\}", original)
        if not generation:
            raise ComparisonError("Stable header cannot locate the generation record")
        swapped = {"skipped": "generation", "generation": "skipped"}
        drift_record, count = re.subn(r"\buint64_t\s+(skipped|generation)\s*;",
                                      lambda field: f"uint64_t {swapped[field[1]]};", generation[0])
        if count != len(swapped):
            raise ComparisonError("Stable header cannot construct the layout-drift control")
        drift = original[:generation.start()] + drift_record + original[generation.end():]
        for variant, header in (("additive", original + extension), ("drift", drift)):
            include = work / variant
            include.mkdir()
            (include / "libffssw.h").write_text(header, encoding="utf-8")
        with (work / "additive.def").open("w", encoding="utf-8") as definitions:
            definitions.write("EXPORTS\n")
            for name in sorted(reference_names | {new_symbol}):
                definitions.write(f"    {name}=unexpected_call\n")

        project = Path(__file__).resolve().with_name("upgrade")
        platform = "ARM64" if args.arch == "arm64" else args.arch
        generator = ["-G", args.generator, "-A", platform]
        if args.generator_instance:
            generator += [f"-DCMAKE_GENERATOR_INSTANCE={args.generator_instance}"]
        if args.generator_toolset:
            generator += ["-T", args.generator_toolset]
        run(args.cmake, "-S", project, "-B", work, *generator,
            f"-Dreference_include={reference_include}", f"-Dcandidate_include={args.include}",
            f"-Dadditive_include={work / 'additive'}", f"-Ddrift_include={work / 'drift'}")
        run(args.cmake, "--build", work, "--config", args.config)

        def layout(name):
            output = run(work / args.config / f"probe_{name}.exe")
            return dict(line.split("=", 1) for line in output.splitlines())

        reference_layout = layout("reference")
        additions = compare(reference_names, candidate_names, documented, reference_layout, layout("candidate"))
        print(f"{tag}: {len(reference_names)} stable exports and {len(checks)} layout values preserved"
              f" ({len(additions)} documented additions)")
        added_names = exports(args.dumpbin, work / args.config / "additive.dll")
        accepted = compare(reference_names, added_names, {new_symbol}, reference_layout, layout("additive"))
        if accepted != {new_symbol}:
            raise ComparisonError("Additive control did not introduce the expected export")
        print("Documented export and independent record additions accepted")
        reject("Undocumented addition", "Undocumented ABI exports:",
               lambda: compare(reference_names, added_names, set(), reference_layout, reference_layout))
        reject("Changed struct offset", "ABI layout changed: ffssw_generation.skipped.offset",
               lambda: compare(reference_names, reference_names, set(), reference_layout, layout("drift")))
        unavailable = work / "unavailable"
        unavailable.mkdir()
        (unavailable / f"{args.arch}.json").write_bytes(
            (args.sdk_directory / f"{args.arch}.json").read_bytes()
        )
        reject("Unavailable reference SDK", "Missing stable SDK archive:",
               lambda: reference_archive(unavailable, args.arch))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("dll", "include", "manifest", "sdk-directory", "test-root"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    for name in ("dumpbin", "cmake", "generator", "config", "arch"):
        parser.add_argument(f"--{name}", required=True)
    parser.add_argument("--generator-instance")
    parser.add_argument("--generator-toolset")
    try:
        check_upgrade(parser.parse_args())
    except (ComparisonError, OSError, ValueError, KeyError) as error:
        sys.exit(str(error))
