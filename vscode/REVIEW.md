# VS Code review and refinement

The original extension combined launch resolution, DAP tracking, inline results,
trace analysis, subprocesses and activation in a single 1,200-line entry point.
Results were keyed mostly by source line, so later observations replaced older
ones and header results lost TU provenance. Transient result-clear events were
not consumed. The extension now uses only the versioned observation stream for
recorded source annotations; unscoped legacy inline events are ignored. The memory view flattened locals, operand values and allocations
into one wide byte table, without an explicit stopped-state contract. The
execution listing could grow without bound and lose asynchronously arriving
results before its rows rendered.

## Interaction model

The editor explains compiler activity. Recorded results appear as compact,
clickable hints and source hovers. They distinguish repeated results, TU runs,
source digests and evaluation provenance. A focused graph follows source
selection and opens beside the code when inspecting a hint. It shows the
selected result and requesting template/root in one inspector beside a compact
SVG graph. Nodes expand/collapse in place, with overview, full-run search,
pan/zoom/fit and two layout directions. Hover highlights verified source without
navigation; click moves to source in its own editor column. Selecting a visible
node keeps the graph context. A retained incremental evaluation index restores
whole historical graphs. Compatible completed work seeds a new evaluation as
explicitly historical structure, and matching observations confirm nodes in
place. Divergent prefixes fold earlier work and discard the old continuation.
Stops follow the current evaluation root/source and recorded depth; colors and
depth badges show call nesting, with a distinct paused-only marker. Large graphs
have expandable folds under a 512-node render budget. Current stop markers are
transient; no prior result becomes current just because its source matches.
Repeated occurrences use previous/next navigation and distinct-result counts.
Source, copy and replay actions are direct. Root explanations name recorded
instantiations and identify missing causes rather than rephrasing “required.”
Edges describe recorded requests/context, not inferred C++ data dependencies.
This is recorded compilation
activity, not an assertion that a runtime variable currently has that value.

While paused, the normal DAP current instruction, call stack, scopes, watches,
step controls and variable editing remain the main debugger interface. A
standard InlineValuesProvider reads the selected frame's DAP scopes and renders
values for the stopped statement. Recorded result hints are suppressed in the
paused source file to keep current values prominent. These live values and
memory disappear on resume/exit/termination; late asynchronous responses cannot
restore expired state. The provider rechecks document version after DAP awaits
and verifies the selected file against native stop/root digests or launch-time
source fingerprints. Saved edits cannot re-enable old VM values. Frames in
other files require their own fingerprint; unverified files are omitted. The
frame-cache/presentation model is separate from the VS Code controller. Inline
values honor VS Code's Debug: Inline Values setting.

Compiled bytecode is a separate immutable code document with TU/run provenance.
It does not share a mode switch with executed instructions, and includes
unexecuted branches. Execution history retains the latest 5,000 rows per session,
with at most ten sessions. Background streams stay separate from the focused
session. A current-instruction marker requires a paused stop matching the
recorded instruction source; atomic roots without bytecode have no marker. No live
frames, stack or allocation values are stored in the source archive.

Memory is an inspection aid while paused: frame-owned locals/arguments, operand
stack, and dynamic allocations are separate regions. Compact expandable rows
show typed summaries first. Pointer links, source/declaration navigation,
initialization/lifetime state and optional bounded host-byte details are
secondary. Editing an operand verifies the stop token before and after the
input dialog. Address reuse does not imply persistent heap identity.

Backward stepping is re-execution to a validated checkpoint, exposed through
DAP stepBack/reverseContinue. It restores an earlier position in a fresh
interpreter execution, not a historical mutable memory snapshot. Source changes,
observed divergence, debugger mutations and history limits have explicit failure
paths. End-to-end latency and behavior still require an updated adapter build.

## Source organization

All authored sources, browser modules, tests and tooling are strict TypeScript.
Host CommonJS and browser ESM are emitted separately with source maps.
The current subsystem layout is documented in [ARCHITECTURE.md](ARCHITECTURE.md).

