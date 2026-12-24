# Constexpr debugger review

This reviews the implementation in `03b5cc99de50` and records the first
refinement pass. VS Code is outside this pass. The changes described as
implemented below are working-tree changes, not additional commits.

## Assessment

Keep the tool-owned, conventional interpreter loop. It already uses Clang's
generated dispatchers and opcode implementations instead of maintaining a
second implementation of constant-evaluation semantics. The main problem is
the layer above that loop: evaluations, template synthesis, cached results,
and source presentation have become intertwined and were handled differently
by each frontend.

The original compiler delta is relatively small: 11 files, 126 added lines
and 16 removed lines after the rebase. Small line count alone is not enough:
the EvalEmitter entry points and interpreter dispatch code are active upstream
development areas. Keep debugging policy out of those files.

This is an experimental debugger with useful functionality, not yet an
upstream-ready coverage implementation or a complete source-level evaluator.

## What the original patch implements

### Compiler integration

`Context.h` adds one optional synchronous callback channel, with an opaque
tool-owned state pointer. Events announce evaluation start/end or ask the
tool to execute bytecode. Ordinary compilation has no frontend-specific
debugging policy and retains its existing dispatch selection.

`EvalEmitter` announces entry and exit for expression evaluation, variable
initialization, destruction, and pointer-result evaluation. The end callback
borrows the APValue before the result moves back to the caller. Other entry
paths, including potential-constant checks and substitution helpers, are not
all wrapped in these notifications.

`Interpret` delegates to the callback after setting the function's initial PC.
`BCP` is exported so the tool's generated dispatcher can reuse the speculative
execution implementation. The initial patch did not delegate BCP's *inner*
dispatch loop, so part of speculative execution was invisible to the tool.

Stack and allocation visitors expose interpreter storage for inspection.
`peekType` supports safe decoding of operand values. A signed arbitrary-width
integer stack tag is corrected independently of the debugger hooks. TableGen
adds opcode-name cases for tool output.

### Tool execution and inspection

`lib/Interpreter.cpp` instantiates `GET_INTERPFN_DISPATCHERS` with
`USE_TAILCALLS=0`. Both dispatchers use the same private
`InterpControlFlow.h` jump helpers and termination predicate. The tool
surrounds each dispatch with before/after observations.
Calls can recursively enter this loop through Clang's normal `Interpret`.
The recursion is real host recursion; this is not a flattened VM scheduler.

`lib/Debug.cpp` translates VM state into points, evaluations, stop callbacks,
frame variables, stack values, and allocation descriptions. Step-over/out
compare VM depths. It also guesses which opcodes produce useful scalar
results for inline display.

`lib/Expression.cpp` creates a separate compiler invocation, includes the
original main file, snapshots supported scalar locals, and evaluates an
expression in a generated constexpr function. This is a useful restricted
expression evaluator. It does not recreate the original lexical environment,
overload context, local types, aliases, `this`, or object identity. Re-including
the file can also repeat unrelated constant evaluations and diagnostics.
Results tied to the temporary AST must not escape as live references into
the original program.

### Roots and stacks

There are three different relationships:

1. An evaluation root: why Clang requested a constant value or destruction.
2. VM calls: functions executing *inside* that evaluation's InterpState.
3. Sema synthesis context: templates, default arguments, constraints, etc.
   explaining why evaluation was requested at this point.

The original DAP implementation combines a synthetic root frame, InterpFrame
caller links, and snapshots of Sema's synthesis stack. The bottom VM frame is
usually hidden. Template contexts sometimes substitute for the synthetic
root. Those contexts explain provenance; they do not have ordinary runtime
locals and should not be presented as interchangeable with VM frames.

`Instantiation.cpp` observes AST mutations, captures the active synthesis
stack, and uses source ranges plus walks over template patterns to recover
dependency information. This avoids compiler policy changes, but some results
are heuristic. It scans accumulated specializations/declarations and can
traverse patterns repeatedly. Source containment cannot establish semantic
ownership in every macro, specialization, or reused-pattern case.

