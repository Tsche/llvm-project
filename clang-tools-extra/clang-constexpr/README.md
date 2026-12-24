# Clang constexpr tools

These tools observe Clang's bytecode constant interpreter without changing the
normal compilation command or trace policy inside Clang.

The implementation is experimental. The optional Clang library owns a conventional interpreter
loop built from Clang's generated dispatchers and shares evaluation-root
tracking across debugging, tracing, and coverage. Top-level operations executed
directly by EvalEmitter currently have evaluation boundaries but no individual
opcode stepping points. See [the implementation review](REVIEW.md) for the
architecture, remaining correctness issues, and proposed upstream sequence.

## Build and test

Both build options default to OFF. For a Clang build without clang-tools-extra,
enable only the observer library and its unit tests.

```sh
cmake -S llvm -B build -DCLANG_ENABLE_CONSTEXPR_TOOLING=ON -DCLANG_ENABLE_CONSTEXPR_TOOLS=OFF
ninja -C build clangConstexprTooling ClangConstexprToolingTests
build/tools/clang/unittests/ConstexprTooling/ClangConstexprToolingTests
```

With Clang and clang-tools-extra enabled, the tools option includes the
library automatically. Run both test binaries and the integration suite.

```sh
cmake -S llvm -B build -DCLANG_ENABLE_CONSTEXPR_TOOLS=ON
ninja -C build clang-constexpr-debug clang-constexpr-cov llvm-cov FileCheck ClangConstexprToolingTests ClangConstexprDAPTests
build/tools/clang/unittests/ConstexprTooling/ClangConstexprToolingTests
build/tools/clang/tools/extra/unittests/clang-constexpr/ClangConstexprDAPTests
build/bin/llvm-lit -sv clang-tools-extra/test/clang-constexpr
```

The [clangConstexprTooling archive](../../clang/lib/ConstexprTooling/CMakeLists.txt)
owns the second interpreter loop and stays outside clang-cpp. Its
[frontend](../../clang/include/clang/ConstexprTooling/Frontend.h) installs
one observer per translation unit. [Trace](debug/trace/TraceFrontend.cpp)
and [coverage](cov/ClangConstexprCov.cpp) use that interface directly.
Clang's bytecode dump and the debugger share the private
[instruction printer](../../clang/lib/AST/ByteCode/Disasm.h).
Only the debugger collects the serialized bytes for display.

The [standalone DAP adapter](debug/dap/DAP.cpp), [LLDB command](lldb/Command.cpp)
and [LLDB process plugin](../../lldb/source/Plugins/Process/Constexpr/ProcessConstexpr.cpp)
implement [DebugSession](../../clang/include/clang/ConstexprTooling/DebugSession.h).
The library owns evaluation nesting, template attribution, breakpoint matching,
stepping, frame construction, variable access and expression evaluation.
Callbacks run on the compiler thread. A client must finish using borrowed VM
handles before returning from a stop. DAP owns its transport, handles,
inspection events and replay requests.

## Native LLDB process

Build LLDB with the optional process plugin. This requires an in-tree Clang
build with the observer library and threads. The process plugin can be used
without clang-tools-extra. Enable the tools as well for the integration tests.

```sh
cmake -S llvm -B build -DLLVM_ENABLE_PROJECTS="clang;clang-tools-extra;lldb" -DCLANG_ENABLE_CONSTEXPR_TOOLS=ON -DLLDB_ENABLE_CONSTEXPR=ON
ninja -C build lldb
build/bin/lldb -x
```

Start in an empty LLDB session. The source path is the argument to LLDB's
standard process connection command. Compilation runs locally inside LLDB.
The plugin reads Clang flags from the target's run arguments and defaults
to C++20 for C++ files when the list is empty.

```text
settings set -- target.run-args "-std=c++20"
process connect -p constexpr clang-tools-extra/test/clang-constexpr/Inputs/breakpoint-steps.cpp
breakpoint set -f breakpoint-steps.cpp -l 5
continue
bt
frame variable
disassemble
gui
```

With curses enabled, use `s` and `n` for expression steps, `S` and `N` for
instruction steps, `f` to finish the current call and `c` to continue.
The CLI equivalents are `step`, `next`, `stepi`, `nexti`, `finish` and
`continue`. Try `frame select 1` to inspect the caller. The virtual PC
reported by `register read pc` in frame zero counts dispatched VM instructions.
It can stay unchanged across direct evaluation roots.

The compiler stops on entry. An evaluation root such as a static assertion
can have no pending bytecode or arguments. Continue to the function breakpoint
to see both. In the source pane, `i` toggles the instruction preview.
Plain `disassemble` prints the same window of up to eight instructions.
The arrow marks the pending opcode. Offsets are bytes from the start of the
function. The following rows are in layout order and may be skipped by a
branch. Expressions use Clang's AST printer. The window is available only
for the active VM frame.

