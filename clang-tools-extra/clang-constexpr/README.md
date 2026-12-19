# Clang constexpr tools

These tools observe Clang's bytecode constant interpreter without changing the
normal compilation command or trace policy inside Clang.

The implementation is experimental. The tool owns a conventional interpreter
loop built from Clang's generated dispatchers and shares evaluation-root
tracking across debugging, tracing, and coverage. Top-level operations executed
directly by EvalEmitter currently have evaluation boundaries but no individual
opcode stepping points. See [the implementation review](REVIEW.md) for the
architecture, remaining correctness issues, and proposed upstream sequence.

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
executable lines do not yet define precise statement or region coverage. The
LCOV and rendered gcov outputs are not inputs to `llvm-cov`. Native integration
requires coverage mappings and matching profile counts, or a supported reader;
see the coverage discussion in [the review](REVIEW.md#coverage-and-llvm-cov).