DAP and tracing also walk AST parents to recover outer expressions,
`static_assert` declarations, and template-related roots. Parent maps can be
incomplete while Sema is building the AST. DAP therefore sometimes scans the
translation unit by source range. That is useful fallback presentation, not a
reliable source of execution identity. DAP also treats diagnostic availability
as a fallback signal for `static_assert` labeling; other required evaluations
can have diagnostics too. Existing DAP tests depend on that fallback because
the declaration may not yet exist at evaluation time. It needs an explicit
root classification design rather than simply removing the fallback.

### Frontends

The debugger executable supports DAP and Chrome trace output. DAP provides
stepping, line breakpoints, variables, scalar mutation, expression evaluation,
completions, opcode streams, and interpreter-memory inspection. Many custom
events support inline results and the existing extension.

Tracing records evaluations and operations, reconstructs function and control
regions, and aggregates template-instantiation slices. Its displayed clock is
not wall time. Fold suppression and synthetic minimum-duration slices also
mean it is not simply the unmodified global instruction counter.

The coverage executable reuses the debug interpreter, records points, matches
preparatory folds, and writes LCOV or already-rendered gcov-like text. It also
counts template-instantiation sites. It is a separate consumer rather than
coverage instrumentation in the production compiler.

## Implemented in this refinement

- Active debug roots are keyed by the live InterpState, not its EvalID.
  EvalID serves object-lifetime bookkeeping and is reused by some entry
  points. Debug roots have unique IDs and explicit visible parent IDs.
- End events preserve the begin event's kind, mode, diagnostic availability,
  required-at location, and parent. Previously these fields were reset to
  defaults or reconstructed differently at exit.
- `EvaluationTracker` supplies common root/template attribution and
  preparatory-evaluation classification to DAP, tracing, and coverage.
  Template provenance remains separate from VM frames. Frontends retain their
  deliberate visibility choices and source-rendering rules.
- Recorded fold-path comparison is shared, checks AST identity and bounds,
  and compares relative depth. Coverage deduplication also checks the result,
  as tracing already did. Matching a path is explicitly a presentation
  heuristic; it does not authorize changing evaluation or prove cache reuse.
- Coverage tracks multiple active roots instead of asserting that evaluations
  cannot overlap. This does not claim to solve its counting semantics.
- BCP's speculative dispatch delegates to the tool at the existing PC. It
  retains Clang's diagnostic suppression, failure handling, and cleanup.
- Stepping uses upstream's InterpState frame depth. The removed
  InterpFrame::getDepth calls would not compile after the textual rebase.
- The tool loop recognizes RetReflect and its stack type names include
  reflection. A compile-time check catches future additions to that enum.
- Disassembly follows the current generated `printArg(PC)` interface and
  native-pointer serialization. The old version expected pointer IDs and a
  Program lookup removed upstream.
- Scalar writes share one conversion routine for locals and stack entries.
  Fixed-width integers are truncated before conversion instead of being
  reconstructed from host-endian byte slices. Return-value inspection checks
  the actual stack tag before decoding a source expression's alleged type.
- Malformed DAP JSON consumes its parse error before closing the input instead
  of leaving an unchecked llvm::Expected error, which can terminate the tool.

The additional compiler delta in this pass is one four-line delegation hook
in BCP and callback-contract comments. Most changes are in the tool.

## Second pass for the RFC

- Keep the dispatch loop selectable at interpreter entry. Moving control flow
  into a private header preserves internal linkage and the existing production
  dispatch strategy. This adds no compiler-side runtime checks. The prototype
  already tests for a debugger at evaluation, interpretation and speculation
  boundaries. Compare disabled builds against upstream before claiming cost
  parity. Include a call-heavy translation unit and a fold-heavy one.
- DAP resolves breakpoints before applying step depth. Every visible VM
  instruction reaches that resolver, including callees during next and out.
  Track depth per active evaluation. A decrease resumes a caller and must
  never retrigger a function header. Source breakpoints still require an
  observed execution point. An already folded call cannot hit a breakpoint
  inside its body at the later use site.
