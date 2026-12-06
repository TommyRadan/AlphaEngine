#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Checks that a tools build takes an edit of a material graph's
# declarations while the game runs: runs the consumer native game
# (tests/consumer/native_game/) on a copy of its project with
# --consumer-graph-edit, waits until its spheres are drawn with the graph,
# edits the copy's graph as an editor would save it (a new parameter, and a
# default the materials overrode changed), and checks the log shows the
# material library registering the graph's template again, the materials
# taking the edit with the values, textures and keywords they had, and a
# clean exit, with no error.
#
#   scripts/check_material_graph_edit.sh <native_game directory> [launcher...] -- [game arguments...]
#
# e.g. scripts/check_material_graph_edit.sh build-consumer/bin/native_game/Development xvfb-run -a -- --backend vulkan
#
# EDIT_FRAMES sets how many frames the game renders before it quits
# (default 900): enough for the edit, which the shader library's hot reload
# polls for about once a second. The game gets EDIT_TIMEOUT seconds
# (default 240) to finish them.

set -euo pipefail

if [ $# -lt 1 ]; then
    echo "usage: $0 <native_game directory> [launcher...] -- [game arguments...]" >&2
    exit 2
fi
directory="$1"
shift
launcher=()
while [ $# -gt 0 ] && [ "$1" != "--" ]; do
    launcher+=("$1")
    shift
done
if [ $# -gt 0 ]; then
    shift
fi
arguments=("$@")

case "$(uname -s)" in
    Linux | Darwin) game="${directory}/alpha_consumer_native" ;;
    *) game="${directory}/alpha_consumer_native.exe" ;;
esac
test -f "${game}"

work="$(mktemp -d)"
log="${work}/game.log"
trap 'rm -rf "${work}"' EXIT

# The copy: the project, pointed at a copy of its content root, so the edit
# leaves the build's content as it was.
python3 - "${directory}/project.json" "${work}/project" <<'EOF'
import json
import os
import shutil
import sys

source, target = sys.argv[1], sys.argv[2]
with open(source, encoding="utf-8") as file:
    project = json.load(file)
content = os.path.join(os.path.dirname(os.path.abspath(source)), project.get("content_root", "content"))
shutil.copytree(content, os.path.join(target, "content"))
project["content_root"] = "content"
with open(os.path.join(target, "project.json"), "w", encoding="utf-8") as file:
    json.dump(project, file, indent=4)
EOF
graph="${work}/project/content/shaders/consumer/standard.matgraph.json"
test -f "${graph}"

wait_for() {
    local pattern="$1" seconds="$2"
    echo "Waiting up to ${seconds} s for '${pattern}'"
    for _ in $(seq $((seconds * 4))); do
        if grep -Eq -- "${pattern}" "${log}"; then
            return 0
        fi
        if ! kill -0 "${pid}" 2>/dev/null; then
            break
        fi
        sleep 0.25
    done
    grep -Eq -- "${pattern}" "${log}" && return 0
    echo "The log never showed '${pattern}':" >&2
    cat "${log}" >&2
    kill "${pid}" 2>/dev/null || true
    return 1
}

${launcher[@]+"${launcher[@]}"} "${game}" --project "${work}/project" --consumer-graph-edit \
    ${arguments[@]+"${arguments[@]}"} --width 640 --height 360 --frames "${EDIT_FRAMES:-900}" --fail-on-error \
    > "${log}" 2>&1 &
pid=$!
echo "Started the game (${EDIT_FRAMES:-900} frames)"

wait_for "Consumer material graph: 5 spheres and the lightmapped crate drawn with the material graph" 120
sleep 1
# The edit: a parameter gain the emission is scaled by, and the roughness's
# default from 1 to 0.9. Written beside the graph and renamed over it, as an
# editor saves, so the hot reload never reads it half written.
python3 - "${graph}" <<'EOF'
import os
import sys

path = sys.argv[1]
with open(path, encoding="utf-8") as file:
    text = file.read()
edits = [
    ('"name": "roughness", "value_type": "float", "default": 1.0 }',
     '"name": "roughness", "value_type": "float", "default": 0.9 }'),
    ('"inputs": { "a": "emission", "b": "emissive_scale" } }',
     '"inputs": { "a": "emission", "b": "emissive_scale" } },\n'
     '        { "id": "gain", "type": "parameter", "name": "gain", "value_type": "float", "default": 1.0 },\n'
     '        { "id": "gained", "type": "multiply", "inputs": { "a": "glow", "b": "gain" } }'),
    ('"emissive": "glow"', '"emissive": "gained"'),
]
for old, new in edits:
    if old not in text:
        sys.exit(f"the graph does not hold {old!r}")
    text = text.replace(old, new, 1)
with open(path + ".edit", "w", encoding="utf-8") as file:
    file.write(text)
os.replace(path + ".edit", path)
EOF
echo "Edited the graph's declarations"
wait_for "the material graph 'consumer/standard.matgraph.json' registered again with its edited declarations" 60
wait_for "Consumer material graph: 5 materials took the graph's edit and kept their values" 30

echo "Waiting up to ${EDIT_TIMEOUT:-240} s for the game to quit"
for _ in $(seq $((${EDIT_TIMEOUT:-240} * 4))); do
    if ! kill -0 "${pid}" 2>/dev/null; then
        break
    fi
    sleep 0.25
done
if kill -0 "${pid}" 2>/dev/null; then
    kill "${pid}" 2>/dev/null || true
    echo "The game did not quit within ${EDIT_TIMEOUT:-240} seconds:" >&2
    cat "${log}" >&2
    exit 1
fi
status=0
wait "${pid}" || status=$?
grep -E "material graph" "${log}"
if [ "${status}" -ne 0 ]; then
    echo "The game exited with ${status}:" >&2
    cat "${log}" >&2
    exit 1
fi
echo "The material graph's template took the edit while the game ran, and its materials kept their values"
