#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

# Claude Code PostToolUse hook: reformats a first-party C++ file in place
# after Claude edits or writes it, with clang-format 18 (the version CI
# checks with) and the repository's .clang-format. Any other file, or a
# machine without clang-format 18, is left alone. Reads the hook's JSON
# payload on stdin and never fails the tool call.

payload=$(cat)
if command -v jq > /dev/null; then
    file=$(printf '%s' "$payload" | jq -r '.tool_input.file_path // .tool_response.filePath // empty')
elif command -v python3 > /dev/null; then
    file=$(printf '%s' "$payload" | python3 -c 'import json, sys
d = json.load(sys.stdin)
print((d.get("tool_input") or {}).get("file_path") or (d.get("tool_response") or {}).get("filePath") or "")')
else
    exit 0
fi
[ -n "$file" ] && [ -f "$file" ] || exit 0

case "$file" in
    *.cpp | *.hpp | *.h) ;;
    *) exit 0 ;;
esac

root=${CLAUDE_PROJECT_DIR:-$(git -C "$(dirname "$file")" rev-parse --show-toplevel 2> /dev/null)}
[ -n "$root" ] || exit 0
case "$file" in
    "$root"/core/* | "$root"/platform/* | "$root"/runtime/* | "$root"/assets/* | \
        "$root"/rendering_engine/* | "$root"/editor/* | "$root"/app/* | "$root"/external/* | "$root"/tests/*) ;;
    *) exit 0 ;;
esac

for tool in clang-format-18 clang-format; do
    if command -v "$tool" > /dev/null && "$tool" --version | grep -q 'version 18\.'; then
        "$tool" --style=file -i "$file"
        exit 0
    fi
done
exit 0