- Emit buffered instructions before publishing root transitions. Preserve
  immediate observed parents even across filtered roots. A template use site
  explains why work was requested. It must not move preparatory work later
  in the event stream. Replay of a root checks its observed parent and use
  site as well as its spelling, kind and mode. Old opaque tokens may fail.
- Separate a cache read from adjacent execution at the same presented range.
  Seeing a stored APValue establishes availability only. It cannot identify
  the producer or prove that a particular opcode consumed it. Do not infer a
  causal edge from matching source ranges or values. For stronger attribution,
  first expose existing cache-hit decisions at a debugger-only evaluation
  boundary if available. Avoid new checks on ordinary cache lookups.

The most useful next compiler change is generated opcode metadata. Describe
termination and scalar result categories once in TableGen. Both dispatchers
can use a constexpr predicate and the tool can retire string-based result
classification. Check generated output against the current predicate and
account for speculation and failing instructions before switching. Keep
display policy, breakpoint matching and replay in the tool.

## Remaining correctness and design issues

### Root expressions are not all bytecode

EvalEmitter executes many top-level operations directly while compiling an
expression. The tool sees evaluation begin/end, but its loop sees only work
that reaches bytecode `Interpret`. For example, an arithmetic root without
function calls can complete without any opcode stepping points. Wrapping
evaluation roots does not solve this visibility gap.

For the initial upstream slice, specify roots as atomic boundaries with
steppable bytecode function bodies. Full root-expression stepping requires
another design choice: observe direct EvalEmitter operations, or arrange for
debugger roots to execute as bytecode. Do not silently introduce pervasive
emitter instrumentation or a second expression compiler as a cleanup.

### Mutation is local to the live VM

Return observations no longer write Clang's AST caches. A value edited in a
live frame can affect later loads and the normal result of that execution.
Earlier folds remain available to Clang. A source range cannot identify which
dynamic invocation should replace them. See [the mutation contract](CACHE_MUTATION.md)
for parity checks still required.

### Source stepping is not execution identity

Depth plus AST-node equality can coalesce distinct visits to the same loop
condition or statement. Frame addresses can be reused. Step-over/out across a
nested semantic evaluation need a root relationship as well as VM depth.
The new parent IDs provide that relationship, but DAP's stepping policy still
needs tests for these transitions. A stable per-call ID would also make frame
identity independent of allocator reuse.

### Observation should not manufacture values

Visiting locals calls `getLocalBlock`, which lazily constructs interpreter
storage; visiting parameters can likewise materialize their blocks. The
variable listing traverses all compiled scopes rather than a precise active
source scope. Before broadening variable support, expose a narrow inspection
accessor that does not initialize storage, and define lexical shadowing and
lifetime rules. Raw memory is interpreter host storage, not a target ABI
memory image; target-size and endianness claims would be misleading.

### Cancellation and protocol boundaries

Evaluation-begin callbacks cannot make EvalEmitter stop immediately: their
return value is ignored. Subsequent bytecode points can abort, but direct
emitter work can continue. DAP processes requests synchronously while stopped,
so it cannot generally service pause/terminate during a long run with no
stopping point. Cancellation should be specified separately from evaluation
failure and speculative failure.

The transport and adapter also need an independent protocol pass: malformed
message reporting, bounded framing, platform binary stdin/stdout,
breakpoint resolution/verification, stackTrace pagination, and stable handles
scoped to a stop. These do not require changing the VM.

The callback registration also needs a precise lifetime contract. ClangTool
destroys its action before its CompilerInstance, while the original callback
documentation requires tool-owned state to outlive the interpreter Context.
There is no detach operation. Even if teardown performs no evaluation today,
scoped registration should make that ownership explicit before upstreaming.

### Maintenance and performance

The copied return-opcode list already drifted once. A generated termination
trait shared with the production loop is a suitable small upstream follow-up.
Keep semantic opcode implementations shared, including speculation; do not
copy their bodies into the tool.