The plugin binds unconditional source breakpoints to logical sites when set.
A resolved site means the VM will check the requested file and line.
Unexecuted code and cached results may never hit that site.
A logical site represents the requested line,
which can differ from the stopped expression. Use a full path for headers.
LLDB receives owned frame snapshots with initialized built-in integer
arguments and locals. The prototype does not implement a native expression
evaluator, memory reads, address-based disassembly or reverse execution. Use the
standalone DAP adapter for live edits and detailed VM inspection.
A compiler crash can terminate LLDB.

Run the native process test with

```sh
build/bin/llvm-lit -sv -Dconstexpr_lldb="$PWD/build/bin/lldb" -Dconstexpr_process=1 clang-tools-extra/test/clang-constexpr/lldb-process.test
```

## Standalone LLDB command module

Use the LLDB executable that matches the plugin's linked liblldb. Loading
two versions of liblldb into one process can crash during plugin registration.
The plugin requires Unix and threading. LLDB Python bindings are optional.

For an in-tree build with `lldb` in `LLVM_ENABLE_PROJECTS` and an empty
`CLANG_CONSTEXPR_LLDB_ROOT`, run the full integration suite and start LLDB with

```sh
ninja -C build lldb clang-constexpr-lldb
build/bin/llvm-lit -sv -Dconstexpr_lldb="$PWD/build/bin/lldb" clang-tools-extra/test/clang-constexpr
build/bin/lldb -o "plugin load $PWD/build/bin/clang-constexpr-lldb.so"
```

For an external LLDB, set `CLANG_CONSTEXPR_LLDB_ROOT` to the installation
prefix containing its SB headers and shared liblldb when configuring the
plugin. Use that installation's `bin/lldb` for both commands above.

Then try

```text
constexpr launch --break 5 clang-tools-extra/test/clang-constexpr/Inputs/breakpoint-steps.cpp -- -std=c++20
constexpr view both
constexpr break 1
constexpr continue
constexpr break
constexpr stepi
constexpr history
constexpr bt
constexpr locals
constexpr print n
constexpr continue
```

Without a breakpoint the session stops on entry. Repeat `--break LINE` for
multiple lines. `constexpr break [LINE ...]` replaces the source file's
breakpoints and an empty list clears them. Use `constexpr step`,
`constexpr next`, `constexpr out` or `constexpr quit`.

The terminal shows source by default. Change the automatic display for the
current session with `constexpr view source`, `constexpr view ir`,
`constexpr view both` or `constexpr view off`. Each command redraws the stop.
Use `constexpr source` or `constexpr ir` for a one-time display.

The source arrow marks the current line. Clang's AST printer renders the
stepping expression, which can span several instructions. The IR view shows
Clang constexpr VM bytecode with operands. It lists up to four recent
dispatches and marks the pending instruction with an arrow. Each row gives
the session instruction number, evaluation ID, function and the associated
AST expression when available. Some evaluation roots have no bytecode.

Use `constexpr stepi` to enter calls one instruction at a time or
`constexpr nexti` to step over calls. Breakpoints can interrupt both.
`constexpr step` and `constexpr next` return to expression stepping.
`constexpr history` shows the last 16 visible dispatches in execution order,
including after completion until the next launch or quit. A call appears
before its callee. Dispatch does not imply successful completion.

The module runs the compiler on a thread inside LLDB. Commands wait for
the next stop or completion. A compiler crash can terminate LLDB and
long-running evaluations currently block the command loop. This is a
command plugin. Native LLDB process commands, SBThread and lldb-dap
cannot inspect these frames yet. Use the standalone adapter for the full
IDE experience, including live edits, memory, disassembly and replay.

## `clang-constexpr-debug`

Trace a translation unit using a compilation database:

```console
clang-constexpr-debug --output=trace.json source.cpp
```

The output uses the Chrome Trace Event JSON format understood by Perfetto and
`chrome://tracing`. Its clock counts bytecode interpreter instructions rather
than wall time, so event durations show relative constexpr evaluation cost.

Arguments after `--` form a fixed compile command when no compilation database
is available.

Run the Debug Adapter Protocol endpoint:

```console
clang-constexpr-debug --dap
```

The adapter uses DAP's single-session `Content-Length` framed JSON transport on
stdin/stdout. This is the default external-adapter arrangement used by VS Code.
Its `launch` request accepts:

- `program`: source file to parse;
- `cwd`: compile working directory;
- `args`: Clang arguments, excluding the compiler executable and source file;
- `stopOnEntry`: whether to stop at the first constant-evaluation operation;
- `skipStandardLibrary`: whether steps skip Clang system headers;
- `skipTemplateInstantiations`: whether template roots and their dependent
  evaluation trees are ignored.

`stopOnEntry` is used only when no source breakpoints were configured; source
breakpoints take precedence.

