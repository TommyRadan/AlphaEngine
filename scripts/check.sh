#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Runs the local Linux checks and prints a
# pass / fail summary: the SPDX lines, clang-format, the build (with
# compiler warnings as errors), clang-tidy, the unit tests when the tree
# has them, the cook of the minimal game fixture (frozen, from its meta
# files as they are), the double cook of it and of the cook_determinism
# fixture from copies at two paths, loose and archived, compared byte for
# byte (scripts/compare_cook.py), the rules of a
# plugin's manifest and the copies of the run-time files beside
# executables (tests/cmake/). The engine defines
# no game of its own: --samples builds and smoke-runs the sample games of
# an AlphaSamples checkout against this tree, as CI's samples jobs do.
#
# By default the SPDX, format and clang-tidy steps look only at the files
# that differ from the merge base with origin/main (committed, staged,
# unstaged and untracked); --all checks every file, as CI does. clang-tidy
# checks a changed header through the translation units in its directory.
#
# --samples <dir> runs, after the engine's own steps, the samples' check
# (<dir>/scripts/check.sh) with this tree as its engine (--engine): the
# build of the showcases' runner and its smoke runs on lavapipe with
# validation and with synchronization validation, and with --demos,
# --release and --capture every project, the cooked projects, the Release
# runs and the captures (see the samples' check.sh). An AlphaSamples
# checkout is `git clone https://github.com/TommyRadan/AlphaSamples`; its
# own submodule is not needed.
#
# --web builds the engine with Emscripten, threaded and single-threaded, in
# build-web-threaded/ and build-web-single-threaded/ beside the host tools'
# native build (build-web-host/), and runs what CI's web job runs: the unit
# tests under Node, the consumer games in headless Chromium on the null
# backend and on WebGPU (scripts/run_web_game.mjs), the web input game
# driven (tests/consumer/web_input/input.json), and the games packaged
# (alpha_package_game()) and run from their unpacked packages through
# scripts/serve_web.py. It needs an activated emsdk (EMSDK set, emcmake on
# PATH; CI pins the release) and Playwright with its Chromium.
#
# --game checks a game built on the engine instead (a game repository runs
# the script from its engine checkout): it smoke-runs the game's
# executable on the game's project, with validation and with
# synchronization validation, and holds the shader variants the runs
# compiled to the engine's manifest and the game's variants.json (see
# scripts/record_shader_variants.py); the engine's own steps are skipped.
#
# Usage: scripts/check.sh [options]
#   --all            check every file, not only the changed ones
#   --base <ref>     compare against <ref> instead of origin/main
#   --fix            reformat with clang-format instead of failing on a diff
#   --preset <name>  configure / build preset from CMakePresets.json (default: debug)
#   --samples <dir>  also build and smoke-run the AlphaSamples checkout <dir> against this tree
#   --frames <n>     smoke-run length in frames (default: 300, as in CI)
#   --demos          with --samples, also smoke-run every sample project, and the cooked ones
#   --release        with --samples, also build the samples in Release and smoke-run them without
#                    the validation layer, failing a run that loads the shader compiler
#   --capture <dir>  with --samples or --game, also write a reproducible capture into <dir>: a
#                    screenshot and the per-frame statistics of each project run, at a fixed
#                    1/60 s frame time; compare two with scripts/compare_capture.py dir <a> <b>
#   --web            also build the engine and the consumer games for the web, threaded and single-threaded,
#                    as CI's web job does: the unit tests under Node, each game 60 frames in headless
#                    Chromium, the web input game driven, and each game packaged and run from its package
#                    through scripts/serve_web.py (needs an activated emsdk and Playwright)
#   --game <dir>     check the game whose project.json is in <dir> instead of the engine: smoke-run
#                    --game-binary on it and check its shader variants, skipping every other step
#   --game-binary <file>  the game's built executable, which --game runs
#   --no-tidy        skip clang-tidy
#   --no-tests       skip the unit tests
#   --no-smoke       skip the smoke runs
#   --no-build       skip the build and every step that needs it
#   -h, --help       print this help
#
# Needs: cmake, ninja, gcc / clang 18, clang-format-18, clang-tidy-18
# (run-clang-tidy-18), python3, xvfb-run, the Vulkan loader, Mesa's
# lavapipe and the Khronos validation layer (see the README for the
# package names).

