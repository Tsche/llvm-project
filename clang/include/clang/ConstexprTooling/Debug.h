//===--- Debug.h - Constant evaluator debugging ----------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_CONSTEXPRTOOLING_DEBUG_H
#define LLVM_CLANG_CONSTEXPRTOOLING_DEBUG_H

#include "clang/Basic/SourceLocation.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringRef.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace clang {
class APValue;
class ASTContext;
class Decl;
class Expr;
class FunctionDecl;
class QualType;
class Stmt;
class ValueDecl;

namespace interp {
class Context;
class Function;
class InterpFrame;
class InterpState;
enum PrimType : uint8_t;
class SourceInfo;
class State;

/// A source-level reference used by constant-evaluation tools. It does not
/// expose bytecode addresses or VM-owned objects.
class DebugSource final {
public:
  DebugSource() = default;
  DebugSource(const Stmt *S) : Statement(S) {}
  DebugSource(const Decl *D) : Declaration(D) {}
  DebugSource(SourceInfo Source);

  SourceLocation getLoc() const;
  SourceRange getRange() const;
  const Stmt *asStmt() const { return Statement; }
  const Decl *asDecl() const { return Declaration; }
  const Expr *asExpr() const;
  explicit operator bool() const { return Statement || Declaration; }

  friend bool operator==(DebugSource LHS, DebugSource RHS) {
    return LHS.Statement == RHS.Statement && LHS.Declaration == RHS.Declaration;
  }
  friend bool operator!=(DebugSource LHS, DebugSource RHS) {
    return !(LHS == RHS);
  }

private:
  const Stmt *Statement = nullptr;
  const Decl *Declaration = nullptr;
};

enum class DebugStepKind : uint8_t { Continue, Into, Over, Out };
enum class DebugStopReason : uint8_t { Step, Breakpoint };
enum class DebugAction : uint8_t { ContinueEvaluation, AbortEvaluation };
enum class DebugVariableKind : uint8_t { Local, Argument };

struct DebugPointerTarget {
  uintptr_t Address = 0;
  unsigned Offset = 0;
  bool Null = false;
  bool Alive = true;
};

/// Stable textual name of a constexpr interpreter opcode. Returns an empty
/// string for NoOperation or an opcode unknown to this build.
llvm::StringRef debugOperationName(uint32_t Operation);

/// An opaque handle to a variable in a stopped interpreter frame. Handles are
/// valid only during the synchronous stop callback that produced them.
class DebugVariable final {
public:
  llvm::StringRef getName() const;
  DebugSource getSource() const;
  QualType getType() const;
  DebugVariableKind getKind() const { return Kind; }
  bool isAlive() const;
  bool isInitialized() const;
  /// Full initialization is unknown for unsupported aggregate layouts.
  std::optional<bool> getInitializationState() const;
  bool hasValue() const;
  bool getValue(APValue &Value) const;
  bool setValue(const APValue &Value);
  bool readValueBytes(llvm::SmallVectorImpl<uint8_t> &Bytes,
                      size_t Limit = 256) const;
  uintptr_t getMemoryAddress() const;
  size_t getStorageSize() const;
  std::optional<DebugPointerTarget> getPointerTarget() const;

private:
  friend struct DebugStop;
  DebugVariable(void *Storage, const ValueDecl *Declaration,
                DebugVariableKind Kind,
                std::optional<PrimType> StackType = std::nullopt)
      : Storage(Storage), Declaration(Declaration), Kind(Kind),
        StackType(StackType) {}

