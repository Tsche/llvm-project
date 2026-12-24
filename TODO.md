# Constexpr tooling continuation

Updated 2026-10-29. Both owners published final continuation handoffs and the
supervisor verified the combined result within the limits below.
The handoff includes subsystem restructuring, two worker tasks, supervisor
instructions and prepared TypeScript tooling. Current readiness, contract
requests and checks are recorded in
[integration status](constexpr-todos/status/integration.md).
Everything described below is in the **uncommitted working tree** on top of
`03b5cc99de50` (`initial implementation`). Preserve those changes. Do not reset
files to HEAD to recover context.

## Non-negotiable constraints

- **Never rebuild Clang during this work.** Do not invoke Ninja/CMake build
  targets, including `clang-constexpr-debug`: their dependency graph can rebuild
  Clang. Do not regenerate the Clang build to obtain missing headers. Work on
  source, model tests, protocol fixtures, and standalone tool-only helpers using
  already available dependencies. Missing prerequisites are a verification
  limit, not permission to rebuild.
- Keep actual compiler changes minimal and preserve upstream changes. Prefer
  shared opcode implementations and generated dispatchers. Confirm larger
  architectural changes with the user before implementing them.
- **No Monaco demo or website in this tree.** That work was canceled here and
  will happen out of tree. Keep models and protocol usable by another client.
- The primary goal is useful, digestible insight into translation, integrated
  into the editor. Do not build a dashboard of every internal datum.
- Paused evaluation should feel like a regular debugger on the constexpr
  abstract machine: current instruction, frames, scopes, live values, stepping,
  and memory with correct lifetimes.
- Separate **compiled code**, **recorded compiler activity**, and **live stopped
  state**. The user explicitly rejected mixing them. Stack/frames/heap values
  must clear on resume/exit/termination. Never present a saved last-stop memory
  snapshot as current state. Historical results need run/source provenance.
- Reverse stepping is deferred as of 2026-12-19. Support forward debugging
  and a fresh launch to a selected observation. See the [architecture plan](constexpr-todos/architecture.md).

## Read first

1. [Compiler review](clang-tools-extra/clang-constexpr/REVIEW.md).
2. [Extension review and memory lifetimes](vscode/REVIEW.md).
3. [Versioned inspection protocol](clang-tools-extra/clang-constexpr/PROTOCOL.md).
4. [Extension usage](vscode/README.md).
5. [Cache mutation follow-up proposal](clang-tools-extra/clang-constexpr/CACHE_MUTATION.md).

These explain the implemented direction, not proof that every new path works.
The adapter changes have **not** been validated end to end against this working
source. Do not call the implementation production-ready or upstream-ready.

## Current implementation

The initial compiler pass resolved rebasing conflicts, retained upstream's
SourceMap lookup and reflection work, and introduced a shared evaluation root
model in `clang/include/clang/ConstexprTooling/Evaluation.h` and
`clang/lib/ConstexprTooling/Evaluation.cpp`. Root bookkeeping
uses live InterpState identity, balanced metadata, visible parent IDs and
unfiltered parent IDs. The tool owns conventional generated opcode dispatch;
production opcode implementations remain shared. BCP speculation delegates
through the debug interpreter.

The extension pass split the old entry point into reusable models, protocol
clients, platform adapters and VS Code integration; browser assets are grouped
by component. See
[vscode/ARCHITECTURE.md](vscode/ARCHITECTURE.md).

The continuation's `TS-01` migration is verified: authored sources are strict
TypeScript, with separate CommonJS host and ESM browser outputs. Supervisor
checks passed for types, emitted modules/resources, npm package contents and
91 model/protocol/mocked lifecycle tests, including native fixture compatibility.
The implementation contains:

- A versioned observation stream, run/source identities and digests, roots,
  expression results and template provenance. Independent record/update/root/
  association limits and 16 MiB retained / 4 MiB pending encoded-record budgets
  report cumulative partial-data reasons without clipping accepted results.
- A bounded source activity archive, clickable recorded hints/hovers, a
  run-grouped tree, result selection and root/replay navigation.
- The adapter no longer advertises reverse execution or collects a reverse
  history. Legacy helper tests remain. Validate forward launch-to-position.
- Stop-scoped opaque frame/scope/memory handles, memory snapshots, typed summaries,
  alias links, source navigation, optional byte previews and selected-frame inline
  values. Synthesis provenance is separate from live VM frames.
- A separate immutable compiled-function document. Executed instruction history
  is separate and bounded; its current-instruction marker is paused-only.
- Lifecycle guards to discard late results from an expired stop. The extension
  no longer uses legacy inline-result events as retained source annotations.
  Rejected stepping requests recover their still-paused stop; saved-source and
  session-focus guards prevent stale source marks. Live inline values pin source
  provenance per compilation and reject saved edits before/after pending replies;
  successful same-pause VM edits refresh current inline/memory values.

Small internal Clang accessors inspect existing local/parameter blocks without
materializing inactive storage. Tool-owned callback registration now detaches
explicitly and handles either destruction order, including failed startup.
The expression evaluator exports only AST-independent scalar APValues from its
temporary compiler invocation. Earlier compiler-pass changes remain uncommitted.

