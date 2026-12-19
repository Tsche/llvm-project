# Extension subsystem boundaries

Authored code is strict TypeScript. The host is CommonJS, loaded through
`dist/src/extension/activate.js`. Browser modules are emitted separately as ESM
under `dist/browser/`. JavaScript and source maps are generated outputs only.

```text
src/
  core/                 Stores, memory/history models, lexical and trace analysis
  protocol/             Wire DTOs, validators, typed requests and webview messages
  platform/             Node filesystem-path and byte-decoding adapters
  extension/            VS Code integration only
    activate.ts         Registration and lifecycle routing
    debug/              Launch, adapter tracking and session transport binding
    editor/             Recorded activity, decorations and live inline values
    views/              Memory, execution history, compiled bytecode and costs
webview/
  common.ts             Checked DOM lookup and webview API declaration
  memory/               Browser memory UI, template and styles
  disassembly/          Browser execution UI, template and styles
  evaluations/          Browser evaluation graph, template and styles
scripts/                TypeScript verification and extension-only watch scripts
test/                  Core, protocol and mocked host tests
```

Both configurations enable `strict`, `noUncheckedIndexedAccess` and
`exactOptionalPropertyTypes`. `tsconfig.json` has ES2021 and Node/VS Code types;
`tsconfig.webview.json` has ES2021/DOM and no ambient Node or VS Code types.
Shared protocol modules compile into both output trees. They import neither
Node nor the editor. Browser modules use explicit `.js` resource imports.
Source maps embed their authored sources, including in packages.

