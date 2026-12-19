# Debugger mutation contract

The VM-local edit contract was accepted on 2026-12-19. The adapter no longer
calls `ConstantExpr::SetResult` on returns. Runtime validation is pending.

## Why the cache write was removed

The previous implementation selected a cached call by callee and source
range, falling back to the sole candidate. It parsed the displayed return
value as an integer and rewrote the AST even during read-only sessions.
Different invocations can share that range. Rewriting one result also leaves
dependent caches inconsistent.

## Scope of edits

1. A successful variable/operand write affects only storage in the current VM
   evaluation. Mark the run modified immediately. Do not claim that dependent AST caches or other evaluations reflect it.
2. A return observation is display data. Keep its owned string in the tool's
   current-root side table and observation records. Never call `SetResult` from
   an observation callback.
3. Forward execution continues under Clang's normal cache semantics. If an edit
   reaches an already cached expression, the displayed cached value and a newly
   computed return can differ. Preserve their separate returned/cached roles and
   mark the run modified. Explain this limit in debugger documentation.
4. Watch evaluation remains a separate restricted compilation. It cannot expose
   original object identity, aliases, `this`, local types or lexical overload
   context. The accepted SEM-02 safety fix exports only AST-independent scalar
   APValues and rejects unsafe results before the temporary AST is destroyed.
5. A fresh unmodified launch is the way to obtain coherent compiler results.
   Controlled reevaluation/invalidation after edits would require a separate
   compiler design, not another DAP source-range repair.

## Validation after a matching rebuild

With a matching existing adapter, compare ordinary evaluation and a read-only
DAP run for successful and failing immediate calls, repeated calls at the same
source range, loops, templates, nested roots and failures. Assert that read-only
DAP never changes cached APValues or compiler diagnostics. Verify scalar writes
still affect subsequent VM loads, successful writes mark the run modified,
rejected writes leave it unchanged, and reverse requests fail without disturbing a stop.
Verify watch evaluation cannot leak temporary-AST results or replace main-VM
frame/function/provenance state. Existing standalone replay tests cover prefix
checks and do not establish this compiler semantic parity.
