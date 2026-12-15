#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

set -euo pipefail

code=false
macos=false
web=false
webgpu=false

while IFS= read -r -d '' path; do
    case "$path" in
        *.md) continue ;;
        */metal/*|*/metal_*|cmake/metal.cmake|*macos*|*.mm) macos=true ;;
        */webgpu*) webgpu=true; web=true ;;
        cmake/web/*|*/web.*|*/web_*|*/package_web*|*/run_web_*|*/serve_web*) web=true ;;
    esac
    code=true
done

printf 'code=%s\nmacos=%s\nweb=%s\nwebgpu=%s\n' "$code" "$macos" "$web" "$webgpu"
