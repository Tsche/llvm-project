# metadbg for VS Code

This extension connects VS Code to the `clang-constexpr-debug --dap` debug
adapter. Its strict TypeScript sources compile to a CommonJS extension host and
separate browser modules. It has no runtime npm dependencies; development
commands below build only the extension.

## Compiler tools

Enable `CLANG_ENABLE_CONSTEXPR_TOOLS` and follow the
[tool build instructions](../clang-tools-extra/clang-constexpr/README.md#build-and-test).
Set an absolute adapter path for a local build. Two commands use the saved
active file and `clang-constexpr.defaultArguments`.

- **Show Constexpr Line Coverage** runs the adjacent `clang-constexpr-cov`
  and `llvm-cov show`, opens the line report beside the editor and removes
  the temporary mapping and profile. Only entered bytecode functions contribute.
- **Launch Constexpr in LLDB** uses the backend selected by
  `clang-constexpr.lldbBackend`. For standard commands set it to `process`
  and point `clang-constexpr.lldbPath` at LLDB built with
  `LLDB_ENABLE_CONSTEXPR=ON`. Use `gui` for live source, arguments and a bytecode preview (toggle with `i`) or
  `step`, `next`, `bt` and `frame variable` at the prompt.
  The default `command` backend loads the `clang-constexpr-lldb.so`
  command plugin in an LLDB terminal. Use `constexpr view both` to show
  source and VM bytecode at every stop. Step by expression with `constexpr step`
  or by instruction with `constexpr stepi`. Use `constexpr history` to inspect
  recent instructions, `constexpr break 12` to set a breakpoint and
  `constexpr continue` to resume.
  Configure `clang-constexpr.lldbPath` and `clang-constexpr.lldbPluginPath`
  for a matching LLDB and plugin installation. VS Code breakpoints belong
  to the regular DAP session and are independent of this terminal.

## Setup

Use an already available `clang-constexpr-debug` executable matching the protocol
version documented here, and set `clang-constexpr.debugAdapterPath` to it. If the
binary is already on `PATH`, the default setting is sufficient. Extension build
and verification commands never build Clang.

Run **metadbg: Open Extension Settings**, or open VS Code Settings and search for
**metadbg: Debug Adapter Path**, or
put the path directly in your workspace's `.vscode/settings.json`:

```json
{
  "clang-constexpr.debugAdapterPath": "/absolute/path/to/build/bin/clang-constexpr-debug",
  "clang-constexpr.lldbPath": "/absolute/path/to/build/bin/lldb",
  "clang-constexpr.defaultArguments": ["-std=c++20"],
  "clang-constexpr.defaultStopOnEntry": true,
  "clang-constexpr.defaultSkipStandardLibrary": true
}
```

For an LLVM build directory inside the workspace, this also works:

```json
{
  "clang-constexpr.debugAdapterPath": "${workspaceFolder}/build/bin/clang-constexpr-debug"
}
```

The value may instead be the executable name when the directory containing it
is on the environment `PATH` inherited by VS Code. Restart VS Code if you add
the build directory to `PATH` after VS Code is already running.

For extension development, open this directory in VS Code and start an
Extension Development Host after running `npm run build`. The emitted entry point
is `dist/src/extension/activate.js`; see the development commands below. The
prepared container already provides the pinned dependencies.

## Start a session

Open a saved C or C++ file and run **metadbg: Debug Current C/C++
File**, or add a launch configuration:

```json
{
  "version": "0.2.0",
  "configurations": [
    {
      "type": "clang-constexpr",
      "request": "launch",
      "name": "Debug constexpr",
      "program": "${file}",
      "cwd": "${workspaceFolder}",
      "args": ["-std=c++23", "-I${workspaceFolder}/include"],
      "stopOnEntry": true,
      "skipStandardLibrary": true,
      "skipTemplateInstantiations": false,
      "stepGranularity": "expression"
    }
  ]
}
```

`program` is the source file to parse, not the adapter executable. `args` are
Clang arguments excluding the compiler executable and source filename. Use
`cwd` as the base directory for relative include paths and other compiler
arguments. The current-file command adds `-std=c++20` for C++ when
`clang-constexpr.defaultArguments` is empty; an explicit launch configuration
uses its `args` exactly as written.

Set `skipStandardLibrary` to `true` to make stepping treat Clang system-header
code as step-over. Explicit breakpoints in system headers are still honored.
For generated current-file configurations, the default is controlled by
`clang-constexpr.defaultSkipStandardLibrary`.

Set `skipTemplateInstantiations` to `true` to omit template instantiations as
evaluation roots and skip the dependent evaluation trees they trigger. The
generated-configuration default is controlled by
`clang-constexpr.defaultSkipTemplateInstantiations`.

To select a different adapter for one configuration, add:

```json
"debugAdapterPath": "/path/to/clang-constexpr-debug"
```

Relative adapter paths are resolved from the workspace folder. The setting also
accepts `${workspaceFolder}`, `${env:NAME}`, and a leading `~`.

## Logs

Run **metadbg: Show Debugger Logs**, or select **metadbg: Open Extension Settings**
to configure the extension. You can also run **metadbg: Show Debugger Logs**, or select **Clang Constexpr
Debugger** in the Output panel. The channel records configuration resolution,
the adapter command and working directory, session lifecycle, process errors,
exit status, and compiler diagnostics reported by the adapter.

Set `clang-constexpr.trace` to `messages` for DAP request/response summaries, or
to `verbose` for full protocol payloads. Verbose payloads can include source
paths and variable values.

To inspect arguments and locals, either leave `defaultStopOnEntry` enabled or
set a source breakpoint on a constant-evaluated statement. With stop-on-entry
disabled and no matching breakpoint, evaluation runs to completion without a
stopped frame for VS Code to inspect. Successful completion without hitting a
breakpoint is reported as an informational notification rather than a transport
error.

## Supported debugging features

The current adapter supports source breakpoints, continue, step in, step over,
step out, call stacks, scopes, and scalar locals/parameters. A breakpoint on a
constexpr function's header stops at the first executable statement every time
that function is entered, including recursive calls. Template instantiations
which run no constexpr bytecode are also debugger-visible at their point of
instantiation.

While stopped, type C++ expressions directly into the Debug Console or add them
to Watch. The evaluator includes the debugged translation unit and places
snapshots of the selected frame's live variables in scope. Those snapshots are
ordinary variables in a constant-evaluated helper, not artificially declared
`constexpr`. Basic Debug Console completion lists the frame's locals and
arguments. The current watch evaluator exports scalar results; pointer or
aggregate results backed by its temporary AST fail explicitly.

Expression evaluation uses snapshots while compiling the entered expression.
**Set Value**, and simple assignments entered in the Debug Console such as
`n = 4`, write the resulting primitive value back to the stopped interpreter
frame. Invalid expressions are reported without ending the debug session.
Locals and arguments expose DAP memory references. **Constexpr Memory** is a
live, paused-state view. It separates frame storage, the operand stack, and
state-local dynamic allocations. Expand a typed row for pointer links,
declaration/allocation-site navigation, editing supported operands, and optional
bounded interpreter-byte previews. The view clears on resume and termination;
its addresses and links are valid only for the current stop. Deleted storage is
identified explicitly and its byte payload is never read.

The editor's live inline values read ordinary DAP scopes for the selected stack
frame. They are limited to the stopped statement and expire on resume. Saved
edits also suppress old values: the source must match an available compiler
digest or its saved revision at launch. Caller files without source provenance
are omitted. Enable
VS Code's **Debug: Inline Values** setting (`auto` or `on`) to display them.

`stepGranularity` selects `expression` (the default) or `opcode`. Expression
stepping groups the bytecode for each outermost spelled C++ expression into one
step. Opcode stepping stops for every interpreter instruction. Open the
**Constexpr Disassembly** view in the Run and Debug sidebar to see opcode names,
raw hexadecimal instruction/operand bytes below their decoded form,
evaluation IDs and decimal step counters, alternating expression-group
backgrounds, results that can be serialized, and the moving instruction
cursor for a matching dispatched instruction while paused. The listing retains
the latest 5,000 executed rows per retained session, with at most ten sessions.
Its status identifies the run; background batches do not replace the focused
session. Hover an opcode to highlight its source expression when its digest
matches the saved document. Opcodes run for a
Debug Console or Watch expression are included with a distinct debugger
background; these synthetic evaluations may not have a source range. The
bytes are controlled by a checkbox and the table columns are resizable. Step
granularity and presentation are separate controls: logical presentation emits
one row per Expr/Decl group, while bytecode presentation emits each opcode.
Control-flow opcodes use the controlling expression range (for example, an
`if` condition) rather than printing the complete statement and its body.
The command palette also provides **metadbg: Toggle Expression/Opcode
Stepping**.
While stopped, the root source range of the current evaluation is highlighted
independently from the current statement and opcode-hover range. Root marks
follow the focused debug session and require a matching source digest. Saved
edits suppress old positions. Live inline values ignore comments and string
literals, accept Unicode identifiers, and omit ambiguous same-named locals.

This does not affect the separate full-trace output. Call stacks end in a
evaluation-root frame. A dependent evaluation adopts the template
instantiation that required it as its real root, whose source is the point of
instantiation. Select that frame to inspect the evaluation kind and requirement
location.

The adapter runs one debug session per process. The extension always invokes
it with exactly `--dap` and communicates over standard input/output.

## Explore recorded compiler activity

An updated adapter advertises inspection protocol v1. After running a TU,
underlined source ranges, compact **observed** hints and source hovers expose
recorded results. The **Evaluation graph** in the Debug sidebar follows your
source selection. Click a hint or use **Inspect Constant Evaluations Here** to
open the graph beside your code.

The graph retains the complete recorded evaluation, including its observed call
nesting and template context. It is restored from history and extended as new
observations arrive. **Follow evaluation** tracks the current root and breakpoint;
turn it off to inspect another evaluation while recording continues.

A compatible completed evaluation can supply the initial graph for a new run.
Long-dashed nodes and “previous” values are historical work which this run has
not observed yet. Matching observations confirm those nodes in place. If the
observed prefix differs, the old continuation is removed, earlier work folds
behind an expandable summary, and the actual continuation grows incrementally.
The root and the current call path stay available. No prior result is promoted
to a current result merely because its source matches.

Node borders/accents and **dN** badges show recorded VM stack depth; **▶** marks
the current stop and clears on resume. The inspector shows the selected result
and why it was requested, including named template instantiations when recorded.
Hover a node to highlight its verified source line without moving the cursor or
scrolling. Click to select the recording and reveal source in its editor column.
The surrounding graph stays visible while one inspector shows result and cause.

Expand/collapse branches directly on their nodes; **+N** reveals additional
recorded work in place. **Overview** unfolds the retained evaluation, and search
finds work beyond the visible fold while keeping its known request paths.
Pan by dragging the background or scrolling, zoom with **+**/**−** or Ctrl+wheel,
and use **Fit**, **Root**, **Back** or **Center selected evaluation** to navigate.
Centering changes the camera, preserving the evaluation graph. The two arrow
controls choose left-to-right or top-to-bottom layout. Large evaluations use
expandable folds within a 512-node render budget; the full trace stays retained
under the archive's observation limits. Arrows represent recorded requests,
observed depth nesting and template context;
the adapter does not provide a complete C++ data-dependency graph.
See [graph design and Templight/Templar notes](EVALUATION_GRAPHS.md) for the model
and the distinction between occurrences, grouped observations and explicit reuse.

Repeated occurrences use previous/next controls with a distinct-result count,
instead of a dropdown of every observation. Each occurrence retains its own
TU/run and original replay checkpoint. Source links, **Copy result** and
**Debug occurrence** act directly on the selected recording. Missing
semantic reasons and partial recordings are identified explicitly.

Source annotations require matching digests and disappear for unsaved or changed
text. The same header location can retain differing observations from multiple
TUs. This is historical compiler activity, not a display of current stack values.
Recorded hints are suppressed in the paused source file so live values take
priority. History is bounded and saved in the extension's workspace storage;
**Clear Evaluation History** removes it.

**Inspect Paused Function’s Compiled Bytecode** opens a separate code document
for the current frame's compiled function, including unexecuted branches. It is
a compilation artifact tied to that run and does not contain stack/heap values.

## Forward debugging

Step Back and Reverse Continue are disabled. Opening a recorded position
starts a fresh compilation with the original arguments. It cannot restore edits
or recreate arbitrary interpreter state.

The wire contract is documented in
[PROTOCOL.md](../clang-tools-extra/clang-constexpr/PROTOCOL.md); architecture,
verified memory lifetimes and remaining limitations are in [REVIEW.md](REVIEW.md).

## Constexpr cost traces

Run **metadbg: Generate Clang Traces** while a saved C or C++ file is
active. Choose the constexpr output JSON file; the extension emits a pair:

```text
clang-constexpr-debug --output=<name>.constexpr-trace.json <source> -- \
  <defaultArguments> -ftime-trace=<name>.ftime-trace.json \
  -ftime-trace-granularity=0 -ftime-trace-verbose
```

Both completed traces are loaded into the editor and, by default, opened in
[speedscope](https://www.speedscope.app/). Install its command-line launcher
with `npm install -g speedscope`, or set `clang-constexpr.speedscopePath` to the
executable. To inspect traces generated elsewhere, run **metadbg: Open
Clang Trace(s)** and select either or both JSON files.

A continuous green-to-red bar is placed before each source line with attributed
cost. Hover it for total and folded step counts, line/evaluation averages,
maximum stack depth, compiler wall time, and expression statistics. Repeated
expressions show their occurrence count and min/average/max cost. Header paths
correlate the two traces, and direct `#include` lines show frontend time plus
constexpr work in the included header tree.

Colors use averages by default; set `clang-constexpr.traceCostAggregation` to
`total` to use totals. Choose steps, maximum depth, or compiler time with
`clang-constexpr.traceColorMetric`. Each hover explicitly states the value used
for its color. The step, depth, and compiler-time green/red thresholds are all
configurable.

Trace summaries associate fold observations and recall operations by source
range. These matches do not establish cache identity or prove which folded value
was reused. `clang-constexpr.traceFoldRecallWeight: reevaluate` applies the matched
fold step count to each recall as an exploratory weight; `once` uses the recorded
step weight. Neither measures hypothetical re-execution or cache savings.

Long recorded values use compact summaries; **Copy result** in the graph
preserves access to the full accepted result. Data
omitted by observation limits is marked partial, including retained/batch result
byte limits when the adapter reports them.

## Source layout and checks

See [ARCHITECTURE.md](ARCHITECTURE.md) for subsystem boundaries. Reusable models
live under `src/core`, wire handling under `src/protocol`, Node adapters under
`src/platform`, and VS Code integration under `src/extension`. Browser assets
are grouped by component under `webview`.

All authored code is strict TypeScript. The prepared devcontainer provides
pinned TypeScript 5.8.3, Node 18 declarations and VS Code 1.75 declarations in
local `node_modules`; no installation is needed there. Outside that environment,
run `npm ci` using `package-lock.json`. Development checks require Node 18+;
the extension's runtime minimum remains VS Code 1.75 / Node 16.14.

```sh
npm run typecheck # Strict host and browser checks
npm run build     # Emit extension CommonJS, browser ESM and embedded-source maps
npm run watch     # Watch both configurations
npm test          # Build and run model/protocol/mocked-controller tests
npm run check     # Check types, emitted imports, assets and npm package contents
npm run clean     # Remove outputs listed by the TypeScript configurations
```

`package.json` loads `dist/src/extension/activate.js`; build before launching the
extension development host. Browser templates/styles stay under `webview/`,
while the loader uses emitted scripts under `dist/browser/webview/`. Both runtime
module trees are included by the package manifest files allowlist; generated output is
ignored by Git. Packaging checks inspect npm's dry-run file list, not a VSCE-built
VSIX. These commands build only extension assets and never build Clang.
Tests use editor mocks; matching live-adapter integration remains a separate
check. On older VS Code hosts, compiled-bytecode inspection uses the top DAP
frame when a selected-stack-frame API is unavailable.
