# Static Linux SDK

The archive contains ABI 2, both public headers, and one self-contained
`libffssw.a` per Dyne target. Regex support is enabled. Choose exactly one
library for the target of your application.

| Directory under lib | Compiler target | CPU baseline for libffssw |
| --- | --- | --- |
| x86_64 | x86_64-linux-musl | x86-64, generic tuning |
| arm_64 | aarch64-linux-musl | ARMv8-A |
| arm_hf | arm-linux-musleabihf | ARMv7-A, VFPv3-D16 hard float |
| riscv_64 | riscv64-linux-musl | RV64GC, LP64D |

Use the matching Dyne musl v4.0.0 C and C++ compilers. The library uses
`-O2`, position-independent code, and separate function and data sections.
It uses neither host-specific tuning nor LTO. The final executable also
inherits the CPU requirements of the runtime libraries you link.

From the extracted directory, set `CC` and `CXX` to the target compiler paths
and `TARGET` to one of the directory names above. Compile a C client and
link with the C++ driver to include the static C++ runtime.

```sh
sha256sum -c SHA256SUMS
"$CC" -std=c11 -O2 -DFFSSW_STATIC -Iinclude -c main.c -o main.o
"$CXX" -static -pthread -Wl,--gc-sections main.o "lib/$TARGET/libffssw.a" -o search
```

For C++ clients use `"$CXX" -std=c++23` to compile. Use the same target ABI
for the client and the library. Initialize the query options size with
`sizeof(ffssw_query_options)` (36 bytes on arm_hf, 48 on the other targets).
Live watches and cache access still use Linux kernel facilities including
`/proc/self/fd`. Static linking does not supply these facilities.