A VS Code extension can contribute the executable directly:

```json
{
  "debuggers": [{
    "type": "clang-constexpr",
    "label": "Clang constexpr",
    "program": "./bin/clang-constexpr-debug",
    "args": ["--dap"],
    "languages": ["c", "cpp"]
  }]
}
```

The adapter currently supports source breakpoints (including function-entry
breakpoints), continue, step in, step over, step out, stack traces, scopes,
scalar local/parameter display, and mutation of live scalar variables. Values
entered by the user are parsed and constant-evaluated as C++ expressions using
snapshots of supported scalar variables in the frame. The helper does not
reconstruct the original lexical scope, aliases, local types or object identity.
Integer, floating and fixed-point watch results are supported; pointer and
aggregate results are rejected before the helper AST is destroyed. Assignments
with ambiguous live variable names are rejected. DAP `evaluate` powers the Debug
Console, hover, and Watch expressions; `completions` provides frame-variable
name completion. Live snapshots are ordinary locals in the evaluator helper,
so variables are not incorrectly forced to be declared `constexpr`.
Compiler diagnostics are reported as DAP `output` events. After sending
`exited` and `terminated`, the adapter remains available to answer final client
requests and exits cleanly when the client disconnects or closes the transport.
Evaluated branches, returned calls, recalled folds, and completed evaluations
produce a `clangConstexpr/inlineResult` event containing `source.path`,
one-based `line` and `column`, textual `value`, `kind`, and a display `label`.
The `transient` flag marks results produced for a template-dependent use site;
the adapter emits `clangConstexpr/clearInlineResults` with
`transientOnly: true` when that evaluation ends so clients can discard those
decorations without removing persistent results.
DAP stepping coalesces interpreter operations under their outermost spelled
source expression or statement and skips preparatory folds. The trace frontend
records each fold once, with its calls and individual operations nested below
it. Branch arms, switch cases, and short-circuit expressions form nested
control-flow slices; loop iterations share one enclosing loop slice. Required
evaluations do not replay folded work in the trace. Stack traces include a
synthetic evaluation-root frame for the active constant evaluation.
Its atomic boundary has only a read-only Evaluation scope. Sema synthesis
contexts are recorded provenance and are separate from live VM frames.

Versioned source observations, live memory and compiled function listings are
described in [the inspection protocol](PROTOCOL.md). Frame, scope and memory
handles expire on resume. Debugging runs forward. A fresh launch may seek
a recorded position by recompiling the translation unit. Reverse stepping
is disabled. Edits mark the run modified and affect live VM storage.
Clang may reuse an earlier cached value even if an edited call now returns a
different value. Start a fresh session to check the original program.
See [the mutation contract](CACHE_MUTATION.md).

Requests are serviced synchronously while stopped. Uninterrupted bytecode or
direct emitter work cannot currently be interrupted by a pause/terminate request.

Template-instantiation events are complete, non-zero-duration slices. Active
Sema instantiation contexts are preserved as nested trace stacks, and each
parent costs at least its own step plus the inclusive cost of its children.

## `clang-constexpr-cov`

Generate LCOV (the default) or gcov-compatible line output:

```console
clang-constexpr-cov --format=lcov --output=constexpr.info source.cpp
clang-constexpr-cov --format=gcov --output=source.cpp.gcov source.cpp
```

Coverage counts source-level evaluator operations. Preparatory folds contribute
only when a required evaluation recalls them. Template instantiations which do
not otherwise run the constant interpreter are counted at their point of
instantiation as well.

These counts are experimental: executed source spans and textual guesses at
executable lines do not yet define precise statement or region coverage. Use the separate
LLVM format for stock `llvm-cov` consumers.

### LLVM line coverage

```sh
build/bin/clang-constexpr-cov --format=llvm --output=build/example clang-tools-extra/test/clang-constexpr/llvm-coverage.cpp -- -std=c++20
build/bin/llvm-cov show build/example.o -instr-profile=build/example.profdata
build/bin/llvm-cov report build/example.o -instr-profile=build/example.profdata
build/bin/llvm-cov export build/example.o -instr-profile=build/example.profdata > build/example.json
```

Choose a fresh prefix. The producer writes a data-only little-endian ELF64
mapping object and an indexed profile. Keep the pair together and separate
from runtime profiles. The object contains no code to link or execute.

Each entered user bytecode function contributes its entry and the physical
expansion lines in its own file from its bytecode source map. A line has
one hit per function if reached, even in a loop. A mapped untaken line gets
zero. Actual preparatory execution counts when observed. A cache lookup
does not execute the cached instructions again. Multiple specializations
can contribute to the same line. The report excludes system functions,
unentered functions and direct EvalEmitter work. Its percentage describes
this mapped subset. It cannot measure whole-program or branch coverage.
A translation unit with no eligible functions alone produces an error.
