// Editor- and platform-independent inspection protocol v1 DTOs.
export interface SourceRange {
  digest?: string;
  source: { path: string };
  line: number;
  column: number;
  endLine: number;
  endColumn: number;
}
export interface SourceLocation extends SourceRange { digest: string }
export interface SourceDigest { path: string; digest: string }
export interface ReplayTarget { evaluation: number; instruction: number; location: string; group: string }
export type Granularity = 'expression' | 'opcode';
export type DisplayStyle = 'logical' | 'bytecode';
export interface Observation {
  id: string;
  kind: 'evaluation' | 'expression' | 'templateInstantiation';
  name: string;
  status: string;
  parent: string;
  location: SourceLocation | undefined;
  requiredAt: SourceLocation | undefined;
  evaluation: number | undefined;
  value: string | undefined;
  preparatory: boolean;
  mode: string | undefined;
  reuse: 'constantExprResult' | undefined;
  valueRole: 'returned' | 'cached' | undefined;
  evaluationKind: string | undefined;
  replay: ReplayTarget | undefined;
  instruction: number | undefined;
  depth: number | undefined;
  bytecodeInstructions: number | undefined;
  templateContext: { name: string; location: SourceLocation }[];
}
export type RunPhase = 'running' | 'completed' | 'incomplete' | 'rewound' | 'interrupted';
export type LaunchConfiguration = Record<string, unknown> & { type: string; request: string; name: string };
export interface InspectionCapabilities {
  version?: number;
  observations?: boolean;
  replay?: string;
  memoryVersion?: number;
  bytecode?: boolean;
}
export interface StopInfo {
  threadId?: number;
  clangConstexprStopId?: string;
  clangConstexprRunId?: string;
  clangConstexprLocation?: SourceRange;
  clangConstexprEvaluationRoot?: SourceRange;
}
export type MemoryKind = 'local' | 'argument' | 'operand' | 'allocation';
export interface MemoryPointer {
  kind: 'null' | 'object' | 'external';
  targetId?: string;
  targetName?: string;
  offset?: number;
  alive?: boolean;
}
export interface MemoryObject {
  id: string;
  kind: MemoryKind;
  name: string;
  type: string;
  value: string;
  alive: boolean;
  initialized: boolean | undefined;
  frameId: number | undefined;
  index: number | undefined;
  writable: boolean;
  storageBytes: number;
  address: string | undefined;
  source: SourceRange | undefined;
  pointer: MemoryPointer | undefined;
  data: string | undefined;
  bytesTruncated: boolean;
}
export interface MemorySnapshot {
  version: 1;
  runId: string;
  stopId: string;
  evaluation: number;
  frames: { id: number; name: string }[];
  objects: MemoryObject[];
  scope: string | undefined;
  truncated: boolean;
}
export interface MemoryDisplayObject extends MemoryObject { bytes: string[]; changed: boolean }
export interface MemoryModel extends Omit<MemorySnapshot, 'objects'> {
  objects: MemoryDisplayObject[];
  changedCount: number;
  evaluationChanged: boolean;
}
export interface BytecodeListing {
  version: 1;
  stopId: string | undefined;
  function: string;
  instructions: { offset: number; text: string; bytes: string; location: SourceRange | undefined }[];
  truncated: boolean;
}
export interface Opcode extends Partial<SourceRange> {
  evaluation: number;
  step: number;
  depth?: number;
  text: string;
  opcode?: string;
  bytes?: string;
  opcodeByteCount?: number;
  function?: string;
  debuggerCaused?: boolean;
  group?: { id: number; kind: string; label: string };
  result?: string | undefined;
  sourceRow?: boolean;
  groupKey?: string;
  endStep?: number;
}
export interface SourceRow extends Opcode { groupKey: string; sourceRow: true; endStep: number }
export interface OpcodeResult { evaluation: number; step: number; value: string }
export interface ObservationLimits { retainedBytes?: number; batchBytes?: number; roots?: number; records?: number; updates?: number; instructionAssociations?: number }
export interface TruncationReasons { retainedBytes?: boolean; batchBytes?: boolean; records?: boolean; updates?: boolean; instructionAssociations?: boolean; roots?: boolean }
