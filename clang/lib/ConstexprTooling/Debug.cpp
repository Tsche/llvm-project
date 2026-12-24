//===--- Debug.cpp - Debugging support for the constexpr VM -----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Debug.h"
#include "Boolean.h"
#include "Char.h"
#include "Context.h"
#include "Disassembly.h"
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
#include <iterator>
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
  assert(!Attached && "debugger already attached");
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
  Attached = new Registration{&ByteCode, this};
  ByteCode.getASTContext().AddDeallocation(
      [](void *Opaque) {
        auto *Token = static_cast<Registration *>(Opaque);
        if (Token->Owner)
          Token->Owner->detach(*Token->ByteCode);
        delete Token;
      },
      Attached);
}

DebugState::~DebugState() {
  if (Attached)
    detach(*Attached->ByteCode);
}

void DebugState::detach(Context &ByteCode) {
  assert(Attached && Attached->ByteCode == &ByteCode &&
         "detaching a different interpreter context");
  ByteCode.clearDebugger(this);
  Attached->Owner = nullptr;
  Attached = nullptr;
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

const FunctionDecl *DebugStop::getFunction() const {
  return Frame ? Frame->getCallee() : nullptr;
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

static bool visitBytecode(const InterpFrame *F, CodePtr PC, unsigned Limit,
                          void *Context, DebugStop::BytecodeHandler Handler) {
  const Function &Function = *F->getFunction();
  for (unsigned Count = 0; PC != Function.getCodeEnd(); ++Count) {
    if (Count == Limit)
      return true;
    CodePtr Next;
    std::string Bytes;
    std::string Text =
        constexpr_tools::disassembleInstruction(Function, PC, Bytes, &Next);
    if (!Next || Next <= PC)
      return true;
    CodePtr SourcePC = PC;
    SourcePC.read<Opcode>();
    Handler(Context, PC - Function.getCodeBegin(), F->getSource(SourcePC), Text,
            Bytes);
    PC = Next;
  }
  return false;
}

bool DebugStop::visitFrameBytecode(unsigned Index, void *Context,
                                   BytecodeHandler Handler) const {
  const InterpFrame *F = getFrame(*this, Index);
  if (!F || !F->getFunction() || !F->getFunction()->hasBody())
    return false;
  return visitBytecode(F, F->getFunction()->getCodeBegin(), 4096, Context,
                       Handler);
}

void DebugStop::visitUpcomingBytecode(unsigned Limit, void *Context,
                                      BytecodeHandler Handler) const {
  if (!State || !Frame || Operation == DebugPoint::NoOperation ||
      !Frame->getFunction() || !Frame->getFunction()->hasBody())
    return;
  // interpretDebug has read the opcode but has not consumed its operands.
  visitBytecode(Frame, State->PC - align(sizeof(Opcode)), Limit, Context,
                Handler);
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
      if (Block *Storage = F->getParamBlockIfInitialized(I)) {
        Handler(Context, DebugVariable(Storage, FD->getParamDecl(I),
                                       DebugVariableKind::Argument));
      } else {
        PrimType Type = Func->getParamDescriptor(I).T;
        TYPE_SWITCH(Type, {
          Handler(Context, DebugVariable(const_cast<T *>(&F->getParam<T>(I)),
                                         FD->getParamDecl(I),
                                         DebugVariableKind::Argument, Type));
        });
      }
    }
  }

  for (const Scope &Scope : Func->scopes()) {
    for (const Scope::Local &Local : Scope.locals()) {
      const ValueDecl *Declaration = Local.Desc->asValueDecl();
      if (Declaration)
        if (Block *Storage = F->getLocalBlockIfInitialized(Local.Offset))
          Handler(Context, DebugVariable(Storage, Declaration,
                                         DebugVariableKind::Local));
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

DebugSource DebugVariable::getSource() const { return Declaration; }

QualType DebugVariable::getType() const { return Declaration->getType(); }

bool DebugVariable::isAlive() const {
  if (StackType)
    return true;
  auto *B = static_cast<Block *>(Storage);
  if (!B->isInitialized() || B->isDead())
    return false;
  Pointer P(B);
  return P.getLifetime() == Lifetime::Started;
}

bool DebugVariable::isInitialized() const {
  if (StackType)
    return true;
  auto *B = static_cast<Block *>(Storage);
  return B->isInitialized() && !B->isDead() && Pointer(B).isInitialized();
}

static std::optional<bool> initializationState(const Block *B) {
  if (!B->isInitialized() || B->isDead())
    return false;
  Pointer P(const_cast<Block *>(B));
  const Descriptor *Desc = B->getDescriptor();
  if (Desc->isPrimitive())
    return P.isInitialized();
  if (Desc->isPrimitiveArray() && !Desc->isUnknownSizeArray() && P.isArrayRoot())
    return P.allElementsInitialized();
  return std::nullopt;
}

std::optional<bool> DebugVariable::getInitializationState() const {
  return StackType ? std::optional(true)
                   : initializationState(static_cast<const Block *>(Storage));
}

bool DebugVariable::hasValue() const {
  return isAlive() && isInitialized();
}

bool DebugVariable::getValue(APValue &Value) const {
  if (!hasValue())
    return false;
  const ASTContext &AST = Declaration->getASTContext();
  if (StackType) {
    TYPE_SWITCH(*StackType,
                Value = static_cast<const T *>(Storage)->toAPValue(AST));
    return true;
  }
  auto *B = static_cast<Block *>(Storage);
  const Descriptor *Desc = B->getDescriptor();
  if (!Desc->isPrimitive())
    return false;
  TYPE_SWITCH(Desc->getPrimType(), Value = B->deref<T>().toAPValue(AST));
  return true;
}

static bool setScalarValue(PrimType Type, void *Storage, const APValue &Value) {
  if (Type == PT_Bool && Value.isInt()) {
    *static_cast<Boolean *>(Storage) = Boolean(!Value.getInt().isZero());
    return true;
  }
  if (Type == PT_Uint8 && Value.isInt()) {
    *static_cast<Char<false> *>(Storage) =
        Char<false>(Value.getInt().extOrTrunc(8));
    return true;
  }
  if (Type == PT_Sint8 && Value.isInt()) {
    *static_cast<Char<true> *>(Storage) =
        Char<true>(Value.getInt().extOrTrunc(8));
    return true;
  }
  if (Value.isInt()) {
    const APSInt &Integer = Value.getInt();
    switch (Type) {
    case PT_Sint16:
      *static_cast<Integral<16, true> *>(Storage) =
          Integral<16, true>(Integer.extOrTrunc(16));
      return true;
    case PT_Uint16:
      *static_cast<Integral<16, false> *>(Storage) =
          Integral<16, false>(Integer.extOrTrunc(16));
      return true;
    case PT_Sint32:
      *static_cast<Integral<32, true> *>(Storage) =
          Integral<32, true>(Integer.extOrTrunc(32));
      return true;
    case PT_Uint32:
      *static_cast<Integral<32, false> *>(Storage) =
          Integral<32, false>(Integer.extOrTrunc(32));
      return true;
    case PT_Sint64:
      *static_cast<Integral<64, true> *>(Storage) =
          Integral<64, true>(Integer.extOrTrunc(64));
      return true;
    case PT_Uint64:
      *static_cast<Integral<64, false> *>(Storage) =
          Integral<64, false>(Integer.extOrTrunc(64));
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

bool DebugVariable::setValue(const APValue &Value) {
  if (!hasValue())
    return false;
  if (StackType)
    return setScalarValue(*StackType, Storage, Value);
  auto *B = static_cast<Block *>(Storage);
  const Descriptor *Desc = B->getDescriptor();
  if (!Desc->isPrimitive())
    return false;

  return setScalarValue(Desc->getPrimType(), B->data(), Value);
}

bool DebugVariable::readValueBytes(llvm::SmallVectorImpl<uint8_t> &Bytes,
                                   size_t Limit) const {
  if (!hasValue())
    return false;
  if (StackType) {
    Bytes.resize(std::min(getStorageSize(), Limit));
    std::memcpy(Bytes.data(), Storage, Bytes.size());
    return true;
  }
  auto *B = static_cast<Block *>(Storage);
  const Descriptor *Desc = B->getDescriptor();
  // Aggregate storage can contain uninitialized subobjects and metadata.
  if (!Desc->isPrimitive())
    return false;
  unsigned Size = Desc->getSize();
  if (Size == 0)
    return false;
  Size = std::min<size_t>(Size, Limit);
  Bytes.resize(Size);
  std::memcpy(Bytes.data(), B->data(), Size);
  return true;
}

uintptr_t DebugVariable::getMemoryAddress() const {
  if (StackType)
    return reinterpret_cast<uintptr_t>(Storage);
  return reinterpret_cast<uintptr_t>(static_cast<Block *>(Storage)->data());
}

std::string DebugStackValue::getTypeName() const {
  static constexpr llvm::StringLiteral Names[] = {
      "sint8",   "uint8",   "sint16",         "uint16",
      "sint32",  "uint32",  "sint64",         "uint64",
      "uint-ap", "int-ap",  "bool",           "fixed-point",
      "float",   "pointer", "member-pointer", "reflection"};
  static_assert(std::size(Names) == PT_Reflect + 1,
                "update debugger names when adding a primitive type");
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
  return setScalarValue(Type, Storage, Value);
}

void DebugStackValue::readBytes(llvm::SmallVectorImpl<uint8_t> &Bytes,
                                size_t Limit) const {
  Bytes.resize(std::min(Size, Limit));
  std::memcpy(Bytes.data(), Storage, Bytes.size());
}

uintptr_t DebugStackValue::getMemoryAddress() const {
  return reinterpret_cast<uintptr_t>(Storage);
}

DebugSource DebugAllocation::getSource() const { return Source; }

std::optional<bool> DebugAllocation::getInitializationState() const {
  if (!Alive)
    return std::nullopt;
  return initializationState(static_cast<const Block *>(Storage));
}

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

void DebugAllocation::readBytes(llvm::SmallVectorImpl<uint8_t> &Bytes,
                                size_t Limit) const {
  if (!Alive) {
    Bytes.clear();
    return;
  }
  const auto *B = static_cast<const Block *>(Storage);
  if (!B->isInitialized() || !B->getDescriptor()->isPrimitive()) {
    Bytes.clear();
    return;
  }
  Pointer P(const_cast<Block *>(B));
  if (P.getLifetime() != Lifetime::Started || !P.isInitialized()) {
    Bytes.clear();
    return;
  }
  size_t Size = std::min(getStorageSize(), Limit);
  Bytes.resize(Size);
  std::memcpy(Bytes.data(), B->data(), Size);
}

uintptr_t DebugAllocation::getMemoryAddress() const {
  return reinterpret_cast<uintptr_t>(static_cast<Block *>(Storage)->data());
}

static DebugPointerTarget describePointer(const Pointer &P) {
  if (P.isZero())
    return {0, 0, true, false};
  if (!P.isBlockPointer())
    return {};
  return {reinterpret_cast<uintptr_t>(P.block()->data()), P.getOffset(), false,
          P.isLive()};
}

size_t DebugVariable::getStorageSize() const {
  if (StackType)
    return primSize(*StackType);
  const auto *Desc = static_cast<const Block *>(Storage)->getDescriptor();
  return Desc->isUnknownSizeArray() ? 0 : Desc->getSize();
}

std::optional<DebugPointerTarget> DebugVariable::getPointerTarget() const {
  if (StackType) {
    if (*StackType != PT_Ptr)
      return std::nullopt;
    return describePointer(*static_cast<const Pointer *>(Storage));
  }
  const auto *B = static_cast<const Block *>(Storage);
  if (!hasValue() || !B->getDescriptor()->isPrimitive() ||
      B->getDescriptor()->getPrimType() != PT_Ptr)
    return std::nullopt;
  return describePointer(B->deref<Pointer>());
}

std::optional<DebugPointerTarget> DebugStackValue::getPointerTarget() const {
  if (Type != PT_Ptr)
    return std::nullopt;
  return describePointer(*static_cast<const Pointer *>(Storage));
}

size_t DebugAllocation::getStorageSize() const {
  const auto *Desc = static_cast<const Block *>(Storage)->getDescriptor();
  return Desc->isUnknownSizeArray() ? 0 : Desc->getSize();
}

std::string DebugAllocation::getTypeName() const {
  QualType Type =
      static_cast<const Block *>(Storage)->getDescriptor()->getType();
  std::string Name =
      Type.isNull() ? "<interpreter object>" : Type.getAsString();
  const auto *Desc = static_cast<const Block *>(Storage)->getDescriptor();
  if (Desc->isArray() && !Desc->isUnknownSizeArray())
    Name += "[" + std::to_string(Desc->getNumElems()) + "]";
  return Name;
}

std::string DebugAllocation::getValueText() const {
  if (!Alive)
    return "<deleted; storage retained by outstanding interpreter pointers>";
  const auto *B = static_cast<const Block *>(Storage);
  const auto *Desc = B->getDescriptor();
  if (!B->isInitialized())
    return "<uninitialized>";
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  if (Desc->isPrimitive()) {
    Pointer P(const_cast<Block *>(B));
    if (P.getLifetime() != Lifetime::Started || !P.isInitialized())
      return "<uninitialized>";
    TYPE_SWITCH(Desc->getPrimType(), OS << B->deref<T>());
  } else if (Desc->isPrimitiveArray() && !Desc->isUnknownSizeArray()) {
    OS << '[';
    for (unsigned I = 0, N = std::min(Desc->getNumElems(), 16u); I != N; ++I) {
      if (I)
        OS << ", ";
      Pointer P = Pointer(const_cast<Block *>(B)).atIndex(I);
      if (P.getLifetime() != Lifetime::Started || !P.isInitialized())
        OS << "?";
      else {
        TYPE_SWITCH(Desc->getPrimType(), OS << P.deref<T>());
      }
    }
    if (Desc->getNumElems() > 16)
      OS << ", …";
    OS << ']';
  } else
    OS << '<' << getTypeName() << '>';
  return Text;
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
  if (!Prim || isPtrType(*Prim) || S.Stk.peekType() != Prim)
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
  const unsigned Depth = S.FrameDepth;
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

void clang::interp::visitFunctionSources(
    const Function &F, llvm::function_ref<void(DebugSource)> Visit) {
  for (SourceInfo Info : F.getSources())
    Visit(Info);
}

bool DebugState::atStepPoint(InterpState &S, SourceInfo Current,
                             uint32_t Operation, std::string OperationText,
                             std::string OperationBytes) {
  if (AbortRequested)
    return false;

  const unsigned Depth = S.FrameDepth;
  auto Evaluation = Evaluations.find(&S);
  if (Evaluation == Evaluations.end() || !Evaluation->second.Visible)
    return true;
  unsigned EvaluationID = Evaluation->second.Begin.ID;
  bool Visible = !FilterPoint ||
                 FilterPoint(PointFilterContext, Current, S.getASTContext());
  if (OnLocation && Visible && S.Current && S.Current->getFunction())
    if (const auto *FD = S.Current->getCallee())
      OnLocation(LocationContext, *S.Current->getFunction(), *FD, Current);
  if (OnPoint && Visible) {
    DebugPoint Point;
    Point.Source = Current;
    Point.Instruction = InstructionCount;
    Point.EvaluationInstruction =
        InstructionCount - Evaluation->second.Begin.Instruction;
    Point.Depth = Depth;
    Point.EvaluationID = EvaluationID;
    Point.Operation = Operation;
    Point.Context = &S.getASTContext();
    Point.DebuggerCaused = IsDebuggerCaused;
    Point.OperationText = std::move(OperationText);
    Point.OperationBytes = std::move(OperationBytes);
    Point.RecalledValue = getRecalledValue(Current, S.getASTContext());
    Point.InputValue = getReturnValue(S, Current, Operation);
    Point.ConditionValue = getConditionValue(S, Operation);
    if (S.Current) {
      Point.Function = S.Current->getCallee();
      if (!S.Current->isBottomFrame())
        Point.CallRange = S.Current->getCallRange();
    }
    OnPoint(PointContext, Point);
  }

  if (!CheckEveryInstruction && !shouldStop(Current, Depth))
    return true;
  return stopped(S, Current, Operation);
}

void DebugState::completedStep(InterpState &S, SourceInfo Current,
                               uint32_t Operation, uint64_t Instruction) {
  auto Evaluation = Evaluations.find(&S);
  if (!OnPointResult || Evaluation == Evaluations.end() ||
      !Evaluation->second.Visible)
    return;
  if (FilterPoint &&
      !FilterPoint(PointFilterContext, Current, S.getASTContext()))
    return;
  if (std::optional<std::string> Value =
          getCompletedValue(S, Current, Operation))
    OnPointResult(PointResultContext, Evaluation->second.Begin.ID, Instruction,
                  Instruction - Evaluation->second.Begin.Instruction, *Value);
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
  if (Value && (OnObservedEvaluation || OnEvaluation || OnFilteredEvaluation)) {
    QualType Type;
    if (const auto *VD = dyn_cast_or_null<ValueDecl>(Source.asDecl()))
      Type = VD->getType();
    else if (const auto *E = Source.asExpr())
      Type = E->getType();
    if (!Type.isNull())
      DisplayValue = Value->getAsString(S.getASTContext(), Type);
  }
  auto It = Evaluations.find(&S);
  assert(It != Evaluations.end() && "evaluation ended without beginning");
  DebugEvaluation Evaluation = It->second.Begin;
  bool Visible = It->second.Visible;
  assert(!EvaluationStack.empty() && EvaluationStack.back() == &S &&
         "evaluations must end in nesting order");
  EvaluationStack.pop_back();
  Evaluations.erase(It);
  Evaluation.Phase = DebugEvaluationPhase::End;
  Evaluation.Instruction = InstructionCount;
  Evaluation.Status = Status;
  Evaluation.Value = std::move(DisplayValue);
  if (OnObservedEvaluation)
    OnObservedEvaluation(ObservedEvaluationContext, Evaluation);
  if (Visible && OnEvaluation)
    OnEvaluation(EvaluationContext, Evaluation);
  else if (!Visible && OnFilteredEvaluation)
    OnFilteredEvaluation(FilteredEvaluationContext, Evaluation);
}

void DebugState::evaluationStarted(InterpState &S, DebugEvaluationKind Kind,
                                   DebugEvaluationMode Mode, SourceInfo Source,
                                   bool InConstantContext,
                                   bool HasDiagnostics) {
  DebugEvaluation Evaluation;
  Evaluation.Source = Source;
  Evaluation.RequiredAt = EvaluationLocation
                              ? EvaluationLocation(EvaluationLocationContext)
                              : SourceLocation();
  if (Evaluation.RequiredAt.isInvalid())
    Evaluation.RequiredAt = Source.getLoc();
  Evaluation.Instruction = InstructionCount;
  Evaluation.ID = ++NextEvaluationID;
  if (!EvaluationStack.empty())
    Evaluation.ObservedParentID =
        Evaluations.find(EvaluationStack.back())->second.Begin.ID;
  for (const InterpState *Parent : llvm::reverse(EvaluationStack)) {
    const ActiveEvaluation &Active = Evaluations.find(Parent)->second;
    if (Active.Visible) {
      Evaluation.ParentID = Active.Begin.ID;
      break;
    }
  }
  Evaluation.Kind = Kind;
  Evaluation.Mode = Mode;
  Evaluation.HasDiagnostics = HasDiagnostics;
  bool Visible = Evaluation.ID == InspectEvaluationID || !FilterEvaluation ||
                 FilterEvaluation(EvaluationFilterContext, Kind, Mode, Source,
                                  InConstantContext, HasDiagnostics);
  auto Inserted =
      Evaluations.try_emplace(&S, ActiveEvaluation{Evaluation, Visible});
  assert(Inserted.second && "interpreter state already evaluating");
  (void)Inserted;
  EvaluationStack.push_back(&S);
  if (OnObservedEvaluation)
    OnObservedEvaluation(ObservedEvaluationContext, Evaluation);
  if (!Visible)
    return;
  if (OnEvaluation)
    OnEvaluation(EvaluationContext, Evaluation);
  if (!IsDebuggerCaused)
    stopped(S, Source, DebugPoint::NoOperation);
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

  const unsigned Depth = S.FrameDepth;
  const DebugStopReason Reason = breakpointMatches(Current)
                                     ? DebugStopReason::Breakpoint
                                     : DebugStopReason::Step;
  AbortRequested =
      Handler(HandlerContext, {Current, S.Current, Depth, Reason, Operation,
                               &S}) == DebugAction::AbortEvaluation;
  return !AbortRequested;
}
