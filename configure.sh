#!/usr/bin/env bash
# Creates the CMake build trees build/debug (Debug) and build/release (Release).
#
# Usage: ./configure.sh [cmake arguments...]
#   The arguments are passed to both configures, for example:
#     ./configure.sh -DPIXELKILN_TEST_WINDOW=ON
#     ./configure.sh --fresh    # discard the caches and configure from scratch
#
# New trees use Ninja when it is installed; set CMAKE_GENERATOR (or pass -G) to pick another generator. Running the
# script again reconfigures the existing trees and keeps their generator and cached options.
#
# Then build and test one of them:
#   cmake --build build/debug
#   ctest --test-dir build/debug --output-on-failure
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# CMake reads this only when it creates a tree (or with --fresh), so existing trees keep their generator.
if [[ -z "${CMAKE_GENERATOR:-}" ]] && command -v ninja >/dev/null 2>&1; then
    export CMAKE_GENERATOR=Ninja
fi

for config in Debug Release; do
    dir="$root/build/$(echo "$config" | tr '[:upper:]' '[:lower:]')"
    echo "==> $config: $dir"
    cmake -S "$root" -B "$dir" -DCMAKE_BUILD_TYPE="$config" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON "$@"
done
