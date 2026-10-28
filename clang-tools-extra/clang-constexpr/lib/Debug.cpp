//===--- Debug.cpp - Debugging support for the constexpr VM -----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ConstexprTooling/Debug.h"
#include "Boolean.h"
#include "Char.h"
#include "Context.h"
#include "FixedPoint.h"
#include "Floating.h"
#include "Function.h"
#include "Integral.h"
#include "IntegralAP.h"
#include "InterpFrame.h"
#include "InterpState.h"
#include "Opcode.h"
#include "State.h"
#include "clang/AST/APValue.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Expr.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/ErrorHandling.h"
#include <algorithm>
#include <cstring>
#include <utility>

using namespace clang;
using namespace clang::interp;

llvm::StringRef clang::interp::debugOperationName(uint32_t Operation) {
  if (Operation == DebugPoint::NoOperation)
    return {};
  switch (static_cast<Opcode>(Operation)) {
#define GET_OPCODE_NAME_CASES
#include "Opcodes.inc"
#undef GET_OPCODE_NAME_CASES
  }
  return {};
}

void DebugState::attach(Context &ByteCode) {
  ByteCode.setDebugger(this, [](void *Opaque, const DebugEvent &Event) {
    DebugState &Debug = *static_cast<DebugState *>(Opaque);
    switch (Event.Operation) {
    case DebugOperation::Interpret:
      assert(Debug.Interpreter && "debug interpreter not installed");
      return Debug.Interpreter(Debug, Event.State);
    case DebugOperation::EvaluationStarted:
      Debug.evaluationStarted(Event.State, Event.Source);
      return true;
    case DebugOperation::EvaluationEnded:
      Debug.evaluationEnded(Event.State, Event.Source, Event.Invalid,
                            Event.Value);
      return true;
    }
    llvm_unreachable("unknown constant interpreter debug operation");
  });
}

DebugSource::DebugSource(SourceInfo Source)
    : Statement(Source.asStmt()), Declaration(Source.asDecl()) {}

SourceLocation DebugSource::getLoc() const {
  if (Statement)
    return Statement->getBeginLoc();
  return Declaration ? Declaration->getLocation() : SourceLocation();
}

SourceRange DebugSource::getRange() const {
  if (Statement)
    return Statement->getSourceRange();
  return Declaration ? Declaration->getSourceRange() : SourceRange();
}

const Expr *DebugSource::asExpr() const {
  return dyn_cast_or_null<Expr>(Statement);
}

static const InterpFrame *getFrame(const DebugStop &Stop, unsigned Index) {
  const InterpFrame *Frame = Stop.Frame;
  while (Frame && Index--)
    Frame = Frame->Caller;
  return Frame;
}

unsigned DebugStop::getFrameCount() const {
  unsigned Count = 0;
  for (const InterpFrame *F = Frame; F; F = F->Caller)
    ++Count;
  return Count;
}

std::string DebugStop::getFrameName(unsigned Index) const {
  if (const InterpFrame *F = getFrame(*this, Index))
    return F->getName();
  return {};
}

SourceRange DebugStop::getFrameRange(unsigned Index) const {
  if (Index == 0)
    return Source.getRange();
  if (const InterpFrame *F = getFrame(*this, Index - 1))
    return F->getCallRange();
  return {};
}

void DebugStop::visitFrameVariables(unsigned Index, void *Context,
                                    VariableHandler Handler) const {
  const InterpFrame *F = getFrame(*this, Index);
  if (!F || !F->getFunction())
    return;

  const Function *Func = F->getFunction();
  if (const FunctionDecl *FD = Func->getDecl()) {
    unsigned Count =
        std::min<unsigned>(FD->getNumParams(), Func->getNumWrittenParams());
    for (unsigned I = 0; I != Count; ++I) {
      Pointer P = const_cast<InterpFrame *>(F)->getParamPointer(I);
      Handler(Context,
              DebugVariable(const_cast<Block *>(P.block()), FD->getParamDecl(I),
                            DebugVariableKind::Argument));
    }
  }

  for (const Scope &Scope : Func->scopes()) {
    for (const Scope::Local &Local : Scope.locals()) {
      const ValueDecl *Declaration = Local.Desc->asValueDecl();
      if (Declaration)
        Handler(Context, DebugVariable(F->getLocalBlock(Local.Offset),
                                       Declaration, DebugVariableKind::Local));
    }
  }
}

