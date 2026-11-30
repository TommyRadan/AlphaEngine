---
name: implement-issue
description: Take an AlphaEngine GitHub issue from reading to a draft pull request - read the issue with its parent, sub-issues and the roadmap rules, branch, implement in small commits that each build, verify with scripts/check.sh, open a draft PR from the template, and follow CI. Use when asked to implement, fix or work on an issue or sub-issue by number.
---

# Implement an issue

1. **Read the issue in full**, with `gh api repos/TommyRadan/AlphaEngine/issues/<n>` (in cloud sessions GitHub is reached through `gh api` REST calls; `gh issue` and `gh pr` may not work). Also read:
   - its parent (`gh api repos/TommyRadan/AlphaEngine/issues/<n>/parent`) and its sub-issues (`…/issues/<n>/sub_issues`), when it has them. A parent issue is implemented through its sub-issues, one PR each, in the order its "Sub-issues" section gives;
   - the decisions, the general rules and the order of the work in the roadmap tracking issue, "Roadmap: work by subsystem" (the open issue labelled `roadmap` that has no `area:` label);
   - the `CLAUDE.md` of every module the issue touches;
   - any open pull request that already works on it (`gh api 'repos/TommyRadan/AlphaEngine/pulls?state=open&per_page=100' --jq '.[] | "\(.number) \(.head.ref) \(.title)"'`, then the bodies' `Closes` / `Refs` lines). Continue such a PR on its branch rather than starting the work again, and ask the user when its state is unclear.

   An issue's file and line references were written against an older master: re-locate code by name.
2. **Check that it is still needed.** Read the code the issue names. If it is already done, or the issue is wrong about the code, say so instead of implementing it.
3. **Plan** anything bigger than a small fix: the files to change, the commits (each must build on its own, because the repository is rebase-merged), and how each acceptance criterion will be shown. Ask the user when a decision is theirs.
4. **Branch** from the current `origin/master` as `type/short-kebab-description` (`fix/…`, `feat/…`, `refactor/…`, `perf/…`, `ci/…`, `cmake/…`, `shaders/…`, `test/…`, `docs/…`, `chore/…`). Check that the name is free first (`git ls-remote origin refs/heads/<name>` prints nothing): many old branches still exist, and pushing to one of them is refused. If the session was given a different branch name, ask before pushing to another.
5. **Implement** to CLAUDE.md's conventions: snake_case, `LOG_*` macros, the SPDX lines on new files, explicit CMake file lists, GLM only inside `core/math/`, and comments that describe the code as it is. The project hook reformats C++ files after every edit. Add unit tests for logic changes (see `tests/CLAUDE.md`).
6. **Verify.** `scripts/check.sh` passes. Add `--demos` when a showcase, or a render path one uses, changed, and run `--all` before the final push of a change that touches many files. For a rendering change, compare before and after: run `scripts/check.sh --capture <dir>` (with `--demos` when showcases are affected) on `origin/master` and on the branch, then `scripts/compare_capture.py dir <before> <after>`; open the PNGs to look at them, and put the comparison's output in the PR. Windows (MSVC) is built only in CI.
7. **Commit** with Conventional-Commit subjects (`feat:`, `fix:`, … with a lowercase imperative subject) and, when the change needs explaining, a body wrapped at 72 columns that says why. Keep each commit focused.
8. **Open a draft PR** against `master` that follows `.github/pull_request_template.md`: `Closes #<n>` (or `Refs #<n>` for an earlier PR of a split issue), what was run and what it showed, the equivalence evidence, and what was deliberately left out.
9. **Follow CI** until every check is green: subscribe to the PR's activity when the session can, fix failures with new commits, and mark the PR ready for review once the acceptance criteria are shown.

Keep to the issue's scope. Anything else you notice goes under the PR's "Out of scope", or into a suggested new issue.