The runtime minimum stays VS Code 1.75. Its
[remote host targets Node 16.14.2](https://github.com/microsoft/vscode/blob/1.75.0/remote/.yarnrc)
and [desktop targets Electron 19.1.9](https://github.com/microsoft/vscode/blob/1.75.0/.yarnrc).
The ES2021 target and host APIs used here fit that baseline (`randomUUID`,
`replaceAll`, `Array.at` and `node:` imports are available by Node 16.14).
Pinned `@types/vscode` matches 1.75. The optional newer `activeStackItem` API
is accessed through a checked structural adapter, with standard DAP `stackTrace`
as the fallback for compiled-code frame selection. Frame handles are opaque.
Development tests use Node 18's test runner; its version is not the host minimum.
No actual VS Code 1.75 extension-host execution is claimed by these checks.

`core/` has no VS Code imports. Observation and archive JSON enter as `unknown`
and are validated before storage. Source indexes are updated for both old and
new locations on every upsert. Restoration is bounded, preserves live runs,
and interrupts unfinished archived runs. Launch configuration copies and source
digests preserve replay provenance. Node path canonicalization and base64
conversion remain in `platform/`, so the current core memory model is not
advertised as directly browser portable.

`protocol/types.ts` defines DTOs; `inspection.ts`, `responses.ts` and
`webview.ts` validate external values. `client.ts` encodes typed commands and
validates responses from an injected `Promise<unknown>` transport. It checks
stop identity for memory and handles ordinary DAP scopes/variables/stackTrace.
Optional observation caps (including retained/pending JSON byte budgets) and
truncation reasons accumulate without changing
protocol v1. Accepted names/values remain complete in the model/archive; bounded
UI summaries carry ellipses and offer a user-triggered complete-result copy.
Unknown additive fields are ignored. Malformed replies cannot
become trusted merely by satisfying a compile-time interface.

`extension/debug/client.ts` is the only production caller of
`session.customRequest`. Its VS Code adapter converts Thenables to promises.
Host controllers own editor focus/cancellation and source rendering. The
editor-independent `core/liveValueFrames.ts` owns pause identities, frame request
sharing/retry and inline formatting. It keeps source fingerprints scoped to one
compilation, separate from stop-scoped VM values. Memory uses running,
paused and ended states; replacing a paused state invalidates pending requests
and edit dialogs. Resume removes frames, values and allocation data. A bytecode
reply must still match its stop, focused session and selected frame before a
compiled document is created. Compiled documents remain separate immutable
artifacts, bounded to 32 cached documents.

Recorded activity uses run/source provenance; it is never current VM state.
Paused source files suppress recorded hints/hovers in favor of live values.
One recorded hint per physical line opens its evaluation graph. The sidebar
follows source selection; explicit inspection opens the graph beside source.
`core/evaluationGraph.ts` owns source/canvas focus, bounded navigation history,
expansion/search state and recording identity. `core/evaluationTrace.ts` is the
retained topology index owned by the observation store. Begin/upsert/retention/
clear/restore update that index; ordinary dispatch appends a point and value-only
updates preserve its node. Chronological recorded VM depths establish observed
call nesting, while original wire parents remain in the accepted records.
Out-of-order or structurally changed points rebuild only their evaluation.

`core/evaluationRecall.ts` projects a complete indexed evaluation, compares its
prefix with a compatible completed trace and marks recalled work explicitly
historical. Confirming observations retain seeded node keys but use current-run
data/action targets. Divergence discards the prior continuation and folds earlier
work outside the current call path. Large/deep graphs use expandable folds under
a 512-node render budget; the retained topology is independent of that budget.
Archive restoration rebuilds the same index from observations. Partial running
history is checkpointed during recording and at stops. Transient stop markers
are not archived and cannot fabricate result values/checkpoints.

`core/evaluationNeighborhood.ts` supplies source/context nodes and optional
branch projection. Full evaluation views preserve individual trace occurrences;
the branch projection can group siblings without changing retained identities.
No C++ data dependencies or cache identities are inferred from source equality.
Identical template-context prefixes share provenance nodes within the run;
nested roots keep both context and recorded parent edges. A context trie avoids
duplicating whole stack descriptions in keys and does not invent cache identity.
`core/evaluationLayout.ts` provides a bounded, cycle-safe forest layout in either
direction; additional edges remain drawable without duplicating shared nodes.
The SVG browser canvas patches nodes/edges by stable keys, preserving untouched
DOM elements during incremental updates. It owns pan/zoom/fit, compact rendering
and keyboard interaction. Recorded VM depth has colored borders/accents and an
exact numeric badge; current-stop styling is independent from inspector focus
and expires on resume/end/session changes. Opcode depth is preserved; opcode
display evaluation IDs are not joined to observation evaluation IDs. Root/stop
source identities associate the active trace. Only the selected-node inspector
holds detailed metadata/actions.
`core/observationInsight.ts` explains requests using recorded template names,
root kinds and modes, and identifies unavailable semantic causes explicitly.
The browser receives bounded summaries through validated
`protocol/evaluationGraph.ts` messages. Full results, original launches and
source targets stay in the host; revision checks reject obsolete actions.
Hover previews use a separate whole-line decoration on already visible verified
source files; they do not open editors, scroll or change selection. Dirty/closed/
changed files are excluded. Leave, blur, source/view/record changes and disposal
clear previews; visibility changes also expire obsolete hover revisions. Click
reveals in the source editor's existing/preferred column, preserving the graph.
Direct copy/replay/source actions replace nested action/result pickers.
Replay rejects conflicting manifests and reuses the original launch. Inline
values scan C++ comments/quoted and raw strings and Unicode identifiers;
ambiguous duplicate locals are omitted instead of resolving lexical shadowing.
Live-inline calls capture the document version across DAP awaits and require a
matching native stop/root source digest or a saved document fingerprint pinned
at launch/run begin. Resume retains only path/digest provenance; run/session
end clears it. Caller frames use their own file fingerprint, never the unrelated
top frame's digest. A caller file opened later without a native digest or a run
pin is conservatively omitted. Edit/save, close, focus and frame changes cannot
repaint stale replies. Existing run modification events invalidate same-pause
inline/memory caches after successful writes, with run/pause guards; instruction
history and immutable compiled listings remain unchanged. These are live-source guards, not recorded observations.
Execution history is bounded to 5,000 rows per session and ten sessions. A
background batch cannot replace focused history, and its cursor requires a
matching dispatched source at the current stop. Actual resume/new stops expire
recovery tokens; a rejected resume request refreshes only its own still-paused
stop using request sequence and stop epoch guards. Native source marks require
matching digests, including after save. Imported cost traces have no source
digests: independent constexpr/time-trace revision guards suppress later edits
and disclose that the initial trace-generation revision is unverified. Browser
code validates host messages and uses DOM text APIs for display.
`views/webview.ts` loads static templates/styles from `webview/<component>` and
scripts from `dist/browser/webview/<component>`, with nonces, a content security
policy and local resource roots covering emitted module dependencies.

`npm test` builds only the extension and runs the emitted Node tests. `npm run
check` runs both strict checks/builds, checks emitted syntax/imports and module
boundaries, resolves the manifest entry point and resources, and inspects npm's
actual dry-run package file list. `package.json` uses one `files` allowlist for
runtime outputs and static assets,
excluding tests, scripts and dependencies. VSCE rejects a simultaneous
`.vscodeignore`; no second allowlist is supplied.
The npm package check does not produce or validate a VSIX with VSCE. The
[single-allowlist restriction](https://github.com/microsoft/vscode-vsce/blob/main/src/package.ts)
is checked locally; VSCE itself is not a prepared dependency.
Neither command builds Clang. Host mocks and browser fixtures do not establish
live extension-host/adapter integration; that needs an already matching adapter.
