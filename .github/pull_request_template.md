<!-- One PR per issue or sub-issue. Keep the headings; replace the hints. -->

## Summary

<!-- What changes and why, in a few sentences. -->

Closes #<!-- issue number; use "Refs #N" for an earlier PR of a split issue -->

## Verification

<!-- What was run, and what it showed. -->

- [ ] `scripts/check.sh`: SPDX lines, clang-format, the build, clang-tidy, the unit tests, and the smoke run with validation and with synchronization validation
- [ ] `scripts/check.sh --demos`, if a showcase or a render path one uses changed
- [ ] CI green, including the Windows (MSVC) builds

## Equivalence

<!-- For a rendering, physics or behaviour change: what stays the same, and the evidence (draw counts, captured frames, timings before and after; `scripts/compare_capture.py dir <before> <after>` prints all three). Write "n/a" otherwise. -->

## Out of scope

<!-- Anything noticed but deliberately left out, with an issue number where there is one. -->
