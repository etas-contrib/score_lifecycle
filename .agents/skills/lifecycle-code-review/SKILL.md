<!-- ----------------------------------------------------------------------------
  Copyright (c) 2026 Contributors to the Eclipse Foundation

  See the NOTICE file(s) distributed with this work for additional
  information regarding copyright ownership.

  This program and the accompanying materials are made available under the
  terms of the Apache License Version 2.0 which is available at
  https://www.apache.org/licenses/LICENSE-2.0

  SPDX-License-Identifier: Apache-2.0
----------------------------------------------------------------------------- -->

---
name: lifecycle-code-review
description: Conduct a thorough code review of the provided eclipse-score/lifecycle changeset.
---

# Lifecycle Code Review

- Use this skill when conducting a code review for changes in this repository (eclipse-score/lifecycle).
- Each finding should be graded with a severity: Critical, Major, or Minor.


## Identify the changeset

Code reviews may be requested with a changeset originating from a number of sources:
- Upstream PR
- Local uncommitted chnages
- Local commits to branch

## Conduct a Code Review
Check the changeset against the below guidelines.

### Code Coverage

- The repository aims to maintain 100% code coverage for all C++ code, if C++ code has been updated, code coverage needs to be checked.
- Code coverage can be checked by running `bazel run //quality/coverage:run_coverage` ([see the coverage README.md](../../../quality/coverage/README.md)).

### Test Guidelines

#### Unit Tests

- Unit tests should be based on the [latest verification guidelines](https://eclipse-score.github.io/process_description//main/process_areas/verification/guidance/verification_specification.html).
- The use of the Given/Except/When/Then format is encouraged for new tests, but not enforced.
- All tests that have been touched in the changeset should have the required test properties.
- For GTest, properties are provided using the RecordProperty function, e.g. `RecordProperty("TestType", "boundary-values");`.

#### Integration Tests


### Only Ansynchronous signal safe functions between fork() and execve()

### No heap allocations permitted after initialization

### Documentation Guidelines

#### Release Notes

#### Detailed Design

#### Feature Architecture
- Our feature architecture documentation is located [here]().
Also refer to the [Architecture Inspection Checklist](../../../docs/features/lifecycle/architecture/arc_inspection.rst)

### Schema Versioning

- If a configuration schema is being updated, the schema version will need to be bumped if breaking changes have been made.
- The schema version bump does necessarily need to be made in teh same PR/branch as the schema change, but must be planned before the next lifecycle release.

### Performance

- Avoid busy loops. It is acceptable to add a small sleep in a busy loop to reduce CPU utilisation).
- Prefer lock-free data structures where possible. Locking can potentially introduce bottlenecks.

### Logging

- Pay attention to logging frequency, we want to avoid filling logs with repeated messages.
- Consider removing or throttling log messages when loggign in frequently called areas.
- We have guidelines dictating when certain log levels should be used (link TBC).
- 

## Display the findings

- Findings should be displayed in a tabular format.
- The table should include the following columns: ID, Location, Finding Description, Severity, Suggested Fix.
- If more details are required that do not fit nicely in the table, the table can link to further descriptions below.
