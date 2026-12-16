#!/usr/bin/env bash
# Shared by the native and simulator pipelines. Use CMake's Qt 6 discovery.
set -euo pipefail
editor="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build="$1"
options=(-DTIZI_BUILD_TESTS=ON)
if [[ -n "${QT_ROOT:-}" ]]; then
    options+=("-DCMAKE_PREFIX_PATH=$QT_ROOT")
elif [[ -f "$editor/build/CMakeCache.txt" ]]; then
    qt_dir="$(sed -n 's/^Qt6_DIR:PATH=//p' "$editor/build/CMakeCache.txt")"
    if [[ -f "$qt_dir/Qt6Config.cmake" ]]; then
        options+=("-DQt6_DIR=$qt_dir")
    fi
fi
cmake -S "$editor" -B "$build" "${options[@]}"
cmake --build "$build" --target TiZiStgen --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-4}"
