#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Runs, on Linux, the checks CI runs on a pull request and prints a
# pass / fail summary: the SPDX lines, clang-format, the build (with
# compiler warnings as errors), clang-tidy, the unit tests when
# the tree has them, and the headless smoke run on lavapipe with
# validation and with synchronization validation, and the standalone
# editor's smoke runs.
#
# By default the SPDX, format and clang-tidy steps look only at the files
# that differ from the merge base with origin/master (committed, staged,
# unstaged and untracked); --all checks every file, as CI does. clang-tidy
# checks a changed header through the translation units in its directory.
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
#   --base <ref>     compare against <ref> instead of origin/master
#   --fix            reformat with clang-format instead of failing on a diff
#   --preset <name>  configure / build preset from CMakePresets.json (default: debug)
#   --frames <n>     smoke-run length in frames (default: 300, as in CI)
#   --demos          also smoke-run every project under projects/ besides the default one,
#                    with validation and with synchronization validation, for 120 frames as in CI
#   --release        also build the release preset and smoke-run the default project (with --demos,
#                    every project) without the validation layer, failing a run that loads the
#                    shader compiler, as CI's release smoke job does; Binaries/ then holds the
#                    Release AlphaEngine
#   --capture <dir>  also write a reproducible capture into <dir>: a screenshot and the
#                    per-frame statistics of each project run (AlphaEngine.* for the default,
#                    <project>.* for the rest, <game>.* for --game), at a fixed 1/60 s frame time;
#                    compare two with scripts/compare_capture.py dir <a> <b>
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
# (run-clang-tidy-18), xvfb-run, the Vulkan loader, Mesa's lavapipe and the
# Khronos validation layer (see the README for the package names).

set -uo pipefail

repo_root=$(git rev-parse --show-toplevel)
cd "$repo_root"

all=0
base=origin/master
fix=0
preset=debug
frames=300
demos=0
demo_frames=120
release=0
capture_dir=""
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
fi

