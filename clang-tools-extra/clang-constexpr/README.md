# Clang constexpr tools

These tools observe Clang's bytecode constant interpreter without changing the
normal compilation command or trace policy inside Clang.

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
entered by the user are parsed and constant-evaluated as C++ expressions with
the other live variables in the frame in scope. DAP `evaluate` powers the Debug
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
