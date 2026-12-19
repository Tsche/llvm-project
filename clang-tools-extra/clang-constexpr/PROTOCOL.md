# Constexpr inspection protocol, version 1

The adapter uses standard DAP for stepping, frames, scopes, variables, expression
requests and termination. The additions here describe compiler observations,
source navigation, re-execution, and the abstract machine's memory. They have no
VS Code-specific rendering or command identifiers.

## Three different kinds of information

- **Compiled code:** the function bytecode listing, including unexecuted paths.
  It belongs to a particular compilation and can be retained as a code artifact.
- **Recorded compiler activity:** completed/attempted roots, expression results,
  template contexts and provenance. It belongs to a TU run, source revision and
  occurrence. It is not a collection of current variables or a coverage model.
- **Live execution:** frames, locals, operand stack and dynamic allocations.
  These are available only while paused. Stop IDs expire on resume. Clients
  must remove live displays on continue, exit and termination.

## Negotiation and positions

`initialize` returns a `clangConstexpr` capability object:

```json
{"version":1,"observations":true,"replay":"reexecute","memoryVersion":1,"bytecode":true}
```

Clients opt into observation batches through the launch property:

```json
{"inspection":{"version":1,"runId":"client-generated-unique-id","maxRecords":50000}}
```

The adapter adds a per-launch identity and a pass number to the run ID for
each compilation, including re-execution. Record IDs are unique within that pass, not across runs. Fields
may be added within a version; clients should ignore unknown fields and reject
unsupported versions. A run's compiler arguments, working directory and TU are
reported independently of editor launch configurations.

Incoming DAP messages are limited to 16 MiB of payload and 8 KiB of framing
headers. Malformed, duplicate-length, truncated or oversized frames close the
transport. These framing limits are independent of observation retention.

Locations use native file paths, physical source lines, one-based UTF-16
columns and half-open ranges. Macro locations use expansion sites. `digest` is
SHA-256 over the complete source buffer's bytes. Presumed `#line` filenames are
not editor paths. A host can map native paths to its own URIs; it must not change
opaque replay tokens. Unsaved/changed buffers must not receive historical
annotations as if they described the current text.

## Run and observation events

`clangConstexpr/run` carries `version`, `runId` and `phase`:

- `begin`: `translationUnit`, `cwd`, `arguments`, and `reexecution`.
- `modified`: debugger edits occurred; `modified:true` makes this run unsuitable
  for unmodified replay.
- `completed`, `incomplete`, or `rewound`: `sources` (path/digest pairs),
  `truncated`, `historyTruncated`, and `modified`, with optional `limits` and
  `truncation` objects described below.

`clangConstexpr/observations` batches upserted records:

```json
{
  "version":1,
  "runId":"example:1",
  "truncated":false,
  "records":[{
    "id":"r:12",
    "kind":"evaluation",
    "evaluation":12,
    "parent":"r:7",
    "name":"sum(2)",
    "status":"completed",
    "mode":"constantExpression",
    "evaluationKind":"expression",
    "preparatory":false,
    "location":{"source":{"path":"/project/a.cpp"},"line":12,"column":15,"endLine":12,"endColumn":21,"digest":"<sha256>"},
    "value":"5",
    "replay":{"evaluation":12,"instruction":-1,"location":"<opaque source fingerprint>","group":"<opaque group identity>"}
  }]
}
```

Kinds are `evaluation`, `expression` and `templateInstantiation`. Root modes are
`constantExpression`, `unevaluated`, `fold`, `ignoreSideEffects` and `potential`.
Root kinds are `expression`, `initializer`, `destruction` and
`templateInstantiation`. Root status is `running`, `completed`, `invalid` or
`aborted`; an expression can simply be `observed`.

`parent` relates recorded work, not runtime frames. `requiredAt` is the use site
that requested work; `templateContext` contains named synthesis contexts with
locations. A `value` is a display string, not a serialized APValue or a writable
handle. Optional `valueRole` distinguishes returned/cached values, and
`reuse:"constantExprResult"` marks an observed stored ConstantExpr result. This
does not identify the original producer. Consecutive instructions with the
same displayed location and depth split into separate expression groups when
the value role changes between ordinary execution, return and cache read.
Clients should retain TU/run identity when showing header results.

An optional `bytecodeInstructions` is an inclusive count of dispatched bytecode
instructions during a root. Direct EvalEmitter operations are not counted.
Neither these counts nor the presence of an observation establish a source
coverage denominator, execution frequency or wall time.

Only the interpreter entry points and operations currently observed by the tool
are reported. Limits are explicit: the default is 50,000 records per pass, with
bounded update batches. A client may apply an additional retention limit and
must indicate partial data. This is not a promise to observe every evaluation
Clang can perform or to retain unlimited translation history.

Observation batches and final run events may additionally report:

```json
{"limits":{"records":50000,"updates":400000,"instructionAssociations":50000,"roots":50000,"retainedBytes":16777216,"batchBytes":4194304},"truncation":{"records":false,"updates":false,"instructionAssociations":true,"roots":false,"retainedBytes":false,"batchBytes":false},"truncated":true}
```

`records` caps distinct retained records; existing records can still be updated
after it is reached. `updates` caps accepted publications cumulatively for the
pass, including initial records and subsequent upserts. `instructionAssociations`
caps concurrently retained instruction-to-record links used to attach computed
values. A result callback consumes its link; a root's end retires all its
remaining links. An omitted link can lose a result even when record space remains.
`roots` caps concurrently retained per-root expression-group bookkeeping, which
is also retired at root end. The root and association caps equal `maxRecords`;
the update cap is eight times `maxRecords`.

