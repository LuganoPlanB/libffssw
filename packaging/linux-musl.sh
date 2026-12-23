#!/usr/bin/env bash
# Run from the repository root with the four dyne/musl-action compiler pairs.
set -euo pipefail
export LC_ALL=C
umask 022
work=$(mktemp -d "${TMPDIR:-/tmp}/libffssw-musl.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
name=libffssw-linux-musl
sdk="$work/$name"
mkdir -p "$sdk/include" out
cp include/libffssw.{h,hpp} "$sdk/include/"
cp LICENSE NOTICE docs/abi-exports.txt docs/linux-musl.md "$sdk/"
grep '^ffssw_' docs/abi-exports.txt | sort > "$work/expected"
launcher=()
if command -v ccache >/dev/null; then
    launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

build_target() {
    local target=$1 triple=$2 flags=$3 emulator=$4 cc=$5 cxx=$6
    local build="$work/$target"
    if [[ $("$cc" -dumpmachine) != "$triple" || $("$cxx" -dumpmachine) != "$triple" ]]; then
        echo "Wrong compiler pair for $target" >&2
        exit 1
    fi
    cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR="${triple%%-*}" \
        -DCMAKE_C_COMPILER="$cc" -DCMAKE_CXX_COMPILER="$cxx" "${launcher[@]}" \
        -DCMAKE_CROSSCOMPILING_EMULATOR="$emulator" -DCMAKE_EXE_LINKER_FLAGS=-static \
        -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG $flags" \
        -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG -ffunction-sections -fdata-sections $flags -ffile-prefix-map=$PWD=." \
        -DFFSSW_LINUX_STATIC=ON -DFFSSW_ENABLE_REGEX=ON -DBUILD_TESTING=ON \
        -DCMAKE_INSTALL_LIBDIR="lib/$target"
    cmake --build "$build" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
    ctest --test-dir "$build" --no-tests=error --output-on-failure
    for client in linux_abi_c linux_volume_c; do
        readelf -lW "$build/$client" > "$build/$client.elf"
        if grep -Eq 'INTERP|DYNAMIC' "$build/$client.elf"; then
            echo "Unexpected dynamic linkage in $target/$client" >&2
            exit 1
        fi
    done
    cmake --install "$build" --prefix "$sdk"
    nm -g --defined-only "$sdk/lib/$target/libffssw.a" |
        awk '$3 ~ /^ffssw_/ {print $3}' | sort > "$build/exports"
    diff -u "$work/expected" "$build/exports"
}

build_target x86_64 x86_64-linux-musl '-march=x86-64 -mtune=generic' '' "$X86_CC" "$X86_CXX"
build_target arm_64 aarch64-linux-musl '-march=armv8-a' qemu-aarch64 "$ARM64_CC" "$ARM64_CXX"
build_target arm_hf arm-linux-musleabihf '-march=armv7-a -mfpu=vfpv3-d16 -mfloat-abi=hard' qemu-arm "$ARMHF_CC" "$ARMHF_CXX"
build_target riscv_64 riscv64-linux-musl '-march=rv64gc -mabi=lp64d' qemu-riscv64 "$RISCV_CC" "$RISCV_CXX"

(cd "$sdk" && sha256sum LICENSE NOTICE abi-exports.txt linux-musl.md include/* lib/*/*.a > SHA256SUMS)
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
    -C "$work" -cJf "$work/$name.tar.xz" "$name"
mv "$work/$name.tar.xz" "out/$name.tar.xz"
sha256sum "out/$name.tar.xz"