set -uo pipefail

# Paths on the command line are relative to where the script is run from.
invoked_from=$(pwd)
repo_root=$(git rev-parse --show-toplevel)
cd "$repo_root"

all=0
base=origin/main
fix=0
preset=debug
frames=300
demos=0
release=0
capture_dir=""
samples_dir=""
web=0
game_dir=""
game_binary=""
run_tidy=1
run_tests=1
run_smoke=1
run_build=1

while [ $# -gt 0 ]; do
    case "$1" in
        --all) all=1 ;;
        --base) base=$2; shift ;;
        --fix) fix=1 ;;
        --preset) preset=$2; shift ;;
        --frames) frames=$2; shift ;;
        --demos) demos=1 ;;
        --release) release=1 ;;
        --capture) capture_dir=$2; shift ;;
        --samples) samples_dir=$2; shift ;;
        --web) web=1 ;;
        --game) game_dir=$2; shift ;;
        --game-binary) game_binary=$2; shift ;;
        --no-tidy) run_tidy=0 ;;
        --no-tests) run_tests=0 ;;
        --no-smoke) run_smoke=0 ;;
        --no-build) run_build=0 ;;
        -h | --help) awk 'NR > 4 && /^#/ { sub(/^# ?/, ""); print; next } NR > 4 { exit }' "$0"; exit 0 ;;
        *) echo "check.sh: unknown option '$1' (see --help)" >&2; exit 2 ;;
    esac
    shift
done

# A game's check runs its smoke steps alone, on its own executable and project.
if [ -n "$game_dir" ]; then
    if [ -z "$game_binary" ] || [ ! -x "$game_binary" ] || [ ! -f "$game_dir/project.json" ]; then
        echo "check.sh: --game <dir> needs the directory of a project.json and --game-binary <executable>" >&2
        exit 2
    fi
    game_dir=$(cd "$game_dir" && pwd)
    game_binary=$(cd "$(dirname "$game_binary")" && pwd)/$(basename "$game_binary")
    run_build=0
    run_tidy=0
    run_tests=0
    release=0
    demos=0
    samples_dir=""
    web=0
