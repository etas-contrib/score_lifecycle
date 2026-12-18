---
name: lifecycle-code-review
description: Review a PR, branch, or local diff in eclipse-score/lifecycle for coverage, test quality, async-signal safety, heap use, documentation, schema versioning, performance, and logging. Use when asked to review code changes or a pull request in this repository.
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

# Lifecycle Code Review

- Use this skill when conducting a code review for changes in this repository (eclipse-score/lifecycle).
- Each finding should be graded with a severity: Critical, Major, or Minor:
  - Critical: a safety, correctness, or crash issue.
  - Major: a missing requirement, test, or doc, or a rule violation.
  - Minor: style or a suggestion.
- If a finding covers a mixture of review guidelines, use the severity from the highest rated guideline.
- Only report issues that you have verified in the code. Do not speculate.
- If you are unsure, say so in the finding and mark it as needing confirmation.
- Review only the changeset. Do not report pre-existing problems, unless the change interacts with them or makes them worse.
- Do not report findings on generated files, build output (`_build/`, `bazel-*`), or files unrelated to the change.

## Identify the changeset
Code reviews may be requested with a changeset originating from a number of sources.
Determine which one applies from the request, and ask the user if it is unclear.

- **Upstream PR** (a PR number or URL is given):
  - `gh pr view <number> --repo eclipse-score/lifecycle` for the title, description, and linked issues.
  - `gh pr diff <number> --repo eclipse-score/lifecycle` for the diff.
  - `gh pr diff <number> --repo eclipse-score/lifecycle --name-only` for the list of changed files.
- **Local uncommitted changes**:
  - `git status --short` to see what has changed.
  - `git diff HEAD` for staged and unstaged changes to tracked files.
  - Untracked files do not appear in `git diff`. Review any that are relevant to the change, but ignore unrelated scratch files (logs, `.diff`, `.patch`).
- **Local commits on a branch**:
  - `git log --oneline main..HEAD` to see the commits.
  - `git diff main...HEAD` for the combined diff against the merge base.
  - `git diff main...HEAD --name-only` for the list of changed files.

Read the changed files in full where needed, not only the diff hunks, so findings are based on the surrounding code.

## Conduct a Code Review
Check the changeset against the below guidelines.
For each of the guidelines below, let the user with a checkbox, if the topic should be covered in review.

### Code Coverage
- The repository aims to maintain 100% code coverage for all C++ code, if C++ code has been updated, code coverage needs to be checked.
- Code coverage can be checked by running `bazel run //quality/coverage:run_coverage` ([see the coverage README.md](../../../quality/coverage/README.md)).

### Test Guidelines