  void *Storage;
  const ValueDecl *Declaration;
  DebugVariableKind Kind;
  // An unmaterialized scalar argument already lives on the operand stack.
  // Inspect it there instead of constructing a parameter block.
  std::optional<PrimType> StackType;
};

class DebugStackValue final {
public:
  unsigned getIndex() const { return Index; }
  std::string getTypeName() const;
  std::string getValueText() const;
  bool isWritable() const;
  bool getValue(const ASTContext &AST, APValue &Value) const;
  bool setValue(const APValue &Value) const;
  void readBytes(llvm::SmallVectorImpl<uint8_t> &Bytes,
                 size_t Limit = 256) const;
  uintptr_t getMemoryAddress() const;
  size_t getStorageSize() const { return Size; }
  std::optional<DebugPointerTarget> getPointerTarget() const;

private:
  friend struct DebugStop;
  DebugStackValue(unsigned Index, PrimType Type, void *Storage, size_t Size)
      : Index(Index), Type(Type), Storage(Storage), Size(Size) {}
  unsigned Index;
  PrimType Type;
  void *Storage;
  size_t Size;
};

class DebugAllocation final {
public:
  DebugSource getSource() const;
  std::string getFormName() const;
  bool isAlive() const { return Alive; }
  std::optional<bool> getInitializationState() const;
  void readBytes(llvm::SmallVectorImpl<uint8_t> &Bytes,
                 size_t Limit = 256) const;
  uintptr_t getMemoryAddress() const;
  size_t getStorageSize() const;
  std::string getTypeName() const;
  std::string getValueText() const;

private:
  friend struct DebugStop;
  DebugAllocation(void *Storage, const Expr *Source, unsigned Form, bool Alive)
      : Storage(Storage), Source(Source), Form(Form), Alive(Alive) {}
  void *Storage;
  const Expr *Source;
  unsigned Form;
  bool Alive;
};

enum class DebugEvaluationKind : uint8_t {
  Expression,
  Initializer,
  Destruction,
  TemplateInstantiation,
  Count,
};

enum class DebugEvaluationPhase : uint8_t { Begin, End };
enum class DebugEvaluationStatus : uint8_t {
  Completed,
  Invalid,
  Aborted,
  Count
};
enum class DebugEvaluationMode : uint8_t {
  ConstantExpression,
  ConstantExpressionUnevaluated,
  ConstantFold,
  IgnoreSideEffects,
  PotentialConstantExpression,
  Count,
};

struct DebugEvaluation {
  DebugSource Source;
  SourceLocation RequiredAt;
  /// Number of bytecode instructions dispatched before this event.
  uint64_t Instruction = 0;
  unsigned ID = 0;
  /// Enclosing observed evaluation, or zero for a translation-unit root.
  unsigned ParentID = 0;
  /// Immediate enclosing root, including roots hidden by presentation filters.
  unsigned ObservedParentID = 0;
  DebugEvaluationKind Kind = DebugEvaluationKind::Expression;
  DebugEvaluationMode Mode = DebugEvaluationMode::ConstantExpression;
  DebugEvaluationPhase Phase = DebugEvaluationPhase::Begin;
  bool HasDiagnostics = false;
  DebugEvaluationStatus Status = DebugEvaluationStatus::Completed;
  std::optional<std::string> Value;
};

struct DebugPoint {
  static constexpr uint32_t NoOperation = ~uint32_t{0};

  DebugSource Source;
  /// Number of bytecode instructions dispatched before this point.
  uint64_t Instruction = 0;
  /// Zero-based instruction index within the current evaluation.
  uint64_t EvaluationInstruction = 0;
  unsigned Depth = 0;
  unsigned EvaluationID = 0;
  /// The AST which owns Source. This is useful when a debugger recursively
  /// evaluates an expression in a short-lived compiler instance.
  const ASTContext *Context = nullptr;
  bool DebuggerCaused = false;
  uint32_t Operation = NoOperation;
  std::string OperationText;
  std::string OperationBytes;
  std::optional<std::string> RecalledValue;
  std::optional<std::string> InputValue;
  std::optional<bool> ConditionValue;
  const FunctionDecl *Function = nullptr;
  SourceRange CallRange;
};

/// The stopped VM state is valid only during the synchronous stop callback.
struct DebugStop {
  using VariableHandler = void (*)(void *, const DebugVariable &);
  using StackHandler = void (*)(void *, const DebugStackValue &);
  using AllocationHandler = void (*)(void *, const DebugAllocation &);
  using BytecodeHandler = void (*)(void *, uint64_t, DebugSource,
                                   llvm::StringRef, llvm::StringRef);

  DebugSource Source;
  const InterpFrame *Frame = nullptr;
  unsigned Depth = 0;
  DebugStopReason Reason = DebugStopReason::Step;
  uint32_t Operation = DebugPoint::NoOperation;
  const InterpState *State = nullptr;

  const FunctionDecl *getFunction() const;
  unsigned getFrameCount() const;
  std::string getFrameName(unsigned Index) const;
  SourceRange getFrameRange(unsigned Index) const;
  void visitFrameVariables(unsigned Index, void *Context,
                           VariableHandler Handler) const;
  void visitStack(void *Context, StackHandler Handler) const;
  void visitAllocations(void *Context, AllocationHandler Handler) const;
  /// Visit a bounded static listing starting at the pending opcode. The
  /// remaining instructions are in layout order, independent of branches.
  void visitUpcomingBytecode(unsigned Limit, void *Context,
                             BytecodeHandler Handler) const;
  /// Visit a compiled frame's instructions, including unexecuted branches.
  /// Returns true if the instruction limit truncated the listing.
  bool visitFrameBytecode(unsigned Index, void *Context,
                          BytecodeHandler Handler) const;
};

/// Enumerate compiled locations, including paths not taken. All references
/// are borrowed from the current translation unit.
void visitFunctionSources(const Function &F,
                          llvm::function_ref<void(DebugSource)> Visit);

/// Synchronous debugger state for the bytecode constant evaluator.
class DebugState final {
public:
  DebugState() = default;
  ~DebugState();
  DebugState(const DebugState &) = delete;
  DebugState &operator=(const DebugState &) = delete;
  using InterpreterHandler = bool (*)(DebugState &, InterpState &);
  using StopHandler = DebugAction (*)(void *, const DebugStop &);
  using PointHandler = void (*)(void *, const DebugPoint &);
  using PointFilter = bool (*)(void *, DebugSource, const ASTContext &);
  using PointResultHandler = void (*)(void *, unsigned, uint64_t, uint64_t,
                                      llvm::StringRef);
  using EvaluationFilter = bool (*)(void *, DebugEvaluationKind,
                                    DebugEvaluationMode, DebugSource, bool,
                                    bool);
  using EvaluationHandler = void (*)(void *, const DebugEvaluation &);
  using EvaluationLocationHandler = SourceLocation (*)(void *);

