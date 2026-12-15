---
name: implement-issue
description: Use when asked to implement, fix or work on a numbered AlphaEngine GitHub issue or sub-issue. Covers investigation, implementation, verification and a draft PR.
---

# Implement an issue

## Establish scope

Read the issue, its parent, sub-issues and the relevant roadmap decisions.
Follow links from the issue to its subsystem roadmap and the current tracking issue.
If needed, find the [open roadmaps](https://github.com/TommyRadan/AlphaEngine/issues?q=is%3Aissue+is%3Aopen+label%3Aroadmap).
For a parent issue, follow its sub-issue order and keep a separate PR for each.

Check open PRs for `Closes #N` or `Refs #N`.
Continue existing work on its branch when the relationship is clear.
If GitHub's issue commands are unavailable, use `gh api repos/TommyRadan/AlphaEngine/issues/<number>` and the corresponding `/parent` and `/sub_issues` endpoints.

Read the [contributor guide](../../../AGENTS.md) and the guides for affected modules.
Locate symbols in the current code and confirm the issue still applies.
If the behaviour already meets the criteria, explain the evidence.

## Implement and verify

1. For a substantial change, map acceptance criteria to tests and independently buildable commits.
2. For new work, branch from current `origin/master`.
   Check the branch name is unused locally and remotely.
   Respect a branch specified by the user.
3. Implement the smallest complete change, including tests for device-independent logic.
   Keep unrelated findings for the PR's out-of-scope section.
4. Follow [verification](../../../AGENTS.md#verification), including sample runs and before-and-after captures when applicable.
   Inspect rendered images as well as comparison output.
   Run `--all` before the final push of a broad change.
5. Review the diff and commit each coherent change using the repository conventions.

## Submit and follow up

Open a draft PR against `master` using the [template](../../../.github/pull_request_template.md).
Connect the issue, give the verification results and show how the acceptance criteria were met.
Follow CI and fix failures in focused commits.
Mark the PR ready once the checks pass and the acceptance criteria are demonstrated.
