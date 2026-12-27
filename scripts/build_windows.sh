#!/usr/bin/env sh
# Build the Windows executables (CLI + GUI) and run the mock tests.
#
# Usage:
#   scripts/build_windows.sh            # build + test
#   scripts/build_windows.sh release    # build + test + stage release/windows-x64
#   scripts/build_windows.sh clean
#
# Compiler lookup order:
#   1. $W64DEVKIT_BIN (directory that contains gcc, e.g. .../w64devkit/bin)
#   2. ../.toolchain/w64devkit/bin next to the repository
#   3. gcc / x86_64-w64-mingw32-gcc already on PATH
#
# SPDX-License-Identifier: MIT
set -eu

here=$(cd "$(dirname "$0")/.." && pwd)
cd "$here"

find_bin() {
    if [ -n "${W64DEVKIT_BIN:-}" ] && [ -x "$W64DEVKIT_BIN/gcc" ]; then
        echo "$W64DEVKIT_BIN"
        return 0
    fi
    for cand in \
        "$here/../.toolchain/w64devkit/bin" \
        "$here/../w64devkit/bin" \
        "$HOME/w64devkit/bin" \
        "/c/w64devkit/bin"
    do
        if [ -x "$cand/gcc" ] && [ -x "$cand/make" ]; then
            echo "$cand"
            return 0
        fi
    done
    if command -v gcc >/dev/null 2>&1 && command -v make >/dev/null 2>&1; then
        dirname "$(command -v gcc)"
        return 0
    fi
    return 1
}

if ! bindir=$(find_bin); then
    echo "error: no MinGW-w64 gcc/make found." >&2
    echo "       Install w64devkit (or mingw-w64) and/or set W64DEVKIT_BIN." >&2
    exit 1
fi
export PATH="$bindir:$PATH"

echo "toolchain: $("$bindir/gcc" --version | head -n 1)"
exec make -f Makefile.win "$@"