void DebugStop::visitStack(void *Context, StackHandler Handler) const {
  if (!State)
    return;
  struct VisitorState {
    void *Context;
    StackHandler Handler;
  } Visitor{Context, Handler};
  State->Stk.visitItems(&Visitor, [](void *Opaque, unsigned Index,
                                     PrimType Type, void *Storage,
                                     size_t Size) {
    auto &V = *static_cast<VisitorState *>(Opaque);
    V.Handler(V.Context, DebugStackValue(Index, Type, Storage, Size));
  });
}

void DebugStop::visitAllocations(void *Context,
                                 AllocationHandler Handler) const {
  if (!State)
    return;
  const DynamicAllocator *Allocator = State->getAllocatorIfPresent();
  if (!Allocator)
    return;
  struct VisitorState {
    void *Context;
    AllocationHandler Handler;
  } Visitor{Context, Handler};
  Allocator->visitAllocations(&Visitor, [](void *Opaque, const Expr *Source,
                                           Block *Storage,
                                           DynamicAllocator::Form Form,
                                           bool Alive) {
    auto &V = *static_cast<VisitorState *>(Opaque);
    V.Handler(V.Context, DebugAllocation(Storage, Source,
                                         static_cast<unsigned>(Form), Alive));
  });
}

llvm::StringRef DebugVariable::getName() const {
  return Declaration->getName();
}

QualType DebugVariable::getType() const { return Declaration->getType(); }

template <typename T> static void setInteger(Block *B, const APSInt &Value) {
  constexpr unsigned Size = T::bitWidth() / 8;
  uint64_t Raw = Value.extOrTrunc(T::bitWidth()).getZExtValue();
  std::byte Bytes[Size];
  std::memcpy(Bytes, &Raw, Size);
  B->deref<T>() = T::bitcastFromMemory(Bytes, T::bitWidth());
}

bool DebugVariable::hasValue() const {
  auto *B = static_cast<Block *>(Storage);
  Pointer P(B);
  return B->isInitialized() && P.getLifetime() == Lifetime::Started &&
         P.isInitialized();
}

bool DebugVariable::getValue(APValue &Value) const {
  if (!hasValue())
    return false;
  auto *B = static_cast<Block *>(Storage);
  const Descriptor *Desc = B->getDescriptor();
  if (!Desc->isPrimitive())
    return false;
  const ASTContext &AST = Declaration->getASTContext();
  TYPE_SWITCH(Desc->getPrimType(), Value = B->deref<T>().toAPValue(AST));
  return true;
}

bool DebugVariable::setValue(const APValue &Value) {
  if (!hasValue())
    return false;
  auto *B = static_cast<Block *>(Storage);
  const Descriptor *Desc = B->getDescriptor();
  if (!Desc->isPrimitive())
    return false;

  PrimType Type = Desc->getPrimType();
  if (Type == PT_Bool && Value.isInt()) {
    B->deref<Boolean>() = Boolean(!Value.getInt().isZero());
    return true;
  }
  if (Type == PT_Uint8 && Value.isInt()) {
    B->deref<Char<false>>() = Char<false>(Value.getInt());
    return true;
  }
  if (Type == PT_Sint8 && Value.isInt()) {
    B->deref<Char<true>>() = Char<true>(Value.getInt());
    return true;
  }
  if (Value.isInt()) {
    const APSInt &Integer = Value.getInt();
    switch (Type) {
    case PT_Sint16:
      setInteger<Integral<16, true>>(B, Integer);
      return true;
    case PT_Uint16:
      setInteger<Integral<16, false>>(B, Integer);
      return true;
    case PT_Sint32:
      setInteger<Integral<32, true>>(B, Integer);
      return true;
    case PT_Uint32:
      setInteger<Integral<32, false>>(B, Integer);
      return true;
    case PT_Sint64:
      setInteger<Integral<64, true>>(B, Integer);
      return true;
    case PT_Uint64:
      setInteger<Integral<64, false>>(B, Integer);
      return true;
    case PT_IntAPS:
      B->deref<IntegralAP<true>>().copy(
          Integer.extOrTrunc(B->deref<IntegralAP<true>>().bitWidth()));
      return true;
    case PT_IntAP:
      B->deref<IntegralAP<false>>().copy(
          Integer.extOrTrunc(B->deref<IntegralAP<false>>().bitWidth()));
      return true;
    default:
      break;
    }
  }
  if (Type == PT_Float && Value.isFloat()) {
    B->deref<Floating>().copy(Value.getFloat());
    return true;
  }
  return false;
}