  void attach(Context &ByteCode);
  /// Detach while ByteCode is still alive, before destroying callback state.
  void detach(Context &ByteCode);

  void step(DebugStepKind Kind, DebugSource Current, unsigned Depth,
            bool StopAtCurrentInstruction = false) {
    AbortRequested = false;
    StepKind = Kind;
    StartSource = Current;
    StartDepth = Depth;
    StartInstruction = InstructionCount;
    StopAtStartInstruction = StopAtCurrentInstruction;
  }

  void stepByOpcode(bool Enabled) { StepByOpcode = Enabled; }
  void debuggerCaused(bool Enabled) { IsDebuggerCaused = Enabled; }

  bool shouldStop(const InterpState &S, SourceInfo Current) const;
  bool shouldStop(DebugSource Current, unsigned Depth) const;
  bool atStepPoint(InterpState &S, SourceInfo Current, uint32_t Operation,
                   std::string OperationText, std::string OperationBytes);
  void completedStep(InterpState &S, SourceInfo Current, uint32_t Operation,
                     uint64_t Instruction);
  void countInstructions(uint64_t Count) { InstructionCount += Count; }
  uint64_t instructionCount() const { return InstructionCount; }

  void evaluationStarted(InterpState &S, SourceInfo Source);
  void evaluationEnded(InterpState &S, SourceInfo Source, bool Invalid,
                       const APValue *Value);

  bool isAborted() const { return AbortRequested; }
  void addBreakpoint(DebugSource Source) { Breakpoints.push_back(Source); }
  void clearBreakpoints() { Breakpoints.clear(); }
  bool breakpointMatches(DebugSource Source) const;

  DebugStepKind StepKind = DebugStepKind::Continue;
  InterpreterHandler Interpreter = nullptr;
  /// Let a frontend with its own breakpoint resolver inspect instructions
  /// outside the current step range. It must apply shouldStop for steps.
  bool CheckEveryInstruction = false;
  bool WantsDisassembly = false;
  DebugSource StartSource;
  unsigned StartDepth = 0;
  StopHandler Handler = nullptr;
  void *HandlerContext = nullptr;
  /// Lightweight consumers can inspect source hits without decoding values.
  void (*OnLocation)(void *, const Function &, const FunctionDecl &,
                     DebugSource) = nullptr;
  void *LocationContext = nullptr;
  PointHandler OnPoint = nullptr;
  void *PointContext = nullptr;
  PointFilter FilterPoint = nullptr;
  void *PointFilterContext = nullptr;
  PointResultHandler OnPointResult = nullptr;
  void *PointResultContext = nullptr;
  EvaluationFilter FilterEvaluation = nullptr;
  void *EvaluationFilterContext = nullptr;
  EvaluationHandler OnEvaluation = nullptr;
  void *EvaluationContext = nullptr;
  /// Unfiltered, balanced root notifications for indexing and replay.
  EvaluationHandler OnObservedEvaluation = nullptr;
  void *ObservedEvaluationContext = nullptr;
  /// Inspect a selected otherwise-filtered root during re-execution.
  unsigned InspectEvaluationID = 0;
  /// Receives completed evaluations rejected by FilterEvaluation. This does
  /// not make their operations debugger-visible or bypass cached results.
  EvaluationHandler OnFilteredEvaluation = nullptr;
  void *FilteredEvaluationContext = nullptr;
  EvaluationLocationHandler EvaluationLocation = nullptr;
  void *EvaluationLocationContext = nullptr;

private:
  // ASTContext owns this token and invalidates it before Context destruction.
  // This covers failed frontend startup, which skips EndSourceFileAction.
  struct Registration {
    Context *ByteCode;
    DebugState *Owner;
  };
  Registration *Attached = nullptr;

  void evaluationStarted(InterpState &S, DebugEvaluationKind Kind,
                         DebugEvaluationMode Mode, SourceInfo Source,
                         bool InConstantContext, bool HasDiagnostics);

  bool stopped(InterpState &S, SourceInfo Current, uint32_t Operation);

  llvm::SmallVector<DebugSource, 4> Breakpoints;
  struct ActiveEvaluation {
    DebugEvaluation Begin;
    bool Visible;
  };
  // EvalID identifies VM object lifetimes, not debugger roots. Some entry
  // points reuse it, so key active roots by the live interpreter state.
  llvm::DenseMap<const InterpState *, ActiveEvaluation> Evaluations;
  llvm::SmallVector<const InterpState *, 4> EvaluationStack;
  bool AbortRequested = false;
  unsigned NextEvaluationID = 0;
  uint64_t InstructionCount = 0;
  uint64_t StartInstruction = 0;
  bool StopAtStartInstruction = false;
  bool StepByOpcode = false;
  bool IsDebuggerCaused = false;
};

DebugEvaluationMode getDebugEvaluationMode(const State &S);

} // namespace interp
} // namespace clang

#endif