#### Unit Tests
- Unit tests should be based on the [latest verification guidelines](https://eclipse-score.github.io/process_description//main/process_areas/verification/guidance/verification_specification.html).
- The use of the Given/When/Then format is encouraged for new tests, but not enforced.
- All tests that have been touched in the changeset should have the required test properties.
- For GTest, properties are provided using the RecordProperty function, e.g. `RecordProperty("TestType", "boundary-values");`.

#### Integration Tests
- Tests should partially or fully verify a requirement.
- Tests are linked to requirements in the `add_test_properties` decorator.
- Ensure that the test actually tests the requirement.
- If only part of the requirement is verified, ensure this is recorded as `partially_verified=[...]`.
- If a requirement is fully verified, it can be linked using `fully_verifies=[...]`.

### Only asynchronous-signal-safe functions between fork() and execve()
- It is only safe to call async-signal-safe functions between calls to `fork()` and `execve()`.
- The authoritative list of async-signal-safe functions is in `man 7 signal-safety`. Check any function called in that window against it, and look at the man page of the particular function if it is not listed.
- Common offenders to look for between `fork()` and `execve()`:
  - Heap allocation: `malloc`, `free`, `new`, `delete`, and anything that allocates internally (e.g. `std::string`, `std::vector`, `std::map`, `std::function`).
  - Stdio and logging: `printf`, `fprintf`, `std::cout`/`std::cerr`, and the project's logging facilities.
  - Locking: `pthread_mutex_lock`, `std::mutex`, and other synchronization that may be held by a thread that no longer exists in the child.
  - Anything that throws exceptions, or runs non-trivial constructors or destructors.
- Remember that helper functions called from this code are also in scope, so follow the call chain rather than checking only the lines in the diff.
- Treat a confirmed violation as Critical.

### No heap allocations permitted after initialization
- Heap allocations are only permitted during the initialization phase.
- Avoid the use of C++ classes and data structures that allocate on the heap, after the initialization phase.
- The specific point that the initialization phase ends is yet to be clearly defined. Until we have a definition, warn about any newly introduced heap allocations.
- Report such allocations as Minor and note that the initialization boundary needs to be confirmed, unless the allocation is clearly in a hot path or runtime loop, in which case report it as Major.
- Look for `new`, `malloc`, and growth of `std::vector`, `std::string`, `std::map`, `std::function`, and `std::shared_ptr` creation (`std::make_shared`).

### Documentation Guidelines
- In general it is advised to update any relevant documentation at the same time that the implementation is changed.
- To avoid large changesets, it is encouraged to split documentation changes into separate PRs.
- Inconsistencies in documentation are generally treated as a major finding.

#### Release Notes
- When functionality is added or taken away, it is important to record the change in the [release notes](../../../docs/release/), so the change is visible to users.
- The `lifecycle-release-notes` skill is available to assist with writing release notes.

#### Deprecation Strategy
- When deprecating an old API, we should try to provide at least one release where the API is documented as deprecated.
- After this release, the old API can be completely removed.
- This allows API users enough time to make the necessary changes.
- Flag the removal of an API that was not documented as deprecated in at least one previous release (check the [release notes](../../../docs/release/)), as Major.
- Flag a deprecation that is not recorded in the release notes as Major.

#### Detailed Design
- The detailed design is split by component:
  - [Launch Manager](../../../score/launch_manager/docs/detailed_design/index.rst)
  - [Health Monitor](../../../score/health_monitor/docs/detailed_design/index.rst)
- Flag any points where the implementation deviates from the detailed design. 

#### Feature Architecture
- The feature architecture sources live [here](../../../docs/features/lifecycle/architecture).
- These documents should always reflect the implemented lifecycle feature.
- Also refer to the [Architecture Inspection Checklist](../../../docs/features/lifecycle/architecture/arc_inspection.rst)
- Flag any points where the feature deviates from the architecture. 

#### Requirements
- Requirements must follow the formats documented [here](https://eclipse-score.github.io/process_description/main/process_areas/requirements_engineering/guidance/requirements_templates.html).
- General hints on writing requirements can be found [here](https://eclipse-score.github.io/process_description/main/process_areas/requirements_engineering/guidance/requirements_guideline.html).

### Schema Versioning
- If a configuration schema is being updated, the schema version will need to be bumped if breaking changes have been made.
- The schema version bump does not necessarily need to be made in the same PR/branch as the schema change, but must be planned before the next lifecycle release.

### Performance
- Avoid busy loops. If no alternative is available, it is standard practice to add a small sleep in a busy loop to reduce CPU utilisation.
- Prefer lock-free data structures where possible. Locking can potentially introduce bottlenecks.

### Logging
- Pay attention to logging frequency, we want to avoid filling logs with repeated messages.
- Consider removing or throttling log messages when logging in frequently called areas.
- We have guidelines dictating when certain log levels should be used (link TBC).

### Spelling, grammar and typos
- These findings can be treated as minor or major.

## Display the findings
- If there are no findings, display "🚀✨ Wow! No findings. I must not be working properly 🤣"
- Findings should be displayed in a tabular format.
- The table should include the following columns: ID, Location, Finding Description, Severity, Suggested Fix.
- If more details are required that do not fit nicely in the table, the table can link to further descriptions below.
- For ID, give each finding a number starting from 1.
- For Location, cite the file and line number (`path/to/file.cpp:123`) for every finding.
- For Finding Description, provide a concise summary of the finding.
- For Severity, display one of Minor, Major or Critical.
- For Suggested Fix, point to further description available below, e.g. `see Suggested Fix for #1 below`.