bool DebugVariable::readValueBytes(
    llvm::SmallVectorImpl<uint8_t> &Bytes) const {
  if (!hasValue())
    return false;
  auto *B = static_cast<Block *>(Storage);
  const Descriptor *Desc = B->getDescriptor();
  unsigned Size = Desc->getSize();
  if (Size == 0)
    return false;
  Bytes.resize(Size);
  std::memcpy(Bytes.data(), B->data(), Size);
  return true;
}

uintptr_t DebugVariable::getMemoryAddress() const {
  return reinterpret_cast<uintptr_t>(static_cast<Block *>(Storage)->data());
}

std::string DebugStackValue::getTypeName() const {
  static constexpr llvm::StringLiteral Names[] = {
      "sint8",  "uint8",       "sint16", "uint16",  "sint32",
      "uint32", "sint64",      "uint64", "uint-ap", "int-ap",
      "bool",   "fixed-point", "float",  "pointer", "member-pointer"};
  return Names[static_cast<unsigned>(Type)].str();
}

std::string DebugStackValue::getValueText() const {
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  TYPE_SWITCH(Type, OS << *static_cast<const T *>(Storage));
  return Text;
}

bool DebugStackValue::isWritable() const {
  return isIntegerOrBoolType(Type) || Type == PT_Float;
}

bool DebugStackValue::getValue(const ASTContext &AST, APValue &Value) const {
  TYPE_SWITCH(Type, Value = static_cast<const T *>(Storage)->toAPValue(AST));
  return true;
}

bool DebugStackValue::setValue(const APValue &Value) const {
  if (Type == PT_Bool && Value.isInt()) {
    *static_cast<Boolean *>(Storage) = Boolean(!Value.getInt().isZero());
    return true;
  }
  if (Type == PT_Uint8 && Value.isInt()) {
    *static_cast<Char<false> *>(Storage) = Char<false>(Value.getInt());
    return true;
  }
  if (Type == PT_Sint8 && Value.isInt()) {
    *static_cast<Char<true> *>(Storage) = Char<true>(Value.getInt());
    return true;
  }
  if (Value.isInt()) {
    const APSInt &Integer = Value.getInt();
    switch (Type) {
    case PT_Sint16:
      *static_cast<Integral<16, true> *>(Storage) = Integral<16, true>(Integer);
      return true;
    case PT_Uint16:
      *static_cast<Integral<16, false> *>(Storage) =
          Integral<16, false>(Integer);
      return true;
    case PT_Sint32:
      *static_cast<Integral<32, true> *>(Storage) = Integral<32, true>(Integer);
      return true;
    case PT_Uint32:
      *static_cast<Integral<32, false> *>(Storage) =
          Integral<32, false>(Integer);
      return true;
    case PT_Sint64:
      *static_cast<Integral<64, true> *>(Storage) = Integral<64, true>(Integer);
      return true;
    case PT_Uint64:
      *static_cast<Integral<64, false> *>(Storage) =
          Integral<64, false>(Integer);
      return true;
    case PT_IntAPS:
      static_cast<IntegralAP<true> *>(Storage)->copy(Integer.extOrTrunc(
          static_cast<IntegralAP<true> *>(Storage)->bitWidth()));
      return true;
    case PT_IntAP:
      static_cast<IntegralAP<false> *>(Storage)->copy(Integer.extOrTrunc(
          static_cast<IntegralAP<false> *>(Storage)->bitWidth()));
      return true;
    default:
      break;
    }
  }
  if (Type == PT_Float && Value.isFloat()) {
    static_cast<Floating *>(Storage)->copy(Value.getFloat());
    return true;
  }
  return false;
}

void DebugStackValue::readBytes(llvm::SmallVectorImpl<uint8_t> &Bytes) const {
  Bytes.resize(Size);
  std::memcpy(Bytes.data(), Storage, Size);
}

uintptr_t DebugStackValue::getMemoryAddress() const {
  return reinterpret_cast<uintptr_t>(Storage);
}

DebugSource DebugAllocation::getSource() const { return Source; }

std::string DebugAllocation::getFormName() const {
  if (!Alive)
    return "delete";
  switch (static_cast<DynamicAllocator::Form>(Form)) {
  case DynamicAllocator::Form::NonArray:
    return "new";
  case DynamicAllocator::Form::Array:
    return "new[]";
  case DynamicAllocator::Form::Operator:
    return "operator new";
  }
  llvm_unreachable("unknown allocation form");
}