## Verified, and what remains unverified

- Before migration, `npm test --prefix vscode`: **18 tests passed** (models, multi-TU source
  locations, archive limits, memory lifetimes/races, selected-frame values and wire request
  encoding).
- Devcontainer tooling lockfile installation was checked in `/tmp`; offline
  preparation/repeat preparation, strict Node/VS Code type resolution and
  conflicting-version preservation passed. Container configuration syntax
  passed. The image was not built. Local pinned tools are now present.
- Last completed `npm run check --prefix vscode && npm test --prefix vscode`: **passed**
  after the refactor/EXT-05/OBS-03 continuation, including both strict
  configurations, 48 TypeScript sources, 53 emitted modules,
  resource/import/boundary checks, 80 npm package files and **91 tests**. These
  checks do not prove VSCE, browser or real extension-host/adapter integration.
- Last independent standalone helper compilation: **41 tests passed** (17 replay,
  three stop handles, 11 observation storage, one UTF-16 column, five framing,
  four recorded-path), using checkout GoogleTest sources and existing LLVM archives.
  Before/after source hashes matched. Neither Clang nor its libraries were rebuilt.
- The refactor-first continuation preserved native baseline **40/40 tests**
  before OBS-03; extension baseline **70 tests** became **75** after structural
  changes and five added frame-cache cases, before source-revision fixes.
  Final checks above include subsequent behavior changes. Old snapshots and
  Inspection.cpp recipes are superseded by the final source lists/manifests.
- **29 backend JSON fixtures** parse and pass ten consumer compatibility cases;
  **13 DAP Python scripts** pass AST syntax parsing. `git diff --check` passed.
- Existing generated headers now permit warnings-as-errors syntax checks of
  native tool sources, including shared root/dispatch/disassembly wiring and
  the AST-dependent test translation units: **14 translation units passed**.
  Supervisor rechecked the authoritative manifest: **94 source hashes current,
  16 passing/stable checks**, including helper compile/run. Earlier missing/
  stale generated-header failures are historical, not a current excuse to build.
  **No complete native adapter compilation, compiler semantic parity or current
  native end-to-end execution is claimed.**
- Added but **not run**: `clang-tools-extra/test/clang-constexpr/inspection.test`
  and the new `root-steps.test`. They cover observations, live memory, compiled
  bytecode, rejected reverse requests, expired handles, edits and nested semantic
  root stepping. AST-dependent Observation/Evaluation/Expression tests are authored
  and syntax-checked; **12 AST-dependent unit cases** and DAP/lit regressions
  were not run against the changed native source.
- Existing adapter executables can be from an older implementation. Running them
  does not validate the new source. `/tmp/llvm2-replay-tests` is a previously
  compiled helper test binary; rerunning it cannot validate later helper edits.
- Earlier memory Chromium QA predates this migration. Current loader/DOM mocks
  and module/resource checks do not validate browser CSP/DOM or actual extension
  host execution. Current memory uses compact paused-only rows; compiled code
  remains a separate artifact.

Useful non-building checks:

```sh
npm test --prefix vscode
npm run check --prefix vscode
python3 -c 'import ast,pathlib; ast.parse(pathlib.Path("clang-tools-extra/test/clang-constexpr/Inputs/dap_inspection.py").read_text())'
git diff --check
```

Native helper tests may be compiled manually **only** against already available
LLVM archives and checkout GoogleTest dependencies. If these or generated headers are missing, report the gap
and continue with source/model work. Do not use a build target as a shortcut.

## Continuation plan: two workers

Use **at most two implementation workers concurrently**, one for the native
backend and one for the extension. A [supervisor](constexpr-todos/SUPERVISOR.md)
handles agreement and high-level integration/wiring; it is not a third
implementation lane. Do not split the extension
into independent editor, memory and bytecode workers, or the native backend into
independent observation/replay/memory workers: those changes share lifecycle and
interface decisions and should be made together.

| Worker | Task | Exclusive ownership |
| --- | --- | --- |
| Backend | [Native debugger correctness](constexpr-todos/backend.md) | `clang-tools-extra/clang-constexpr/`, its unit/lit tests and CMake wiring, and the existing related `clang/` patch surface |
| Extension | [TypeScript first, then editor and debugger experience](constexpr-todos/extension.md) | All of `vscode/`, including models, protocol wrappers, platform adapters, VS Code integration, assets, tests and manifest |

Actual compiler changes still require restraint and larger design changes still
require user confirmation. Neither worker may rebuild Clang. The backend may
work on source and standalone helpers while generated prerequisites are missing;
the extension may use fixtures/mocks without claiming real adapter validation.

### Cross-worker contract

Current inspection protocol v1, documented in
[PROTOCOL.md](clang-tools-extra/clang-constexpr/PROTOCOL.md), is the shared
baseline. The backend owns that document and native headers; the extension owns
its protocol types/validation and request client. Internal refactors on either
side can proceed independently. Before changing externally visible fields, meanings, versions,
IDs or request behavior, the proposing worker must record an exact proposal in
its status file and coordinate acceptance with the other worker/supervisor.
Do not change one end of the wire and assume the other will catch up.

