# Documentation index

Start with the row for the task. Read the relevant sections and follow detail
links as needed; the index is navigation, not a required reading list.

## Find the relevant context

| Task | Decisions and contracts | Additional context |
| --- | --- | --- |
| Definition import/loading/authoring | [Definition decisions](design-notes.md#definitions), [header contract](reference/definition-headers.md) | [Catalog lookup](reference/desktop-contracts.md#definition-catalog-lookup) |
| ROM opening, map edits, save/write preparation | [Calibration decisions](design-notes.md#calibration), [compatibility](reference/calibration-compatibility.md) | [Unresolved work](tech-debt.md) |
| Logger selection, samples, persistence, CSV | [Logging decisions](design-notes.md#logging), [logging contracts](reference/logging-contracts.md) | [Logger XML workflow](../resources/shared/config/README.md), [wire evidence](reference/logging-wire-evidence.md), [logging qualification](checklists/logging-composition-bench-checklist.md) |
| Connection, diagnostics, serial lifecycle, restart | [Desktop decisions](design-notes.md#desktop-composition), relevant [desktop contract section](reference/desktop-contracts.md) | [Connection](checklists/connection-bench-checklist.md) and [diagnostic](checklists/diagnostics-bench-checklist.md) checklists |
| Android app | [Design](superpowers/specs/2026-12-28-android-colt-flasher-design.md), [ADR 0031](adr/0031-use-gradle-for-the-android-app.md) | [Building and testing](tooling.md#android-app), [read](checklists/android-colt-read-checklist.md) and [write](checklists/android-colt-write-checklist.md) checklists |
| Flash family or wire behavior | [Flash decisions](design-notes.md#flash-architecture), [sharing contracts](reference/flash-contracts.md), [family matrix](flash-qualification-matrix.md) | Follow the matrix's family checklist links; [bench CLI](checklists/bench-cli-checklist.md) has its own gate |
| Build graph, visibility, dependencies, tests | Relevant [ADR](adr/README.md), [coding conventions](coding-style.md) | [Google Mock reference](gmock-reference.md), [tooling](tooling.md) |
| Android native seam | [Remaining roadmap](modularization-plan.md) | [Portable boundary](design-notes.md#layering), [C interface](design-notes.md#the-c-interface-for-native-apps) |
| Choose cleanup or investigate a known defect | Relevant [technical debt](tech-debt.md) item | Verify its applicability against current source before scheduling |

## Document ownership

| Document | Owns |
| --- | --- |
| [Repository instructions](../AGENTS.md) | Essential constraints, commands, reading and Git workflow |
| [Design notes](design-notes.md) | Current decisions and concise rationale |
| [Domain language](../GLOSSARY.md) | Calibration, terminal-script, and logging domain terms |
| [Focused references](reference/) | Detailed compatibility contracts and bounded domain evidence |
| [Coding style](coding-style.md) | Writing/testing conventions |
| [Tooling](tooling.md) | Running static analysis, mutation testing, fuzzing, and the Sonar dedup loop locally and in CI |
| [ADRs](adr/README.md) | Structural decisions, historical context, and supersession |
| [Technical debt](tech-debt.md) | Unresolved defects and cleanup actions |
| [Modularization plan](modularization-plan.md) | Remaining Android milestones and exit criteria |
| [Qualification matrix](flash-qualification-matrix.md) | Family capabilities, hardware status, and evidence |
| [Checklists](checklists/) | Qualification procedures and run records |
| [Active work](#active-work) | Proposed designs and unfinished scoped work, when present |

Update a current description in place. Other documents link to its owner rather
than copying its inventory.

## Active work

The [size-reduction strategy](superpowers/specs/2026-10-18-size-reduction-strategy.md)
phases the reduction toward 100k NLOC: remote-mode deletion, tooling audit,
transport-level cancellation and shared test ownership, with the completed
CAN rollout measured against its separately approved growth budget.

The [Android Colt flasher design](superpowers/specs/2026-12-28-android-colt-flasher-design.md)
proposes a native Android proof of concept over a C interface to the portable core.

Colt cancellation ownership is implemented. The
[pilot lessons](reference/guarded-transport-pilot-lessons.md) preserve evidence
from the two unsuccessful size-reduction attempts.
[pilot results](reference/colt-cancellation-centralization-results.md) own measured
costs, preservation evidence and delivery CI; the
[flash contract](reference/flash-contracts.md#colt-cancellation-ownership) owns
the implemented boundaries. The CAN migration records the completed shared-test
ownership assessment; a recorded Colt bench run remains outstanding.

[ADR 0025's durable completion contract](adr/0025-enforce-cancellation-in-a-guarded-transport.md#durable-completion-contract)
and the [flash contract](reference/flash-contracts.md#can-cancellation-ownership)
own implemented interface-selected CAN and mixed-CAN guarding, typed exposure
and normalized reporting. The
[completed migration results](reference/can-cancellation-migration-results.md)
own the compact executor/shared-dialect matrix, all 33 poll removals and
retained checkpoints, test ownership, and accepted NLOC budget. Final totals
are 66,214 production / 89,960 test (`+3` / `+1,071` against current-master trunk).
This is completed software ownership transfer with bounded growth; hardware
qualification and top-of-stack delivery gates remain separate. Completed
migration designs and plans are preserved in lower stack history.

Task-specific specs and plans exist only while their work is proposed or unfinished.
The [Sonar aspect qualification record](reference/sonar-aspect-qualification.md)
holds the evidence behind the Bazel-aspect scanner inputs;
[ADR 0027](adr/0027-use-native-bazel-coverage-for-sonar.md) records the native
coverage and pinned scanner of the SonarCloud job.
Find them, when present, with:

```sh
rg --files docs | rg '^docs/superpowers/(specs|plans)/'
```

Read only the documents relevant to the task. Proposals are context, not
authorization to execute; dated reports are baselines, not evidence of a current
scan. Completed artifacts are recovered from Git history below.

## Recover completed work and deleted-source citations

Completed specs/plans live only in Git history after decisions, unresolved work,
and enduring evidence are extracted. Before deletion, original contents must be
in history retained with the delivered work. Preserve untracked originals in a
separate delivered change before a deletion PR; one squash cannot retain a file
that it both introduces and removes.

To find a deleted source or completed document:

```sh
git log --all --diff-filter=D --name-only -- docs/superpowers
git log --all --diff-filter=D -- path/to/deleted-file
git show <deleting-commit>^:path/to/deleted-file
```

Legacy line citations refer to the operation source at its migration. BEEF-dialect
citations are pinned to `59f4e442`; use that revision when the citation names it.
ADRs remain because their decision lifecycle is durable reference material;
clearly marked historical context does not describe current implementation.
