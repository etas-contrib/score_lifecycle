---
name: lifecycle-release-notes
description: Write or update lifecycle release notes (docs/release/*.rst) for a release version or changeset
---

<!-- ----------------------------------------------------------------------------
  Copyright (c) 2026 Contributors to the Eclipse Foundation

  See the NOTICE file(s) distributed with this work for additional
  information regarding copyright ownership.

  This program and the accompanying materials are made available under the
  terms of the Apache License Version 2.0 which is available at
  https://www.apache.org/licenses/LICENSE-2.0

  SPDX-License-Identifier: Apache-2.0
----------------------------------------------------------------------------- -->

# Lifecycle Release Notes

- Use this skill when when asked to write release notes for the score/lifecycle repository.

## Identify the release version and changeset

Ask the user for the changeset to document. It can be one of:
- **Local commits on a branch**:
  - `git log --oneline main..HEAD` to see the commits.
  - `git diff main...HEAD` for the combined diff against the merge base.
  - `git diff main...HEAD --name-only` for the list of changed files.
- **All changes since the last release**:
  - `git describe --tags --abbrev=0` to find the latest release tag (tags are named `vX.Y.Z`, e.g. `v0.12.1`).
  - `git log --oneline --no-merges $(git describe --tags --abbrev=0)..HEAD` to see the commits since that tag.
  - `git diff $(git describe --tags --abbrev=0)..HEAD --name-only` for the list of changed files.
  - See "Find the PR numbers" below for how to link each change to its PR.
  - If the release is cut from a branch other than the current one, replace `HEAD` with that branch or commit.

Read the commit messages, as well as the diff to get an idea of the change.

Ask the user if you are unsure about any change.

## Find the PR numbers

Each entry links to the PR that introduced the change.

**Committed changes** (already merged, e.g. since the last release):
1. Squash-merged commits end with the PR number in the subject, e.g. `Fix config_mapping crash (#1397)`. Use that number.
2. If the subject has no number, look up the PR from the commit hash using the GitHub CLI:
   - `gh api repos/eclipse-score/lifecycle/commits/<sha>/pulls --jq '.[].number'`
3. If a PR number still cannot be found, ask the user.

**Changes still on a branch** (not yet merged):
- There is no PR number to look up. Use the placeholder `<to be completed>` in place of the number in both the text and the URL, e.g.:
  `(see `PR #<to be completed> <https://github.com/eclipse-score/lifecycle/pull/<to be completed>>`_)`
- Tell the user in the final summary which entries need the PR number filled in.

Ask the user to provide the new release version in semantic versioning format.

## Identify if the release notes file already exists
- You may find an unpublished document [upcoming.rst](../../../docs/release/upcoming.rst), it may already contain notes for this release.
- Check if this document exists, and if there are already some release notes present. Carry them over without duplicating or dropping entries.
- The `upcoming.rst` file can then be cleared of any stale release notes entries.
- As a baseline for the published release notes file, copy the previous release, removing all old entries.
- The naming convention of `release_note_v_<major>_<minor>_<bugfix>.rst` should be followed.
- Make sure the headings are updated to document the correct version.
- Add a link in `index.rst` to ensure the release notes are included in the docs. The release notes are ordered newest first.

## Write release notes

Each release note entry should appear under the most appropriate heading:
- New Features: For new features
- Improvements: Improvements to existing features
- Bug Fixes
- Other Changes by Label: Maintenance changes that do not affect users of the module, such as CI, build, test infrastructure, requirements and documentation.
  - The process template (`score_process_description`, `.github/RELEASE_TEMPLATE.md`) groups this section by PR label (e.g. `Refactoring`) but does not define it further.
  - Prefix each entry with its area or label (e.g. `CI`, `Requirements`), and keep `- None` if there are no such changes.

Each entry should follow this format:
```
- Short description of the change (see `PR #XXXX <https://github.com/eclipse-score/lifecycle/pull/XXXX>`_).
```
Ask the user if you are unsure about which heading a change should fall under.

## Provide an update to the user
Once all release notes are written, provide a summary of the changes made to the user.

## Validation
As validation step, check that the docs build completes successfully: `bazel build //:docs`.