The backend can publish agreed JSON fixtures under
`constexpr-todos/contracts/backend/`; it alone writes those files. The extension
reads them and records compatibility results in its own status file. It does not
edit backend fixtures or native sources. The supervisor resolves contract
changes before either worker depends on them.

### File-based progress and integration

- Backend owns [status/backend.md](constexpr-todos/status/backend.md).
- Extension owns [status/extension.md](constexpr-todos/status/extension.md).
- Supervisor owns this TODO, task-plan files, devcontainer configuration and
  [status/integration.md](constexpr-todos/status/integration.md).

Record changed files, checks/results, remaining issues and precise cross-worker
requests. Read the other worker's status but never edit it. The earlier six
lanes are consolidated into these two active tasks. All previous unfinished
work is carried into the combined task files.
Use request IDs and explicit file-release/return handoffs for supervisor wiring;
record what is ready, what depends on it and who may resume in the status files.
See [the supervisor instructions](constexpr-todos/SUPERVISOR.md).

### First extension milestone: TypeScript

The extension worker migrates all authored JavaScript (including webview code,
tests and scripts) to strict TypeScript **before** further extension refinement.
It owns types, discovered fixes, build/test/package wiring and documentation.
The supervisor reviews and integrates; this is not a deferred supervisor rewrite.
The backend can work independently against the existing wire contract.

The devcontainer image now preinstalls pinned TypeScript/tsserver and Node/VS Code
type declarations. Its post-create/default script prepares local extension
packages offline and does not configure or build Clang. See
[the devcontainer instructions](.devcontainer/README.md). The migration has
passed supervisor review (`TS-01`); the extension worker continues feature audits
and fixture compatibility checks without waiting on native build prerequisites.

## Supervisor queue after worker milestones

- [x] Review `TS-01`: strict types without suppressed errors, migrated tests,
  clean extension build, manifest and emitted webview resources.
- [x] Source/fixture audit of DAP wiring: replay
  unwind/restart, forced restore stops, filtered roots, diagnostics, requested
  occurrence identity, mutation guards, run identity and cancellation limits.
  Matching-adapter runtime verification remains open below.
- [x] Keep standard DAP current frames/variables distinct from compiler synthesis
  provenance; review next/out root-boundary policy and author integration tests.
- [x] Review the protocol against each consumer and the workers' agreed fixtures. Clarify
  observed root IDs vs opcode display IDs and partial-data indicators.
- [x] Review the two work streams together and verify activation/manifest/CMake
  wiring; each worker owns its side until the agreed integration point.
- [x] Check source annotations and trace decorations for dirty/changed documents,
  multi-session focus and active-frame changes. Trace coloring is historical,
  not live state or a coverage denominator.
- [x] Finish `EXT-05`: live-inline source provenance/version guards cover pending
  edit+save and later same-stop calls, including selected caller files. Supervisor
  reran the original reproductions; both are fixed. Owner retained all files.
- [x] Finish `OBS-03`: a new partial-data reason produces one metadata-only empty
  batch without accepted upserts. Native notification tests and running-client
  record-preservation fixture pass; repeated same-cap misses remain quiet.
- [x] Verify `EXT-06`: accepted run-modified events refresh same-pause inline and
  memory values without resurrecting resumed/old runs or changing code/history.
- [ ] Add extension-host/adapter integration checks only if a matching existing
  adapter and generated prerequisites are available. **Never rebuild Clang.**
- [ ] Split eventual upstream patches only after correctness review. Do not bundle
  speculative coverage format changes, cache mutation redesign or an unrelated
  UI/demo into compiler hooks.

## Important unresolved semantic issues from the compiler review

- Direct EvalEmitter root operations still lack individual bytecode stepping
  points. Do not pretend zero observed bytecodes means no compiler work.
- On 2026-12-19 the user approved VM-local edits. DAP cache writes were
  removed. Validate [the contract](clang-tools-extra/clang-constexpr/CACHE_MUTATION.md)
  with a matching rebuild. This supersedes earlier SEM-01 handoff notes.
- Callback lifetime now has private detach and an AST-owned registration token,
  with normal and failed-startup cleanup. Runtime failure-path/native tests remain
  unexecuted; this is not a public stable interpreter API.
- Memory has state-local allocators and TU-owned globals/code. A source root ID
  does not always identify a unique allocator lifetime when helpers reuse an
  emitter. Do not model host addresses as durable object identity.
- Coverage is still experimental source-span counting, not defensible region
  coverage and not llvm-cov input. See the [stock llvm-cov experiment](constexpr-todos/coverage.md).

The pre-existing untracked `.devcontainer/` was preserved and extended at the
user's request with pinned TypeScript tooling and an offline extension setup.
Its post-create command no longer configures LLVM. No container or Clang build
was run. Preserve other concurrent user edits.