source_dirs=(core platform runtime assets rendering_engine editor app external tests)
spdx_paths=(core platform runtime assets rendering_engine editor app external tests shaders cmake scripts CMakeLists.txt .github/workflows)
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
    targets=(AlphaEngine AlphaEditor)
    [ "$demos" = 1 ] && targets+=(alpha_demos)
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
        tidy_pattern="$repo_root/(runtime|core|platform|assets|rendering_engine|editor|app|external|tests)/"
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
        warnings=$(grep -E "^$repo_root/(runtime|core|platform|assets|rendering_engine|editor|app|external|tests)/.*(warning|error):" "$log_dir/tidy.log" | sort -u)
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
# The projects --demos adds: every directory under projects/ but the default one, showcase, which the build writes
# beside the executable as the project.json AlphaEngine runs with no --project.
demo_projects=()
if [ "$demos" = 1 ]; then
    for dir in projects/*/; do
        name=$(basename "$dir")
        [ "$name" = showcase ] || [ ! -f "$dir/project.json" ] || demo_projects+=("$name")
    done
fi
# The executable a smoke run starts: AlphaEngine, AlphaEditor for the standalone editor's runs
# (smoke_binary=AlphaEditor smoke ...), both in Binaries/, or the game's for --game.
smoke_binary=AlphaEngine
[ -n "$game_dir" ] && smoke_binary=$game_binary
binary_path() { case $1 in /*) echo "$1" ;; *) echo "./Binaries/$1" ;; esac; }
# Every smoke run records the shader variants it compiles here, which the check below holds the manifests a Release
# build precompiles to: the engine's shaders/variants.json and the stock game's projects/showcase/variants.json.
shader_variants="$log_dir/shader-variants.jsonl"
rm -f "$shader_variants"
smoke() { # name log frames [project name, or an absolute project directory] -- [extra env...]
    local name=$1 log=$2 run_frames=$3 project_args=()
    shift 3
    if [ "${1:-}" != -- ]; then
        case $1 in
            /*) project_args=(--project "$1") ;;
            *) project_args=(--project "projects/$1") ;;
        esac
        shift
    fi
    shift
    if env VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation ALPHAENGINE_SHADER_VARIANTS_OUT="$shader_variants" "$@" \
        VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json \
        ALPHAENGINE_GRAPHICS_BACKEND=vulkan SDL_AUDIO_DRIVER=dummy \
        xvfb-run -a "$(binary_path "$smoke_binary")" "${project_args[@]}" --width 640 --height 360 --frames "$run_frames" \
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
elif [ "$run_smoke" = 1 ] && [ "$built" = 1 ]; then
    section "smoke runs"
    smoke "smoke" "$log_dir/smoke.log" "$frames" --
    smoke "smoke (sync validation)" "$log_dir/smoke-sync.log" "$frames" -- \
        VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
    smoke "smoke (async compute, sync)" "$log_dir/smoke-async.log" "$demo_frames" -- \
        VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT ALPHAENGINE_ASYNC_COMPUTE=on
    # The standalone editor on the default project, with validation and with synchronization validation.
    smoke_binary=AlphaEditor smoke "smoke editor" "$log_dir/smoke-editor.log" "$frames" --
    smoke_binary=AlphaEditor smoke "smoke editor (sync)" "$log_dir/smoke-editor-sync.log" "$demo_frames" -- \
        VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
    # Play mode: the editor presses Play, Pause, Step, Resume and Stop on fixed frames, twice over, on the default
    # project (played in place) and on crate (a scene file, played as a copy).
    smoke_binary=AlphaEditor smoke "smoke editor play" "$log_dir/smoke-editor-play.log" "$demo_frames" -- \
        ALPHAENGINE_EDITOR_PLAY_REHEARSAL=1
    smoke_binary=AlphaEditor smoke "smoke editor play crate" "$log_dir/smoke-editor-play-crate.log" "$demo_frames" \
        crate -- ALPHAENGINE_EDITOR_PLAY_REHEARSAL=1
    # The Assets panel: the editor renders the models' thumbnails off-screen, shows the textures', places the crate
    # model in the scene and undoes it, with synchronization validation.
    smoke_binary=AlphaEditor smoke "smoke editor assets" "$log_dir/smoke-editor-assets.log" "$demo_frames" -- \
        VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT ALPHAENGINE_EDITOR_ASSET_REHEARSAL=1
    # A game whose content is its startup scene and a script making a label that names no font, which draws with
    # the engine's built-in font (engine:/, assets/engine_content.hpp).
    smoke "smoke minimal game" "$log_dir/smoke-minimal-game.log" "$demo_frames" \
        "$repo_root/tests/fixtures/minimal_game" --
    for project in "${demo_projects[@]}"; do
        smoke "smoke $project" "$log_dir/smoke-$project.log" "$demo_frames" "$project" --
        smoke "smoke $project (sync)" "$log_dir/smoke-$project-sync.log" "$demo_frames" "$project" -- \
            VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
    done
    # The cooked build: cook the crate project and run it from content that holds no source model or image.
    if [ "$demos" = 1 ]; then
        cooked_dir="$repo_root/$build_dir/cooked-crate"
        rm -rf "$cooked_dir"
        if ./Binaries/alpha_cook projects/crate "$cooked_dir" > "$log_dir/cook-crate.log" 2>&1; then
            sources=$(find "$cooked_dir" -type f \( -name '*.gltf' -o -name '*.glb' -o -name '*.bin' -o -name '*.png' \))
            if [ -z "$sources" ]; then
                record "cook crate" pass "no source model or image in the output"
                smoke "smoke cooked crate" "$log_dir/smoke-cooked-crate.log" "$demo_frames" "$cooked_dir" --
            else
                record "cook crate" FAIL "source files in the output: $sources"
            fi
        else
            record "cook crate" FAIL "see ${log_dir#"$repo_root"/}/cook-crate.log"
        fi
        # The minimal game cooked: it carries the engine's default font, which its label draws with, and nothing
        # else of the engine's, and runs with an engine content directory that holds nothing.
        minimal_dir="$repo_root/$build_dir/cooked-minimal-game"
        empty_engine_dir="$repo_root/$build_dir/empty-engine-content"
        rm -rf "$minimal_dir" "$empty_engine_dir"
        mkdir -p "$empty_engine_dir"
        if ./Binaries/alpha_cook tests/fixtures/minimal_game "$minimal_dir" > "$log_dir/cook-minimal-game.log" 2>&1; then
            engine_files=$(cd "$minimal_dir/content" && find engine -type f 2> /dev/null | sort | tr '\n' ' ')
            if [ "$engine_files" = "engine/fonts/DejaVuSans-ascii.ttf " ]; then
                record "cook minimal game" pass "engine content: $engine_files"
                smoke "smoke cooked minimal game" "$log_dir/smoke-cooked-minimal-game.log" "$demo_frames" \
                    "$minimal_dir" -- ALPHAENGINE_ENGINE_CONTENT_ROOT="$empty_engine_dir"
            else
                record "cook minimal game" FAIL "engine content in the output: '$engine_files'"
            fi
        else
            record "cook minimal game" FAIL "see ${log_dir#"$repo_root"/}/cook-minimal-game.log"
        fi
        # The same cook packed into an archive, which the engine mounts as its content root.
        archived_dir="$repo_root/$build_dir/cooked-crate-archive"
        rm -rf "$archived_dir"
        if ./Binaries/alpha_cook --archive projects/crate "$archived_dir" > "$log_dir/cook-crate-archive.log" 2>&1 \
            && [ -f "$archived_dir/content.apak" ] && [ ! -e "$archived_dir/content" ]; then
            record "cook crate (archive)" pass "content.apak only"
            smoke "smoke cooked crate (archive)" "$log_dir/smoke-cooked-crate-archive.log" "$demo_frames" \
                "$archived_dir" --
        else
            record "cook crate (archive)" FAIL "see ${log_dir#"$repo_root"/}/cook-crate-archive.log"
        fi
        # The streaming demo cooked, so its textures stream within the project's budget.
        streaming_dir="$repo_root/$build_dir/cooked-streaming"
        rm -rf "$streaming_dir"
        if ./Binaries/alpha_cook --archive projects/streaming "$streaming_dir" > "$log_dir/cook-streaming.log" 2>&1; then
            record "cook streaming" pass "content.apak"
            smoke "smoke cooked streaming" "$log_dir/smoke-cooked-streaming.log" "$demo_frames" "$streaming_dir" --
            smoke "smoke cooked streaming (sync)" "$log_dir/smoke-cooked-streaming-sync.log" "$demo_frames" \
                "$streaming_dir" -- VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
        else
            record "cook streaming" FAIL "see ${log_dir#"$repo_root"/}/cook-streaming.log"
        fi
        # The level-of-detail demo cooked, so its meshes carry the levels the cook builds.
        lod_dir="$repo_root/$build_dir/cooked-lod"
        rm -rf "$lod_dir"
        if ./Binaries/alpha_cook --archive projects/lod "$lod_dir" > "$log_dir/cook-lod.log" 2>&1; then
            record "cook lod" pass "content.apak"
            smoke "smoke cooked lod" "$log_dir/smoke-cooked-lod.log" "$demo_frames" "$lod_dir" --
        else
            record "cook lod" FAIL "see ${log_dir#"$repo_root"/}/cook-lod.log"
        fi
    fi
    # A variant these runs compiled that neither manifest lists is one a Release build fails on.
    if python3 scripts/record_shader_variants.py --check --game projects/showcase "$shader_variants" > "$log_dir/shader-variants.log" 2>&1; then
        record "shader variants" pass "every variant the runs compiled is listed"
    else
        head -20 "$log_dir/shader-variants.log"
        record "shader variants" FAIL "run scripts/record_shader_variants.py --engine --game projects/showcase ${shader_variants#"$repo_root"/}"
    fi
elif [ "$run_smoke" = 1 ]; then
    record "smoke" skip "nothing built"
fi

# ---- capture ------------------------------------------------------------
capture() { # name [project name, or an absolute project directory]
    local name=$1 project_args=()
    if [ $# -gt 1 ]; then
        case $2 in
            /*) project_args=(--project "$2") ;;
            *) project_args=(--project "projects/$2") ;;
        esac
    fi
    if VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json ALPHAENGINE_GRAPHICS_BACKEND=vulkan SDL_AUDIO_DRIVER=dummy \
        xvfb-run -a "$(binary_path "$smoke_binary")" "${project_args[@]}" --width 640 --height 360 --frames "$frames" \
        --frame-time 0.0166667 --fail-on-error \
        --screenshot "$capture_dir/$name.png" --stats-out "$capture_dir/$name.jsonl" > "$log_dir/capture-$name.log" 2>&1; then
        record "capture $name" pass "${capture_dir%/}/$name.{png,jsonl}"
    else
        grep -E '\[ERR\]|\[FTL\]' "$log_dir/capture-$name.log" | head -10
        record "capture $name" FAIL "see build-logs/capture-$name.log"
    fi
}
if [ -n "$capture_dir" ] && [ -n "$game_dir" ]; then
    section "capture"
    mkdir -p "$capture_dir"
    capture "$(basename "$game_dir")" "$game_dir"
elif [ -n "$capture_dir" ] && [ "$built" = 1 ]; then
    section "capture"
    mkdir -p "$capture_dir"
    capture AlphaEngine
    for project in "${demo_projects[@]}"; do
        capture "$project" "$project"
    done
elif [ -n "$capture_dir" ]; then
    record "capture" skip "nothing built"
fi

# ---- release smoke run --------------------------------------------------
# Every preset writes its static libraries to the same Binaries/, and Ninja
# would take another preset's newer archive for its own, so they are removed
# before the Release build and after it.
if [ "$release" = 1 ] && [ "$run_build" = 1 ]; then
    section "configure and build (release)"
    rm -f Binaries/*.a
    if cmake --preset release "${launcher_args[@]}" -DALPHAENGINE_WARNINGS_AS_ERRORS=ON > "$log_dir/configure-release.log" 2>&1 \
        && cmake --build build-release --target AlphaEngine > "$log_dir/build-release.log" 2>&1; then
        record "build (release)" pass "AlphaEngine"
        if [ "$run_smoke" = 1 ]; then
            section "release smoke run"
            # A Release build runs on the shader variants it compiled and never loads the shader compiler.
            release_smoke() { # name log frames [project] --
                smoke "$@" VK_INSTANCE_LAYERS=
                if grep -q 'Shader compiler: DXC from' "$2"; then
                    record "$1" FAIL "loaded the shader compiler"
                fi
            }
            release_smoke "smoke (release)" "$log_dir/smoke-release.log" "$frames" --
            for project in "${demo_projects[@]}"; do
                release_smoke "smoke $project (release)" "$log_dir/smoke-$project-release.log" "$demo_frames" \
                    "$project" --
            done
        fi
    else
        grep -E 'error|FAILED' "$log_dir/build-release.log" "$log_dir/configure-release.log" | head -20
        record "build (release)" FAIL "see build-logs/build-release.log"
    fi
    rm -f Binaries/*.a
fi

# ---- summary ------------------------------------------------------------
section "summary"
printf '%s\n' "${summary[@]}"
if [ "$failed" = 1 ]; then
    echo "check.sh: FAILED"
    exit 1
fi
echo "check.sh: all checks passed"