`retainedBytes` caps the sum of compact encoded JSON bytes of the latest accepted
records, including each record's `id`. Replacements subtract the old record's
size. `batchBytes` caps accepted publication bytes since the last batch drain;
every upsert counts even when it replaces a retained record. Draining resets only
pending bytes. These sums exclude array separators and event/transport envelopes.
They are admission budgets for record payloads, not exact host-allocation limits
or bounds on transient serialization and compiler memory. Publications exceeding
either budget are omitted whole; identities and values are not clipped and
previous accepted records remain available, with cumulative partial-data flags.

Each truncation reason is cumulative for the pass, surviving batch drains and
root retirement. `truncated` is true when any reason is true. Older v1 producers
may omit these objects; consumers continue to use their summary `truncated`.
These are retention limits, not compiler-work or source-coverage limits.
When a new reason first becomes true without an accepted record, the producer
emits a metadata-only batch with `records:[]`. It preserves accepted records.
Draining acknowledges the notification, not the cumulative reason; repeated
misses at the same cap do not repeat empty batches. A different new reason does.

## Launch to a recorded position

A retained record can be selected using its `replay` token in the launch
`inspection` object. The adapter compiles the original TU again and stops before
that root (`instruction:-1`) or instruction. It validates the selected source,
opcode and grouping fingerprint at that position. Clients should first verify
all available source digests and reuse the original compilation arguments.

The adapter does not advertise `supportsStepBack`. It rejects `stepBack`
and `reverseContinue` without resuming or expiring handles. Forward sessions
retain no reverse history. The v1 `historyTruncated` field remains false and
`rewound` is a legacy phase. Launch tokens check the selected location and
group without validating the entire execution prefix.
Root tokens include the observed parent and required-at source fingerprint.
Treat tokens from older adapter builds as potentially incompatible.
These checks do not make compiler execution independent of time macros, environment, generated
inputs, external files not represented in observations, or changes to the tool.
There are no VM snapshots or undo log. Re-execution can be expensive. Editing
interpreter values marks retained results as modified. Edits apply to live interpreter storage. The adapter never rewrites
AST caches from observed returns. A later cache read can differ from a return
observed after an edit. Mutation replay is not implemented.

The default internal history limit is 200,000 checkpoints. Reaching it disables
reverse execution with an error instead of silently wrapping. An unavailable or
divergent target is an explicit failure, not a stop at a different occurrence.

## Stops and memory

A stopped event adds `clangConstexprStopId`, `clangConstexprRunId`,
`clangConstexprLocation` and the existing `clangConstexprEvaluationRoot`.
The normal DAP frame/variable interfaces remain the primary stepping model.
Requests are serviced synchronously at stops. Pause/terminate cannot interrupt
an uninterrupted run of bytecode or direct EvalEmitter operations.
Frame IDs, variables references and memory references are opaque handles scoped
to the current stop and are never reused within a session. Expired handles are
rejected. Do not derive a VM frame index from a handle. Standard `stackTrace`
contains VM frames and an explicitly labeled atomic evaluation boundary with a
read-only Evaluation scope. Template synthesis contexts remain provenance in
observations and have no live frames or variables. The atomic boundary has no
bytecode frame or VM storage.

Request `clangConstexpr/memory`:

```json
{"version":1,"stopId":"8","includeBytes":false}
```

The response contains `version`, `runId`, `stopId`, `evaluation`, `frames`,
`objects`, `truncated`, and `representation:"interpreter-host-storage"`.
Object kinds are `local`, `argument`, `operand`, and `allocation`. They carry
names, types, value summaries, lifetime/initialization information, optional
source locations and, for frame storage, `frameId`. Operand entries also carry
`index` and `writable`.
Memory `frames[].id` and object `frameId` use the same opaque IDs as DAP
`stackTrace`. Storage without an exposed VM frame omits `frameId`.

Object IDs and pointer `targetId` links are valid for that stop only. Pointer
metadata distinguishes null, linked objects, and external/unavailable objects.
Offsets refer to interpreter layout, not the target ABI. Unlisted targets can
include TU globals and storage not included in this bounded snapshot. Host
addresses are diagnostics, never persistent object identity or replay handles.

There is a 2,048-object snapshot limit. Optional base64 byte previews are capped
at 128 bytes per object and include `bytesTruncated`. Deleted allocation payloads
are never read. Byte previews omit uninitialized and aggregate payloads whose
subobject initialization cannot be established. Aggregate summaries are bounded;
this is not an arbitrary object
expansion API. Stack edits may include `stopId` and are rejected after it expires.

Legacy unversioned memory requests remain available for older clients, but new
clients should use this stop-scoped contract. Do not persist these responses as
part of source observation archives.

## Compiled bytecode

`clangConstexpr/bytecode` accepts `{version:1,stopId,frameId}` while paused and
returns `function`, `instructions` (`offset`, `text`, `bytes`, `location`) and
`truncated`. The listing is limited to 4,096 instructions. It is the compiled
function for that frame, not just the executed path. It contains no stack or
heap values. A client can retain the listing with its run identity as a separate
code artifact. Looking up an arbitrary unexecuted function is not implemented.

The existing opcode event now includes version/run identity. Its `evaluation`
field uses display IDs, whereas observation `evaluation` fields use root IDs;
these namespaces must not be joined. The old inline-result events are retained
for compatibility. New observation clients should avoid rendering both streams
as competing source annotations.