void DebugAllocation::readBytes(llvm::SmallVectorImpl<uint8_t> &Bytes) const {
  const auto *B = static_cast<const Block *>(Storage);
  unsigned Size = B->getDescriptor()->getSize();
  Bytes.resize(Size);
  std::memcpy(Bytes.data(), B->data(), Size);
}

uintptr_t DebugAllocation::getMemoryAddress() const {
  return reinterpret_cast<uintptr_t>(static_cast<Block *>(Storage)->data());
}

static bool consumesReturnValue(uint32_t Operation) {
  return (Operation >= OP_RetSint8 && Operation <= OP_RetFloat) ||
         Operation == OP_RetValue;
}

static std::optional<std::string>
getReturnValue(InterpState &S, SourceInfo Source, uint32_t Operation) {
  if (!consumesReturnValue(Operation))
    return std::nullopt;

  const auto *RS = dyn_cast_if_present<ReturnStmt>(Source.asStmt());
  const Expr *E = RS ? RS->getRetValue() : nullptr;
  if (!E)
    return std::nullopt;

  OptPrimType Prim = S.getContext().classify(E->getType());
  if (!Prim || isPtrType(*Prim))
    return std::nullopt;

  APValue Value;
  TYPE_SWITCH(*Prim, { Value = S.Stk.peek<T>().toAPValue(S.getASTContext()); });
  return Value.getAsString(S.getASTContext(), E->getType());
}

static std::optional<bool> getConditionValue(InterpState &S,
                                             uint32_t Operation) {
  if (Operation != OP_Jt && Operation != OP_Jf)
    return std::nullopt;
  return static_cast<bool>(S.Stk.peek<Boolean>());
}

static bool producesInspectableValue(llvm::StringRef Name) {
  if (Name.contains("Inc") && Name.contains("Pop"))
    return false;
  if (Name.contains("Dec") && Name.contains("Pop"))
    return false;
  return Name.starts_with("Const") || Name.starts_with("Push") ||
         Name.starts_with("Load") || Name.starts_with("GetLocal") ||
         Name.starts_with("GetParam") || Name.starts_with("GetGlobal") ||
         Name.starts_with("GetField") || Name.starts_with("GetThisField") ||
         Name.starts_with("Add") || Name.starts_with("Sub") ||
         Name.starts_with("Mul") || Name.starts_with("Div") ||
         Name.starts_with("Rem") || Name.starts_with("Bit") ||
         Name.starts_with("Shl") || Name.starts_with("Shr") ||
         Name.starts_with("Shift") || Name.starts_with("Inc") ||
         Name.starts_with("Dec") || Name.starts_with("Neg") ||
         Name.starts_with("Comp") || Name.starts_with("Inv") ||
         Name.starts_with("CMP") || Name.starts_with("EQ") ||
         Name.starts_with("NE") || Name.starts_with("LT") ||
         Name.starts_with("LE") || Name.starts_with("GT") ||
         Name.starts_with("GE") || Name.starts_with("Cast");
}

static std::optional<std::string>
getCompletedValue(InterpState &S, SourceInfo Source, uint32_t Operation) {
  const Expr *E = dyn_cast_if_present<Expr>(Source.asStmt());
  if (!E || !producesInspectableValue(debugOperationName(Operation)))
    return std::nullopt;

  OptPrimType Prim = S.getContext().classify(E->getType());
  if (!Prim || isPtrType(*Prim) || S.Stk.peekType() != Prim)
    return std::nullopt;

  APValue Value;
  TYPE_SWITCH(*Prim, { Value = S.Stk.peek<T>().toAPValue(S.getASTContext()); });
  return Value.getAsString(S.getASTContext(), E->getType());
}

static std::optional<std::string> getRecalledValue(SourceInfo Source,
                                                   const ASTContext &Ctx) {
  const auto *CE = dyn_cast_if_present<ConstantExpr>(Source.asStmt());
  if (!CE || !CE->hasAPValueResult())
    return std::nullopt;

  APValue Value = CE->getAPValueResult();
  if (!Value.isInt() && !Value.isFloat() && !Value.isFixedPoint())
    return std::nullopt;
  return Value.getAsString(Ctx, CE->getType());
}

bool DebugState::shouldStop(const InterpState &S, SourceInfo Current) const {
  const unsigned Depth = S.Current ? S.Current->getDepth() : 0;
  return shouldStop(Current, Depth);
}

