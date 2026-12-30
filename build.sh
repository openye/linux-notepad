#!/usr/bin/env bash
set -e
cd "$(dirname "$0")"
export CMAKE_PREFIX_PATH="${CMAKE_PREFIX_PATH:-$HOME/Qt/5.15.2/gcc_64}"
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
echo "OK -> build/linux-notepad"