fi
case $samples_dir in
    "" | /*) ;;
    *) samples_dir="$invoked_from/$samples_dir" ;;
esac
if [ -n "$samples_dir" ] && [ ! -x "$samples_dir/scripts/check.sh" ]; then
    echo "check.sh: --samples <dir> needs an AlphaSamples checkout, with its scripts/check.sh" >&2
    exit 2
fi
case $capture_dir in
    "" | /*) ;;
    *) capture_dir="$invoked_from/$capture_dir" ;;
esac

source_dirs=(core platform runtime assets rendering_engine app tests)
spdx_paths=(core platform runtime assets rendering_engine app tests shaders cmake scripts CMakeLists.txt .github/workflows)
log_dir="$repo_root/build-logs"
mkdir -p "$log_dir"

# A preset's build directory: "build" for debug, "build-<preset>" for the rest (see CMakePresets.json).
build_dir_for() { if [ "$1" = debug ]; then echo build; else echo "build-$1"; fi; }
build_dir=$(build_dir_for "$preset")

launcher_args=()
if command -v ccache > /dev/null; then
    launcher_args=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
fi

summary=()
failed=0
record() { # name status [detail]
    summary+=("$(printf '%-30s %-5s %s' "$1" "$2" "${3:-}")")
    if [ "$2" = FAIL ]; then failed=1; fi
}
section() { printf '\n==== %s ====\n' "$1"; }

# The files this run looks at, repository-relative.
changed_files() {
    if [ "$all" = 1 ]; then
        git ls-files
        return
    fi
    local merge_base
    if ! merge_base=$(git merge-base HEAD "$base" 2> /dev/null); then
        echo "check.sh: cannot find the merge base with '$base'; checking every file" >&2
        git ls-files
        return
    fi
    { git diff --name-only --diff-filter=ACMR "$merge_base"; git ls-files --others --exclude-standard; } | sort -u
}
files=()
[ -z "$game_dir" ] && mapfile -t files < <(changed_files | while read -r f; do [ -f "$f" ] && echo "$f"; done)

in_dirs() { # path dir...
    local path=$1; shift
    for dir in "$@"; do
        case "$path" in "$dir" | "$dir"/*) return 0 ;; esac
    done
    return 1
}

# ---- SPDX lines ---------------------------------------------------------
if [ -z "$game_dir" ]; then
section "SPDX licence lines"
spdx_failed=0
spdx_count=0
for f in "${files[@]}"; do
    in_dirs "$f" "${spdx_paths[@]}" || continue
    [[ "$f" =~ (\.(cpp|hpp|h|c|hlsl|hlsli|cmake|ps1|yml|sh|py)|CMakeLists\.txt)$ ]] || continue
    spdx_count=$((spdx_count + 1))
    line=1
    head -1 "$f" | grep -q '^#!' && line=2
    if ! sed -n "${line}p" "$f" | grep -q 'SPDX-License-Identifier: MIT'; then
        echo "missing SPDX line: $f"
        spdx_failed=1
    fi
done
if [ "$spdx_failed" = 1 ]; then record "SPDX lines" FAIL "$spdx_count files"; else record "SPDX lines" pass "$spdx_count files"; fi

# ---- clang-format -------------------------------------------------------
section "clang-format"
format_files=()
for f in "${files[@]}"; do
    in_dirs "$f" "${source_dirs[@]}" && [[ "$f" =~ \.(cpp|hpp)$ ]] && format_files+=("$f")
done
if [ ${#format_files[@]} -eq 0 ]; then
    record "clang-format" skip "no C++ files"
elif [ "$fix" = 1 ]; then
    clang-format-18 --style=file -i "${format_files[@]}" && record "clang-format" pass "fixed ${#format_files[@]} files" || record "clang-format" FAIL
elif clang-format-18 --style=file --dry-run -Werror "${format_files[@]}"; then
    record "clang-format" pass "${#format_files[@]} files"
else
    record "clang-format" FAIL "rerun with --fix"
fi
fi

# ---- build --------------------------------------------------------------
built=0
tests_built=0
if [ "$run_build" = 1 ]; then
    section "configure and build ($preset)"
    targets=(all alpha_cook alpha_shaderc)
    if cmake --preset "$preset" "${launcher_args[@]}" -DALPHAENGINE_WARNINGS_AS_ERRORS=ON > "$log_dir/configure-$preset.log" 2>&1; then
        # grep reads the whole list: with pipefail, an early exit (grep -q) would fail ninja on a closed pipe.
        if ninja -C "$build_dir" -t targets all 2> /dev/null | grep '^alpha_tests:' > /dev/null && [ "$run_tests" = 1 ]; then
            targets+=(alpha_tests)
            tests_built=1
        fi
        if cmake --build "$build_dir" --target "${targets[@]}" 2>&1 | tee "$log_dir/build-$preset.log" | grep -E 'error|warning:|FAILED' | head -40; [ "${PIPESTATUS[0]}" = 0 ]; then
            record "build ($preset)" pass "${targets[*]}"
            built=1
        else
            record "build ($preset)" FAIL "see build-logs/build-$preset.log"
        fi
    else
        tail -20 "$log_dir/configure-$preset.log"
        record "configure ($preset)" FAIL "see build-logs/configure-$preset.log"
    fi
elif [ -z "$game_dir" ]; then
    record "build" skip "--no-build"
fi

# ---- clang-tidy ---------------------------------------------------------
if [ "$run_tidy" = 1 ]; then
    section "clang-tidy"
    tidy_sources=()
    for f in "${files[@]}"; do
        in_dirs "$f" "${source_dirs[@]}" || continue
        case "$f" in
            *.cpp) tidy_sources+=("$repo_root/$f") ;;
            *.hpp | *.h)
                for cpp in "$(dirname "$f")"/*.cpp; do [ -f "$cpp" ] && tidy_sources+=("$repo_root/$cpp"); done ;;
        esac
    done
    if [ "$all" = 1 ]; then
        tidy_pattern="$repo_root/(runtime|core|platform|assets|rendering_engine|app|tests)/"
    elif [ ${#tidy_sources[@]} -gt 0 ]; then
        tidy_pattern=$(printf '%s\n' "${tidy_sources[@]}" | sort -u | sed 's/[.[\*^$()+?{|]/\\&/g' | paste -sd '|')
    else
        tidy_pattern=""
    fi
    if [ -z "$tidy_pattern" ]; then
        record "clang-tidy" skip "no C++ files"
    elif ! cmake --preset tidy > "$log_dir/configure-tidy.log" 2>&1; then
        record "clang-tidy" FAIL "configure failed: build-logs/configure-tidy.log"
    else
        run-clang-tidy-18 -p build-tidy -quiet "$tidy_pattern" > "$log_dir/tidy.log" 2>&1
        tidy_exit=$?
        warnings=$(grep -E "^$repo_root/(runtime|core|platform|assets|rendering_engine|app|tests)/.*(warning|error):" "$log_dir/tidy.log" | sort -u)
        if [ "$tidy_exit" != 0 ] || [ -n "$warnings" ]; then
            echo "$warnings" | head -40
            record "clang-tidy" FAIL "see build-logs/tidy.log"
        else
            record "clang-tidy" pass
        fi
    fi
elif [ -z "$game_dir" ]; then
    record "clang-tidy" skip "--no-tidy"
fi

# ---- unit tests ---------------------------------------------------------
# Only the unit tests this run built: Binaries/ can hold a test binary another branch or preset left behind.
if [ "$run_tests" = 1 ] && [ "$built" = 1 ] && [ "$tests_built" = 1 ]; then
    section "unit tests"
    if ./Binaries/alpha_tests > "$log_dir/tests.log" 2>&1; then
        record "unit tests" pass "$(tail -1 "$log_dir/tests.log")"
    else
        tail -30 "$log_dir/tests.log"
        record "unit tests" FAIL "see build-logs/tests.log"
    fi
fi

# ---- smoke runs ---------------------------------------------------------
# Every smoke run of a game records the shader variants it compiles here, which the check below holds to the
# manifests a Release build of the game precompiles: the engine's shaders/variants.json and the game's own.
shader_variants="$log_dir/shader-variants.jsonl"
rm -f "$shader_variants"
smoke() { # name log frames project-directory -- [extra env...]
    local name=$1 log=$2 run_frames=$3 project=$4
    shift 5
    if env VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation ALPHAENGINE_SHADER_VARIANTS_OUT="$shader_variants" "$@" \
        VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
        ALPHAENGINE_GRAPHICS_BACKEND=vulkan SDL_AUDIO_DRIVER=dummy \
        xvfb-run -a "$game_binary" --project "$project" --width 640 --height 360 --frames "$run_frames" \
        --fail-on-error > "$log" 2>&1; then
        record "$name" pass "$run_frames frames"
    else
        grep -E '\[ERR\]|\[FTL\]|Validation' "$log" | head -20
        record "$name" FAIL "see ${log#"$repo_root"/}"
    fi
}
if [ "$run_smoke" = 1 ] && [ -n "$game_dir" ]; then
    section "smoke runs ($(basename "$game_dir"))"
    smoke "smoke" "$log_dir/smoke-game.log" "$frames" "$game_dir" --
    smoke "smoke (sync validation)" "$log_dir/smoke-game-sync.log" "$frames" "$game_dir" -- \
        VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
    # A build that compiles no shader at run time records none.
    if [ ! -s "$shader_variants" ]; then
        record "shader variants" pass "the runs compiled no shader"
    elif python3 scripts/record_shader_variants.py --check --game "$game_dir" "$shader_variants" \
        > "$log_dir/shader-variants.log" 2>&1; then
        record "shader variants" pass "every variant the runs compiled is listed"
    else
        head -20 "$log_dir/shader-variants.log"
        record "shader variants" FAIL \
            "run scripts/record_shader_variants.py --game $game_dir ${shader_variants#"$repo_root"/}"
    fi
fi

# ---- capture ------------------------------------------------------------
if [ -n "$capture_dir" ] && [ -n "$game_dir" ]; then
    section "capture"
    mkdir -p "$capture_dir"
    name=$(basename "$game_dir")
    if VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json ALPHAENGINE_GRAPHICS_BACKEND=vulkan SDL_AUDIO_DRIVER=dummy \
        xvfb-run -a "$game_binary" --project "$game_dir" --width 640 --height 360 --frames "$frames" \
        --frame-time 0.0166667 --fail-on-error \
        --screenshot "$capture_dir/$name.png" --stats-out "$capture_dir/$name.jsonl" > "$log_dir/capture-$name.log" 2>&1; then
        record "capture $name" pass "${capture_dir%/}/$name.{png,jsonl}"
    else
        grep -E '\[ERR\]|\[FTL\]' "$log_dir/capture-$name.log" | head -10
        record "capture $name" FAIL "see build-logs/capture-$name.log"
    fi
fi

# ---- cooked minimal game ------------------------------------------------
# A game whose content is its startup scene and a script making a label that names no font (tests/fixtures/): its
# cooked build carries the engine's default font, which the label draws with, and nothing else of the engine's.
# It cooks frozen, from its meta files as they are, and a copy of it at another path cooks to the same bytes, loose
# and archived.
if [ "$built" = 1 ]; then
    section "cook the minimal game"
    minimal_dir="$repo_root/$build_dir/cooked-minimal-game"
    rm -rf "$minimal_dir"
    if ./Binaries/alpha_cook --frozen tests/fixtures/minimal_game "$minimal_dir" \
        > "$log_dir/cook-minimal-game.log" 2>&1; then
        engine_files=$(cd "$minimal_dir/content" && find engine -type f 2> /dev/null | sort | tr '\n' ' ')
        if [ "$engine_files" = "engine/fonts/DejaVuSans-ascii.ttf " ]; then
            record "cook minimal game" pass "engine content: $engine_files"
        else
            record "cook minimal game" FAIL "engine content in the output: '$engine_files'"
        fi
    else
        record "cook minimal game" FAIL "see ${log_dir#"$repo_root"/}/cook-minimal-game.log"
    fi

    # The minimal game and the fixture made to cover every kind of output the cook writes (tests/fixtures/), each
    # cooked frozen from two copies at different paths, loose and archived, one asset at a time and eight at once,
    # and compared byte for byte.
    section "cook twice"
    twice_dir="$repo_root/$build_dir/cook-twice"
    rm -rf "$twice_dir"
    : > "$log_dir/cook-twice.log"
    for fixture in minimal_game cook_determinism; do
        mkdir -p "$twice_dir/elsewhere"
        cp -R "tests/fixtures/$fixture" "$twice_dir/elsewhere/$fixture"
        twice_result=pass
        for archive in "" --archive; do
            kind=${archive:-loose}
            kind=${kind#--}
            if ! ./Binaries/alpha_cook --frozen --no-ddc --jobs 1 $archive "tests/fixtures/$fixture" \
                "$twice_dir/$fixture-$kind-a" >> "$log_dir/cook-twice.log" 2>&1 ||
                ! ./Binaries/alpha_cook --frozen --no-ddc --jobs 8 $archive "$twice_dir/elsewhere/$fixture" \
                    "$twice_dir/$fixture-$kind-b" >> "$log_dir/cook-twice.log" 2>&1; then
                twice_result="a cook failed"
            elif ! python3 scripts/compare_cook.py "$twice_dir/$fixture-$kind-a" "$twice_dir/$fixture-$kind-b" \
                >> "$log_dir/cook-twice.log" 2>&1; then
                twice_result="the cooks differ"
            fi
        done
        if [ "$twice_result" = pass ]; then
            record "cook $fixture twice" pass "loose and archived, byte for byte"
        else
            tail -20 "$log_dir/cook-twice.log"
            record "cook $fixture twice" FAIL "$twice_result: see ${log_dir#"$repo_root"/}/cook-twice.log"
        fi
    done
fi

# ---- plugin manifests ---------------------------------------------------
# The rules of a plugin's manifest and of the engine versions it supports (cmake/plugins.cmake), in CMake's script
# mode.
if [ -z "$game_dir" ]; then
    section "plugin manifests"
    manifest_dir="$repo_root/$build_dir/plugin-manifests"
    mkdir -p "$manifest_dir"
    if cmake -DWORK_DIR="$manifest_dir" -P tests/cmake/plugin_manifest_tests.cmake \
        > "$log_dir/plugin-manifests.log" 2>&1; then
        record "plugin manifests" pass
    else
        record "plugin manifests" FAIL "see ${log_dir#"$repo_root"/}/plugin-manifests.log"
    fi
fi

# ---- downloadable chunks ------------------------------------------------
# The packaging of a game's chunks that do not ship, each taken out of its install folder and zipped on its own
# (cmake/package_dlc.cmake), in CMake's script mode.
if [ -z "$game_dir" ]; then
    section "downloadable chunks"
    dlc_dir="$repo_root/$build_dir/package-dlc"
    mkdir -p "$dlc_dir"
    if cmake -DWORK_DIR="$dlc_dir" -P tests/cmake/package_dlc_tests.cmake > "$log_dir/package-dlc.log" 2>&1; then
        record "downloadable chunks" pass
    else
        record "downloadable chunks" FAIL "see ${log_dir#"$repo_root"/}/package-dlc.log"
    fi
fi

# ---- content patches ----------------------------------------------------
# The packaging of a game's content patches, taken out of its install folder and zipped on their own
# (cmake/package_patch.cmake), in CMake's script mode.
if [ -z "$game_dir" ]; then
    section "content patches"
    patch_dir="$repo_root/$build_dir/package-patch"
    mkdir -p "$patch_dir"
    if cmake -DWORK_DIR="$patch_dir" -P tests/cmake/package_patch_tests.cmake > "$log_dir/package-patch.log" 2>&1; then
        record "content patches" pass
    else
        record "content patches" FAIL "see ${log_dir#"$repo_root"/}/package-patch.log"
    fi
fi

# ---- web packages -------------------------------------------------------
# The finishing of a web game's install folder, its _headers and index.html and the check of what it holds
# (cmake/package_web.cmake), in CMake's script mode.
if [ -z "$game_dir" ]; then
    section "web packages"
    web_package_dir="$repo_root/$build_dir/package-web"
    mkdir -p "$web_package_dir"
    if cmake -DWORK_DIR="$web_package_dir" -P tests/cmake/package_web_tests.cmake > "$log_dir/package-web.log" 2>&1; then
        record "web packages" pass
    else
        record "web packages" FAIL "see ${log_dir#"$repo_root"/}/package-web.log"
    fi
fi

# ---- web package server -------------------------------------------------
# The server of a web game's package folder (scripts/serve_web.py): its headers, ranges and folder boundary.
if [ -z "$game_dir" ]; then
    section "web package server"
    if python3 tests/scripts/serve_web_tests.py > "$log_dir/serve-web.log" 2>&1; then
        record "web package server" pass
    else
        record "web package server" FAIL "see ${log_dir#"$repo_root"/}/serve-web.log"
    fi
fi

# ---- run-time files -----------------------------------------------------
# The copies of the run-time files beside executables (cmake/AlphaEngineGame.cmake), each reaching a directory several
# executables share through one build command: a project of stub executables configured and built with Ninja, from
# CMake's script mode.
if [ -z "$game_dir" ]; then
    section "run-time files"
    runtime_files_dir="$repo_root/$build_dir/runtime-files"
    mkdir -p "$runtime_files_dir"
    if cmake -DWORK_DIR="$runtime_files_dir" -P tests/cmake/runtime_files_tests.cmake \
        > "$log_dir/runtime-files.log" 2>&1; then
        record "run-time files" pass
    else
        record "run-time files" FAIL "see ${log_dir#"$repo_root"/}/runtime-files.log"
    fi
fi

# ---- web ----------------------------------------------------------------
# CI's web job, both legs: the host tools, then per leg the engine and its unit tests under Node, the consumer games
# in headless Chromium, the web input game driven, and the games run from their packages.
web_leg() { # threads(ON|OFF) leg-name host-tools-dir [single-threaded consumer build, which a threaded package carries]
    local threads=$1 leg=$2 host=$3 single=${4:-}
    local dir="$repo_root/build-web-$leg" log="$log_dir/web-$leg.log"
    local isolated=()
    [ "$threads" = ON ] && isolated=(--isolated)
    : > "$log"
    if ! { cmake --preset web -B "$dir" -DALPHAENGINE_WARNINGS_AS_ERRORS=ON -DALPHAENGINE_WEB_THREADS="$threads" \
            -DALPHAENGINE_HOST_TOOLS="$host" -DALPHAENGINE_BINARIES_DIR="$dir/bin" &&
            cmake --build "$dir" --target all alpha_tests; } >> "$log" 2>&1; then
        record "web $leg: build" FAIL "see ${log#"$repo_root"/}"
        return
    fi
    if node "$dir/bin/alpha_tests.js" >> "$log" 2>&1; then
        record "web $leg: unit tests" pass
    else
        record "web $leg: unit tests" FAIL "see ${log#"$repo_root"/}"
    fi
    if ! { emcmake cmake -S tests/consumer -B "$dir/consumer" -G Ninja -DCMAKE_BUILD_TYPE=Release \
            -DALPHAENGINE_WARNINGS_AS_ERRORS=ON -DALPHAENGINE_WEB_THREADS="$threads" -DALPHAENGINE_HOST_TOOLS="$host" \
            -DALPHAENGINE_WEB_SINGLE_THREADED_BUILD="$single" &&
            cmake --build "$dir/consumer"; } >> "$log" 2>&1; then
        record "web $leg: consumer games" FAIL "see ${log#"$repo_root"/}"
        return
    fi
    local runs=0 failures=0 page backend folder
    for page in lua_game/alpha_consumer_lua.html native_game/alpha_consumer_native.html \
                module_game/alpha_consumer_runner.html; do
        for backend in null webgpu; do
            runs=$((runs + 1))
            node scripts/run_web_game.mjs "$dir/consumer/bin/$page" "${isolated[@]}" -- --backend "$backend" \
                --frames 60 --fail-on-error >> "$log" 2>&1 || failures=$((failures + 1))
        done
    done
    runs=$((runs + 1))
    node scripts/run_web_game.mjs "$dir/consumer/bin/web_input/alpha_consumer_web_input.html" "${isolated[@]}" \
        --input tests/consumer/web_input/input.json -- --backend webgpu --fail-on-error >> "$log" 2>&1 ||
        failures=$((failures + 1))
    local unpacked="$dir/web-packages"
    rm -rf "$unpacked"
    mkdir -p "$unpacked"
    if cmake --build "$dir/consumer" --target package >> "$log" 2>&1; then
        local zip
        for zip in "$dir/consumer/packages/"*.zip; do
            unzip -q "$zip" -d "$unpacked/$(basename "$zip" .zip)" >> "$log" 2>&1 || failures=$((failures + 1))
        done
        while read -r folder; do
            if [ -n "$single" ]; then
                # The page loads the threaded build where the host isolates it, the single-threaded one where not.
                runs=$((runs + 2))
                node scripts/run_web_game.mjs "$folder" --expect-log "AlphaEngine: the threaded build" -- \
                    --backend webgpu --frames 60 --fail-on-error >> "$log" 2>&1 || failures=$((failures + 1))
                node scripts/run_web_game.mjs "$folder" --no-isolation --expect-log "AlphaEngine: the single-threaded build" \
                    -- --backend webgpu --frames 60 --fail-on-error >> "$log" 2>&1 || failures=$((failures + 1))
            else
                runs=$((runs + 1))
                node scripts/run_web_game.mjs "$folder" -- --backend webgpu --frames 60 --fail-on-error >> "$log" 2>&1 ||
                    failures=$((failures + 1))
            fi
        done < <(find "$unpacked" -name index.html -printf '%h\n' 2>/dev/null | sort)
    else
        failures=$((failures + 1))
    fi
    if [ "$failures" = 0 ]; then
        record "web $leg: runs" pass "$runs runs"
    else
        record "web $leg: runs" FAIL "$failures of $runs failed; see ${log#"$repo_root"/}"
    fi
}
if [ "$web" = 1 ]; then
    section "web"
    if [ -z "${EMSDK:-}" ] || ! command -v emcmake > /dev/null; then
        record "web" FAIL "--web needs an activated emsdk (EMSDK set, emcmake on PATH)"
    elif ! node -e "require('playwright')" > /dev/null 2>&1; then
        record "web" FAIL "--web needs Playwright (npm install playwright, npx playwright install chromium)"
    else
        web_host="$repo_root/build-web-host"
        if cmake -S . -B "$web_host" -G Ninja -DCMAKE_BUILD_TYPE=Release -DALPHAENGINE_BINARIES_DIR="$web_host/bin" \
                -DALPHAENGINE_BUILD_TESTS=OFF -DALPHAENGINE_LTO=OFF -DALPHAENGINE_WITH_TOOLS=OFF \
                -DALPHAENGINE_WITH_NETWORKING=OFF -DALPHAENGINE_WITH_WEBGPU=ON > "$log_dir/web-host.log" 2>&1 &&
            cmake --build "$web_host" --target alpha_cook alpha_shaderc >> "$log_dir/web-host.log" 2>&1; then
            record "web: host tools" pass
            # The single-threaded leg first: the threaded leg's packages carry its build of each game.
            web_leg OFF single-threaded "$web_host/bin"
            web_leg ON threaded "$web_host/bin" "$repo_root/build-web-single-threaded/consumer"
        else
            record "web: host tools" FAIL "see ${log_dir#"$repo_root"/}/web-host.log"
        fi
    fi
fi

# ---- samples ------------------------------------------------------------
# The samples' own check, against this tree: their build, smoke runs and shader variant check, and with --demos,
# --release and --capture the rest. Its SPDX, format and tidy steps look at the samples' own changed files.
if [ -n "$samples_dir" ]; then
    section "samples ($samples_dir)"
    samples_args=(--engine "$repo_root" --no-tidy --frames "$frames")
    [ "$demos" = 1 ] && samples_args+=(--demos)
    [ "$release" = 1 ] && samples_args+=(--release)
    [ -n "$capture_dir" ] && samples_args+=(--capture "$capture_dir")
    [ "$run_smoke" = 0 ] && samples_args+=(--no-smoke)
    [ "$run_build" = 0 ] && samples_args+=(--no-build)
    if (cd "$samples_dir" && ./scripts/check.sh "${samples_args[@]}") > "$log_dir/samples.log" 2>&1; then
        record "samples" pass "see ${log_dir#"$repo_root"/}/samples.log"
    else
        sed -n '/==== summary/,$p' "$log_dir/samples.log" | grep -E 'FAIL'
        record "samples" FAIL "see ${log_dir#"$repo_root"/}/samples.log and $samples_dir/build-logs/"
    fi
fi

# ---- summary ------------------------------------------------------------
section "summary"
printf '%s\n' "${summary[@]}"
if [ "$failed" = 1 ]; then
    echo "check.sh: FAILED"
    exit 1
fi
echo "check.sh: all checks passed"
