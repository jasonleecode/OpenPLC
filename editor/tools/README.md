# Editor Toolchain

This directory stores tool binaries used by the TiZi editor build pipeline.

The checked-in tool inventory is recorded in:

```text
editor/tools/toolchain_manifest.json
```

Verify the manifest with:

```bash
editor/tests/verify_toolchain_manifest.sh
```

## matiec

Required layout:

```text
editor/tools/matiec_linux/
  iec2iec
  iec2c
  lib/

editor/tools/matiec_mac/
  iec2iec
  iec2c
  lib/
```

Current checked-in binaries:

- `matiec_linux`: Linux x86_64 ELF binaries.
- `matiec_mac`: macOS arm64 Mach-O binaries.

Verify the active toolchain with:

```bash
editor/tests/verify_matiec_tools.sh
```

Run the full editor build pipeline regression with:

```bash
editor/tests/verify_build_pipeline.sh
```

## WASI / WAMR

Install the SHA-256 verified WASI-SDK 30 native package (Linux/macOS, x86_64/arm64):

```bash
python3 editor/tools/install_wasi_sdk.py
# Offline archive, still checksum verified:
python3 editor/tools/install_wasi_sdk.py --archive /path/to/wasi-sdk-30.0-x86_64-linux.tar.gz
REQUIRE_XCODE_TOOLS=1 bash editor/tests/verify_xcode_pipeline.sh
```

Use Python 3.12+ (or a Python release supporting tarfile's `data` extraction filter). The SDK is installed under `editor/tools/wasm/wasi-sdk` and ignored by Git. Existing installations are not overwritten; set `WASI_SDK_DIR` to select a different SDK. `WAMR_LINUX_DIR` can select a compatible WAMR library and headers.

SmartSim selects the backend from the project mode: NCC compiles a native simulator; XCODE compiles a debug WASM module and loads it through the production WAMR engine. Set `WAMR_DIR` to a native installation containing `include/wasm_export.h` and `lib/libiwasm.a` (`WAMR_LINUX_DIR` is also accepted). The checked-in default is Linux x86_64; macOS needs a matching native library and has not been verified. Missing dependencies fail explicitly, without a native fallback.

The regression builds through the real editor entry point and tests the production engine in one instance, including I/O and failure recovery. It also exercises actual SmartSim downloads and debugging in both modes for ST, LD, FBD and SFC, including force/release, single-step, reset, trace and initialization/runtime failures. Missing dependencies exit 77 (CTest SKIP), or 1 with `REQUIRE_XCODE_TOOLS=1`; they never print PASS. Results and logs are retained in a unique `/tmp/tizi-xcode-*` directory. `TIZI_TEST_BIN` selects an already built `TiZiPersistenceTests`; otherwise CMake builds it with Qt discovery (`QT_ROOT` can override).

`editor/tools/wasm/wamrc/` contains macOS arm64 `wamrc` binaries. Keep this
directory for macOS usage; Linux should use native WAMR tools instead.

`editor/tools/wasm_linux/` contains Linux x86_64 WAMR `iwasm` runtime artifacts built from `wasm-micro-runtime` 2.4.3:

```bash
editor/tests/verify_wamr_linux.sh
```
