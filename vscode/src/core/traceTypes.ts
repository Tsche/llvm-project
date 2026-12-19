export interface TraceEvent {
  ph: string;
  cat: string;
  name: string;
  ts: unknown;
  dur: unknown;
  pid: unknown;
  tid: unknown;
  id: unknown;
  args: Record<string, unknown>;
}
export interface TraceLocation { file: string; line: number; column: number; endLine: number; endColumn: number }
export interface Bounds { start: number; end: number; prefixMaxEnd: number }
export interface ExpressionOccurrence {
  location: TraceLocation; name: string; source: string | undefined; steps: number; folded: boolean;
  maxDepth: number; templateInstantiation?: boolean;
}
export interface ExpressionGroup extends TraceLocation {
  name: string; source: string | undefined; occurrences: ExpressionOccurrence[]; recallCount?: number;
}
export interface ExpressionSummary extends ExpressionGroup {
  count: number; foldCount: number; recallCount: number; totalSteps: number; replayedSteps: number;
  foldedSteps: number; minSteps: number; maxSteps: number; averageSteps: number; maxDepth: number;
}
export interface Root extends Bounds {
  event: TraceEvent; id: unknown; folded: boolean; maxDepth: number; operationSteps: number;
  expressionGroup?: ExpressionGroup;
}
export interface TemplateRecord extends Bounds {
  event: TraceEvent; depth: number; subtreeDepth: number; parent: TemplateRecord | undefined;
}
export interface Call extends Bounds {
  event: TraceEvent; depth: number; maxDepth: number; root: Root | undefined; parent: Call | undefined; index: number;
}
export interface Operation { event: TraceEvent; location: TraceLocation; steps: number; depth: number; root: Root | undefined }
export interface TraceLine {
  steps: number; foldedSteps: number; maxDepth: number; operations: number; expressions: ExpressionSummary[];
  expressionSteps: number; expressionFoldedSteps: number; costSteps: number; replayedCostSteps: number;
  costFoldedSteps: number; costMaxDepth: number; visitSteps: number[]; visitKind: string; visitCount: number;
  averageSteps: number; minSteps: number; maxSteps: number; replayedAverageSteps: number;
  _visits?: Map<string, number>;
}
export interface TraceAnalysis {
  files: Map<string, Map<number, TraceLine>>; evaluationCount: number; foldedEvaluationCount: number;
  templateInstantiationCount: number; fileStats: Map<string, { steps: number; foldedSteps: number }>;
}
export interface CompileEvent { name: string; durationUs: number; location: TraceLocation }
export interface CompileSummary { name: string; count: number; totalUs: number; minUs: number; maxUs: number;
  averageUs: number; column: number; endLine: number; endColumn: number }
export interface CompileLine { compileTimeUs: number; compileEvents: CompileSummary[] }
export interface Include {
  file: string; start: number; end: number; durationUs: number; parent: Include | undefined;
  children: Include[]; descendantFiles: Set<string>;
}
export interface FtimeAnalysis { files: Map<string, Map<number, CompileLine>>; includes: Include[]; directIncludes: Include[] }
