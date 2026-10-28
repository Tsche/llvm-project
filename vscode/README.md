# metadbg for VS Code

This extension connects VS Code to the `clang-constexpr-debug --dap` debug
adapter. It is intentionally written as plain CommonJS with no runtime package
dependencies and no compilation step.

## Setup

Build `clang-constexpr-debug` as part of LLVM outside this extension, then set
`clang-constexpr.debugAdapterPath` to the resulting executable. If the binary
is already on `PATH`, the default setting is sufficient.

Run **metadbg: Open Extension Settings**, or open VS Code Settings and search for
**metadbg: Debug Adapter Path**, or
put the path directly in your workspace's `.vscode/settings.json`:

```json
{
  "clang-constexpr.debugAdapterPath": "/absolute/path/to/build/bin/clang-constexpr-debug",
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
Extension Development Host. The extension entry point is `extension.js`; there
is no npm install or extension build step.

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
arguments.

Expression evaluation uses snapshots while compiling the entered expression.
**Set Value**, and simple assignments entered in the Debug Console such as
`n = 4`, write the resulting primitive value back to the stopped interpreter
frame. Invalid expressions are reported without ending the debug session.
Locals and arguments expose DAP memory references. The **Constexpr Memory**
view retains local/argument backing blocks and also snapshots the complete
interpreter operand stack at every stop, showing typed values, VM
representation bytes, and addresses. Double-click a
writable numeric stack slot to replace it with a constant expression. Pointer
and allocator-backed representations remain read-only to avoid corrupting VM
ownership. Live `new`, `new[]`, and `operator new` blocks appear separately in
the heap color; blocks retained after `delete` by outstanding interpreter
pointers use the freed color.

`stepGranularity` selects `expression` (the default) or `opcode`. Expression
stepping groups the bytecode for each outermost spelled C++ expression into one
step. Opcode stepping stops for every interpreter instruction. Open the
**Constexpr Disassembly** view in the Run and Debug sidebar to see opcode names,
raw hexadecimal instruction/operand bytes below their decoded form,
evaluation IDs and decimal step counters, alternating expression-group
backgrounds, results that can be serialized, and the moving instruction
cursor. Hover an opcode to highlight its source expression. Opcodes run for a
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
independently from the current statement and opcode-hover range.

This does not affect the separate full-trace output. Call stacks end in a
evaluation-root frame. A dependent evaluation adopts the template
instantiation that required it as its real root, whose source is the point of
instantiation. Select that frame to inspect the evaluation kind and requirement
location.

The adapter runs one debug session per process. The extension always invokes
it with exactly `--dap` and communicates over standard input/output.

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

Fold computations are costed once even when the value is recalled many times;
hovers show both the fold count and recall count. Set
`clang-constexpr.traceFoldRecallWeight` to `reevaluate` to color recalls as if
the original expression had run again, or leave it at `once` to color the
actual cached execution cost.