bool DebugState::shouldStop(DebugSource Current, unsigned Depth) const {
  if (breakpointMatches(Current))
    return true;

  switch (StepKind) {
  case DebugStepKind::Continue:
    return false;
  case DebugStepKind::Into:
    return StepByOpcode ? (StopAtStartInstruction ||
                           InstructionCount != StartInstruction)
                        : Current != StartSource;
  case DebugStepKind::Over:
    return Depth <= StartDepth &&
           (StepByOpcode ? (StopAtStartInstruction ||
                            InstructionCount != StartInstruction)
                         : Current != StartSource);
  case DebugStepKind::Out:
    return Depth < StartDepth;
  }
  llvm_unreachable("invalid debug step kind");
}

bool DebugState::breakpointMatches(DebugSource Source) const {
  return llvm::is_contained(Breakpoints, Source);
}

bool DebugState::atStepPoint(InterpState &S, SourceInfo Current,
                             uint32_t Operation, std::string OperationText,
                             std::string OperationBytes) {
  if (AbortRequested)
    return false;

  const unsigned Depth = S.Current ? S.Current->getDepth() : 0;
  std::optional<std::string> ReturnValue =
      getReturnValue(S, Current, Operation);
  unsigned EvaluationID = EvaluationIDs.lookup(S.EvalID);
  if (EvaluationID == 0)
    return true;
  bool Visible = !FilterPoint ||
                 FilterPoint(PointFilterContext, Current, S.getASTContext());
  if (OnPoint && Visible) {
    DebugPoint Point;
    Point.Source = Current;
    Point.Instruction = InstructionCount;
    Point.EvaluationInstruction =
        InstructionCount - EvaluationStartInstructions.lookup(S.EvalID);
    Point.Depth = Depth;
    Point.EvaluationID = EvaluationID;
    Point.Operation = Operation;
    Point.Context = &S.getASTContext();
    Point.DebuggerCaused = IsDebuggerCaused;
    Point.OperationText = std::move(OperationText);
    Point.OperationBytes = std::move(OperationBytes);
    Point.RecalledValue = getRecalledValue(Current, S.getASTContext());
    Point.InputValue = std::move(ReturnValue);
    Point.ConditionValue = getConditionValue(S, Operation);
    if (S.Current) {
      Point.Function = S.Current->getCallee();
      if (!S.Current->isBottomFrame())
        Point.CallRange = S.Current->getCallRange();
    }
    OnPoint(PointContext, Point);
  }

  if (!shouldStop(Current, Depth))
    return true;
  return stopped(S, Current, Operation);
}

void DebugState::completedStep(InterpState &S, SourceInfo Current,
                               uint32_t Operation, uint64_t Instruction) {
  if (!OnPointResult || EvaluationIDs.lookup(S.EvalID) == 0)
    return;
  if (FilterPoint &&
      !FilterPoint(PointFilterContext, Current, S.getASTContext()))
    return;
  if (std::optional<std::string> Value =
          getCompletedValue(S, Current, Operation))
    OnPointResult(
        PointResultContext, EvaluationIDs.lookup(S.EvalID), Instruction,
        Instruction - EvaluationStartInstructions.lookup(S.EvalID), *Value);
}

void DebugState::evaluationStarted(InterpState &S, SourceInfo Source) {
  DebugEvaluationKind Kind = DebugEvaluationKind::Expression;
  if (S.EvalKind == EvaluationKind::Dtor)
    Kind = DebugEvaluationKind::Destruction;
  else if (Source.asDecl())
    Kind = DebugEvaluationKind::Initializer;
  evaluationStarted(S, Kind, getDebugEvaluationMode(S), Source,
                    S.inConstantContext(), S.diagnosing());
}

void DebugState::evaluationEnded(InterpState &S, SourceInfo Source,
                                 bool Invalid, const APValue *Value) {
  DebugEvaluationStatus Status = DebugEvaluationStatus::Completed;
  if (isAborted())
    Status = DebugEvaluationStatus::Aborted;
  else if (Invalid)
    Status = DebugEvaluationStatus::Invalid;

  std::optional<std::string> DisplayValue;
  QualType Type = Source.asDecl() ? cast<ValueDecl>(Source.asDecl())->getType()
                                  : Source.asExpr()->getType();
  if (Value && !Type.isNull())
    DisplayValue = Value->getAsString(S.getASTContext(), Type);
  unsigned ID = EvaluationIDs.lookup(S.EvalID);
  evaluationEnded(Source, S.EvalID, ID, Status, std::move(DisplayValue));
  EvaluationIDs.erase(S.EvalID);
  EvaluationStartInstructions.erase(S.EvalID);
}