The debug loop constructs names/disassembly and decodes candidate result
values even when a particular consumer does not need them. Trace and coverage
retain point vectors and repeatedly search previous folds. First make the
counting semantics precise, then add demand flags or bounded aggregation where
measurements justify it. Avoid a generic observer framework in the compiler.

## Coverage and llvm-cov

The legacy LCOV and gcov text formats cannot feed llvm-cov. `llvm-cov show/report` consume
coverage mappings plus profile counts; `llvm-cov export` produces LCOV rather
than importing it. `llvm-cov gcov` reads gcno/gcda data, not rendered `.gcov`
text. See the [llvm-cov command reference](https://llvm.org/docs/CommandGuide/llvm-cov.html).

The current producer also cannot support defensible coverage percentages:

- It marks every line in an executed node's source span, which can include
  unexecuted branches or bodies.
- It guesses executable lines using textual comment stripping. Declarations,
  string literals, inactive preprocessing branches and runtime-only code do
  not define a valid constexpr coverage denominator.
- Counts mix interpreter operations, fold grouping, and template-site events;
  they are neither statement visit counts nor branch/region counters.
- It only discovers files with observed activity and has fragile path handling
  for presumed filenames, relative paths and `#line` directives.

Keep coverage collection in the shared tool library; it need not require a
separate interpreter or compiler instrumentation. After defining source
regions, counter identities, cached-fold policy, and template aggregation,
there are two plausible integrations:

1. Produce an object containing ordinary LLVM coverage mapping sections and a
   matching indexed profile. LLVM already provides CoverageMappingWriter and
   InstrProfWriter. The debugger could be the producer without executing an
   instrumented target binary. It must still define stable function names,
   hashes and counter layouts; runtime instrumentation's counts cannot simply
   be mixed with constexpr counts.
2. Propose a supported constexpr input reader for llvm-cov, reusing its
   existing mapping/rendering libraries. CoverageMapping has a reader-based
   loading API, but the command-line integration and external format would
   need their own upstream agreement.

The first route offers compatibility with the current CLI, at the cost of
object/profile packaging. The second makes the compile-time execution model
explicit but needs llvm-cov changes. The [LLVM line report](cov/LLVMReport.cpp) implements the first route for entered functions. See the [coverage limits](README.md#llvm-line-coverage).
Do not use the private `.covmapping` testing container as a product format;
the [format documentation](https://llvm.org/docs/CoverageMappingFormat.html)
explicitly reserves it for LLVM tests.

## Suggested upstream sequence

1. Small independent correctness/NFC changes, including signed stack tagging
   and generated termination metadata where accepted.
2. A narrowly documented execution override and balanced root notifications
   in the ByteCode internals. Keep the interface private while its contract
   is being reviewed; publishing a stable interpreter API is unnecessary.
3. A minimal tool-owned loop and shared root model, with tests for nested
   Sema evaluations, destruction, speculation, failures, and parity with
   ordinary evaluation. Keep optional callbacks synchronous and dormant in
   ordinary compilation; performance still needs measurement.
4. DAP stepping and read-only scalar/frame inspection. Separate watches,
   mutation, memory extensions, trace presentation, and coverage into later
   reviewable changes. This is a patch-series recommendation, not a removal
   of existing features in this pass.
5. Agree on constexpr coverage semantics and the llvm-cov interchange contract
   before investing in a native producer.

## Validation for this pass

Clang was not rebuilt. Four recorded-path unit tests were compiled separately
against existing LLVM/gtest libraries and passed. Syntax-only checks passed
for Debug.cpp, Evaluation.cpp and Trace.cpp. A separately compiled DAP transport
check passed for valid and malformed JSON input. The test target also contains
integration regressions for paired root metadata/nesting, filtered roots,
speculative bytecode, and reflection returns; these have not been run.

Other syntax checks encountered generated headers from the old revision:
Opcodes.inc still has the old disassembler interface and lacks current
reflection opcodes, and generated diagnostics/statement/attribute headers
also lag the source. Therefore no end-to-end compilation, DAP regression
result, coverage result, or semantic parity claim is made for this checkout.
Existing executables cannot validate these source changes.
