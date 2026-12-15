#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

set -euo pipefail

check_scope() {
    local expected=$1 actual
    shift
    actual=$(printf '%s\0' "$@" | bash scripts/ci_scope.sh | sed -n 's/=true$//p' | paste -sd ' ')
    if [[ "$actual" != "$expected" ]]; then
        printf 'For %s, expected [%s], got [%s]\n' "$*" "$expected" "$actual" >&2
        exit 1
    fi
}

check_scope '' README.md rendering_engine/gpu/CLAUDE.md
check_scope code README.md 'core/a new file.cpp'
check_scope code .github/workflows/checks.yml
check_scope 'code macos' rendering_engine/gpu/backend/metal/mtl_device.cpp
check_scope 'code web' cmake/web/shell.html
check_scope 'code web' scripts/run_web_game.mjs
check_scope 'code web webgpu' rendering_engine/gpu/backend/webgpu/wgpu_device.cpp
check_scope 'code macos web webgpu' cmake/webgpu.cmake cmake/metal.cmake