void DebugState::evaluationStarted(InterpState &S, DebugEvaluationKind Kind,
                                   DebugEvaluationMode Mode, SourceInfo Source,
                                   bool InConstantContext,
                                   bool HasDiagnostics) {
  SourceLocation RequiredAt =
      EvaluationLocation ? EvaluationLocation(EvaluationLocationContext)
                         : SourceLocation();
  if (RequiredAt.isInvalid())
    RequiredAt = Source.getLoc();
  if (FilterEvaluation &&
      !FilterEvaluation(EvaluationFilterContext, Kind, Mode, Source,
                        InConstantContext, HasDiagnostics)) {
    if (OnFilteredEvaluation) {
      DebugEvaluation Evaluation;
      Evaluation.Source = Source;
      Evaluation.RequiredAt = RequiredAt;
      Evaluation.Instruction = InstructionCount;
      Evaluation.ID = ++NextEvaluationID;
      Evaluation.Kind = Kind;
      Evaluation.Mode = Mode;
      Evaluation.HasDiagnostics = HasDiagnostics;
      FilteredEvaluations[S.EvalID] = std::move(Evaluation);
    }
    return;
  }

  unsigned ID = ++NextEvaluationID;
  if (OnEvaluation) {
    DebugEvaluation Evaluation;
    Evaluation.Source = Source;
    Evaluation.RequiredAt = RequiredAt;
    Evaluation.Instruction = InstructionCount;
    Evaluation.ID = ID;
    Evaluation.Kind = Kind;
    Evaluation.Mode = Mode;
    Evaluation.HasDiagnostics = HasDiagnostics;
    OnEvaluation(EvaluationContext, Evaluation);
  }
  EvaluationIDs[S.EvalID] = ID;
  EvaluationStartInstructions[S.EvalID] = InstructionCount;
  if (!IsDebuggerCaused)
    stopped(S, Source, DebugPoint::NoOperation);
}

void DebugState::evaluationEnded(SourceInfo Source, unsigned EvaluationKey,
                                 unsigned ID, DebugEvaluationStatus Status,
                                 std::optional<std::string> Value) {
  if (ID == 0) {
    auto It = FilteredEvaluations.find(EvaluationKey);
    if (OnFilteredEvaluation && It != FilteredEvaluations.end()) {
      DebugEvaluation Evaluation = std::move(It->second);
      FilteredEvaluations.erase(It);
      Evaluation.Source = Source;
      Evaluation.Instruction = InstructionCount;
      Evaluation.Phase = DebugEvaluationPhase::End;
      Evaluation.Status = Status;
      Evaluation.Value = std::move(Value);
      OnFilteredEvaluation(FilteredEvaluationContext, Evaluation);
    }
    return;
  }
  if (OnEvaluation) {
    DebugEvaluation Evaluation;
    Evaluation.Source = Source;
    Evaluation.RequiredAt = Source.getLoc();
    Evaluation.Instruction = InstructionCount;
    Evaluation.ID = ID;
    Evaluation.Phase = DebugEvaluationPhase::End;
    Evaluation.Status = Status;
    Evaluation.Value = std::move(Value);
    OnEvaluation(EvaluationContext, Evaluation);
  }
}

DebugEvaluationMode clang::interp::getDebugEvaluationMode(const State &S) {
  if (S.CheckingPotentialConstantExpression)
    return DebugEvaluationMode::PotentialConstantExpression;

  switch (S.EvalMode) {
  case EvaluationMode::ConstantExpression:
    return DebugEvaluationMode::ConstantExpression;
  case EvaluationMode::ConstantExpressionUnevaluated:
    return DebugEvaluationMode::ConstantExpressionUnevaluated;
  case EvaluationMode::ConstantFold:
    return DebugEvaluationMode::ConstantFold;
  case EvaluationMode::IgnoreSideEffects:
    return DebugEvaluationMode::IgnoreSideEffects;
  }
  llvm_unreachable("invalid evaluation mode");
}

bool DebugState::stopped(InterpState &S, SourceInfo Current,
                         uint32_t Operation) {
  if (!Handler)
    return true;

  const unsigned Depth = S.Current ? S.Current->getDepth() : 0;
  const DebugStopReason Reason = breakpointMatches(Current)
                                     ? DebugStopReason::Breakpoint
                                     : DebugStopReason::Step;
  AbortRequested =
      Handler(HandlerContext, {Current, S.Current, Depth, Reason, Operation,
                               &S}) == DebugAction::AbortEvaluation;
  return !AbortRequested;
}