- `src/extension/activate.ts`: registration and event routing.
- `src/extension/debug/`: launch/configuration, adapter lifecycle and the session
  transport binding.
- `src/protocol/`: inspection schema/validation and the editor-independent
  debugger request client. View controllers do not construct wire requests.
- `src/core/`: observation storage, memory models and trace analysis.
- `src/platform/`: Node path and base64 adapters used by the reusable code.
- `src/extension/editor/`: source hints, hovers, navigation, recorded activity,
  current-root decorations and stop-scoped selected-frame values.
- `src/extension/views/`: paused memory, execution history, compiled-code
  documents, trace generation and the shared webview host loader.
- `webview/memory/`, `webview/disassembly/` and `webview/evaluations/`:
  browser-only rendering assets.
- `test/core/`, `test/protocol/` and `test/extension/`: tests along the same
  boundaries.

The compiler-side protocol is documented in
[PROTOCOL.md](../clang-tools-extra/clang-constexpr/PROTOCOL.md). The new indexing,
replay and memory serialization live in tool-owned modules. The additional core
Clang change in this pass is a narrow accessor for already-initialized local
storage; memory inspection no longer constructs inactive local blocks.

## Interpreter memory lifetimes, verified against this tree

`InterpState` lazily owns its DynamicAllocator and scratch allocator. Ordinary
root evaluator entry points create a new state; a nested evaluator state has a
separate dynamic allocator. Function calls within one state share its allocator.
A reused emitter can perform more than one helper-root operation with the same
state, so a debugger root ID is not a universal allocator-lifetime identity.

The interpreter Context shares an operand stack and frame allocator across
invocations. Frame storage is reused. Program owns compiled functions and
materialized globals for the TU. These TU objects do not reset with every
semantic evaluation. State-local dead blocks and deleted dynamic allocations
can remain physically retained while interpreter pointers require them; a dead
entry is not a live C++ object.

`DynamicAllocator::deallocate` moves deleted blocks to its dead list when
pointers remain; later allocation garbage-collects entries without pointers.
`cleanup` destroys remaining allocation storage and removes interpreter pointer
links. `InterpState::maybeDiagnoseDanglingAllocations`, reached through the
interpreter's allocation check, diagnoses live allocations left at the end of
C++20+ evaluation. There is no persistent, program-wide dynamic heap here.

These facts require stop-scoped object IDs. Host addresses and serialized
interpreter representations must not be presented as target ABI addresses,
stable cross-evaluation objects or snapshots that can be resurrected.

## Limits and outstanding work

The archive retains at most 20 runs, 50,000 records per run and 100,000 records
in total (older runs are evicted). It represents reported observations,
not every action Sema can perform. Missing EvalEmitter operation points remain a
compiler-tool limitation. Source hovers and annotations require matching digests;
recorded results from unchanged headers can legitimately differ across TUs.

The cache-repair semantics identified in the compiler review remain a separate
backend/supervisor design issue. Follow the current native status and proposal
for the expression evaluator safety work; these extension checks do not execute it. Live aggregate expansion, arbitrary
function lookup outside a paused frame, and large-run indexing/virtualization
need further work. No native coverage percentages are inferred from observations.

Tests cover repeated/moved header locations, TU identity, provenance cycles,
corrupt archives, UTF-16 ranges, source-derived protocol fixtures, memory
lifetimes, expired-stop/edit-dialog/rejected-resume races, selected-frame values,
Unicode lexical matching, bounded execution history and source-revision guards.
Chromium fixture QA exercises the current evaluation renderer's CSP/imports,
connectors, direct actions and wide/narrow layouts. Earlier browser QA covered
the pre-migration memory renderer. Neither validates the DAP execution backend.
Full adapter/extension testing requires generated Clang
headers and an updated adapter; Clang has not been rebuilt in this task.

The Monaco demo is deliberately out of this tree. A future Monaco client should
consume the same protocol/model through its own editor adapter, with the same
separation between source observations, compiled artifacts and paused state.
