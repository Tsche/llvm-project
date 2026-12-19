# Evaluation graphs and source integration

The editor and graph share the selected recorded occurrence. Source selection
establishes a graph context. Selecting a visible node updates one inspector and
reveals its source, while keeping expanded branches and nearby nodes available.
Hover highlights the verified line in an already open editor; it never moves
the cursor, scrolls or opens a document. Click navigation reuses the source
column so the graph remains alongside it.

## What Templight and Templar contribute

[Templight](https://github.com/mikael-s-persson/templight) records template
instantiation events and supports profiling and interactive inspection. Its
profiler records entry/exit timestamps, with optional compiler memory sampling.
This is useful background for compiler activity exploration; it is separate
from the constexpr interpreter's live frames and allocations.

[Templight Tools](https://github.com/mikael-s-persson/templight-tools/blob/master/README.md#template-instantiation-tree-vs-meta-call-graph)
distinguishes the ordered instantiation occurrence tree from a meta-call-graph
which resolves memoization events to their instantiations. It exports both graph
forms and supports filtering. This distinction matters: repeating a source
expression does not by itself establish shared evaluation or cache identity.

[Templar](https://github.com/schulmar/Templar) is a graph-oriented inspector for
Templight traces. The user's examples demonstrate the useful interaction:
compact overview, alternate layouts, filtered branches and source integration.
The extension implements these interactions independently, using its existing
records rather than adding a separate compiler or external graph application.

[Metashell](https://metashell.readthedocs.io/en/latest/manual/getting_started/index.html#using-the-metadebugger)
provides request backtraces and forward traces. Its documentation distinguishes
actual memoization events from the hypothetical expanded work shown by full
mode. The extension keeps recorded work and explicit reuse evidence separate.

## Retained evaluations, recall and execution

`evaluationTrace.ts` maintains full evaluation topology alongside the observation
store. It appends dispatch points, preserves identity during result updates,
handles reordered/upserted records and follows store retention. Restoring the
archive reconstructs the same index. Chronological VM depths establish observed
call nesting; original protocol parents remain unchanged in the stored records.
Standalone template instantiations also have retained graphs.

`evaluationRecall.ts` uses compatible completed evaluations as historical graph
structure when a new run starts. Root/source identities, compile arguments,
requesting context and known source manifests constrain recall. The current
observed prefix is compared by kind, source, name, depth, parent position,
instruction offsets and available values. This comparison is not a claim of
compiler cache identity or a replacement for the adapter's replay validation.

Recalled nodes have long-dashed borders and explicitly previous results. As
actual observations arrive, they confirm stable node keys and replace the
historical data/action target with the current run's record. A divergent prefix
drops the old continuation, folds earlier work outside the current call path,
and grows from actual incoming records. No previous value is promoted to a
current result solely because its source matches.

`evaluationGraph.ts` separates the inspected node from the active evaluation
root and pause marker. Follow tracks the current evaluation and breakpoint;
turning it off preserves the inspected graph. Resume/end/session changes expire
the marker. If a stop precedes its observation, a transient source-only marker
shows no fabricated result/checkpoint and never enters the archive. Known
standalone-template use sites and atomic stop locations remain distinct.

Large evaluations use expandable folds within a 512-node render budget; the
index retains the complete observed topology under the archive's limits. The
root and nearest active call path have priority. Search reaches folded work,
Overview unfolds recorded work, and centering changes the camera without
replacing the evaluation. Partial running history is checkpointed during batches
and at stops, independently from the browser view.

`evaluationNeighborhood.ts` supplies source/context projection. Full evaluation
views preserve individual occurrences. Identical recorded template-context
prefixes can share provenance paths within a run; they do not imply shared
cached instantiations or join parents across translation units.

`evaluationLayout.ts` places nodes in either direction using forest spacing and
all non-back-edge parent rank constraints. The SVG renderer patches nodes/edges
by stable keys, preserving unchanged DOM objects while the evaluation grows.
Colors and **dN** badges show recorded VM depth; the paused marker is independent
from selection. Recalled work, explicit ConstantExpr reuse and template context
have distinct styling. Details, original-recording actions and cause remain in
one inspector. Partial/edited/source-changed state stays visible.

The host resolves node keys to retained source targets. Hover messages carry the
view revision; dirty, closed or digest-mismatched source cannot be highlighted.
Leave, blur, view/source/record changes and disposal clear previews. Visibility
changes invalidate old messages. No live stack or heap values enter this graph.
No Clang or Templight build is required for this UI.
