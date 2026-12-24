//===--- ExecutionControl.cpp - Constexpr stepping policy ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/ExecutionControl.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/FileManager.h"
#include "clang/Basic/SourceManager.h"

namespace clang::constexpr_tools {
SourcePosition sourcePosition(ASTContext &AST, SourceLocation Loc) {
  if (Loc.isInvalid())
    return {};
  auto &SM = AST.getSourceManager();
  Loc = SM.getExpansionLoc(Loc);
  auto Entry = SM.getFileEntryRefForID(SM.getFileID(Loc));
  if (!Entry)
    return {};
  auto Path = Entry->getFileEntry().tryGetRealPathName();
  llvm::SmallString<256> Absolute(Path.empty() ? Entry->getName() : Path);
  SM.getFileManager().makeAbsolutePath(Absolute);
  return {Absolute.str().str(), SM.getSpellingLineNumber(Loc)};
}

static bool isInternalStepOperation(uint32_t Operation) {
  llvm::StringRef Name = interp::debugOperationName(Operation);
  return Name.starts_with("Const") || Name.starts_with("Push") ||
         Name.starts_with("Load") || Name.starts_with("Activate") ||
         Name.starts_with("Dup") || Name.starts_with("Pop") ||
         Name.starts_with("FinishInit") || Name.starts_with("EndInit") ||
         Name.starts_with("EnableLocal") || Name.starts_with("ExpandPtr") ||
         Name.starts_with("GetPtr") || Name.starts_with("GetRef") ||
         Name.starts_with("ArrayElem") || Name == "ArrayDecay";
}

unsigned visibleFrameCount(const interp::DebugStop &Stop) {
  unsigned Count = Stop.getFrameCount();
  if (Count && Stop.getFrameName(Count - 1) == "Bottom frame")
    --Count;
  return Count;
}

interp::DebugSource presentationSource(ASTContext *AST,
                                       interp::DebugSource Source) {
  if (!AST)
    return Source;
  const Stmt *Statement = Source.asStmt();
  const Expr *Logical = nullptr;
  if (const auto *If = dyn_cast_if_present<IfStmt>(Statement))
    Logical = If->getCond();
  else if (const auto *For = dyn_cast_if_present<ForStmt>(Statement))
    Logical =
        For->getCond() ? For->getCond() : dyn_cast_or_null<Expr>(For->getInc());
  else if (const auto *While = dyn_cast_if_present<WhileStmt>(Statement))
    Logical = While->getCond();
  else if (const auto *Do = dyn_cast_if_present<DoStmt>(Statement))
    Logical = Do->getCond();
  else if (const auto *Switch = dyn_cast_if_present<SwitchStmt>(Statement))
    Logical = Switch->getCond();
  else if (const auto *Return = dyn_cast_if_present<ReturnStmt>(Statement))
    Logical = Return->getRetValue();
  if (Logical)
    Source = Logical;

  const auto *Original = dyn_cast_if_present<Expr>(Source.asStmt());
  if (!Original)
    return Source;
  const Expr *Expression = Original->IgnoreUnlessSpelledInSource();
  DynTypedNode Current = DynTypedNode::create(*Original);
  while (true) {
    DynTypedNodeList Parents = AST->getParents(Current);
    if (Parents.size() != 1)
      return Expression;
    const auto *Parent = Parents[0].get<Expr>();
    if (!Parent) {
      // The outermost expression is the source-level stepping group. Its
      // bytecode children are sent together in expression mode.
      return Expression;
    }
    Current = Parents[0];
    const Expr *Spelled = Parent->IgnoreUnlessSpelledInSource();
    if (Spelled != Expression)
      Expression = Spelled;
  }
}

void ExecutionControl::resume(interp::DebugState &Debug,
                              const interp::DebugStop &Stop,
                              unsigned EvaluationID) {
  ResumeEvaluationID = EvaluationID;
  interp::DebugStepKind Step =
      Run == RunKind::Over  ? interp::DebugStepKind::Over
      : Run == RunKind::Out ? interp::DebugStepKind::Out
                            : interp::DebugStepKind::Into;
  Debug.step(Step, Stop.Source, Stop.Depth,
             Stop.Operation == interp::DebugPoint::NoOperation);
}

bool ExecutionControl::isBreakpoint(ASTContext &AST, SourceLocation Loc) {
  if (Breakpoints.empty())
    return false;
  auto [Path, Line] = sourcePosition(AST, Loc);
  auto File = Breakpoints.find(Path);
  if (File == Breakpoints.end() || !File->second.count(Line))
    return false;
  MatchedBreakpoint = {std::move(Path), Line};
  return true;
}

static bool isInSystemHeader(ASTContext *AST, interp::DebugSource Source) {
  if (!AST || !Source)
    return false;
  SourceLocation Loc = Source.getLoc();
  if (Loc.isInvalid())
    return false;
  const SourceManager &SM = AST->getSourceManager();
  return SM.isInSystemHeader(SM.getSpellingLoc(Loc)) ||
         SM.isInSystemHeader(SM.getExpansionLoc(Loc));
}

bool ExecutionControl::isFunctionHeaderBreakpoint(
    ASTContext *AST, const FunctionDecl *CurrentFunction,
    interp::DebugSource Presented, bool EnteredFrame) {
  if (!EnteredFrame || Breakpoints.empty())
    return false;
  // The interpreter reports the active function directly.  Prefer it over
  // walking AST parents: presentationSource() may have coalesced the first
  // bytecode operation to an expression whose parent chain does not retain
  // the FunctionDecl (notably for immediate functions).
  if (CurrentFunction && isBreakpoint(*AST, CurrentFunction->getBeginLoc()))
    return true;
  if (const auto *Function = dyn_cast_or_null<FunctionDecl>(Presented.asDecl()))
    return isBreakpoint(*AST, Function->getBeginLoc());
  if (!AST || (!Presented.asStmt() && !Presented.asDecl()))
    return false;

  DynTypedNode Current = Presented.asStmt()
                             ? DynTypedNode::create(*Presented.asStmt())
                             : DynTypedNode::create(*Presented.asDecl());
  while (true) {
    DynTypedNodeList Parents = AST->getParents(Current);
    if (Parents.size() != 1)
      return false;
    if (const auto *Function = Parents[0].get<FunctionDecl>())
      return isBreakpoint(*AST, Function->getBeginLoc());
    Current = Parents[0];
  }
}

bool isInsideStaticAssert(ASTContext *AST, interp::DebugSource Source) {
  if (!AST || (!Source.asStmt() && !Source.asDecl()))
    return false;
  if (isa_and_nonnull<StaticAssertDecl>(Source.asDecl()))
    return true;
  DynTypedNode Current = Source.asStmt()
                             ? DynTypedNode::create(*Source.asStmt())
                             : DynTypedNode::create(*Source.asDecl());
  while (true) {
    DynTypedNodeList Parents = AST->getParents(Current);
    if (Parents.size() != 1)
      break;
    if (Parents[0].get<StaticAssertDecl>())
      return true;
    Current = Parents[0];
  }

  // ConstantExpr wrappers created during evaluation are not always present
  // in ParentMapContext.  Fall back to source containment so a completed
  // evaluation keeps the static-assert classification it had in the source.
  class StaticAssertFinder final
      : public RecursiveASTVisitor<StaticAssertFinder> {
  public:
    StaticAssertFinder(const SourceManager &Sources, SourceRange Target)
        : Sources(Sources), Target(Target) {}

    bool VisitStaticAssertDecl(StaticAssertDecl *Assertion) {
      const Expr *Condition = Assertion->getAssertExpr();
      if (!Condition || Target.isInvalid())
        return true;
      SourceRange Outer =
          Sources.getExpansionRange(Condition->getSourceRange()).getAsRange();
      SourceRange Inner = Sources.getExpansionRange(Target).getAsRange();
      if (!Sources.isWrittenInSameFile(Outer.getBegin(), Inner.getBegin()) ||
          !Sources.isWrittenInSameFile(Outer.getEnd(), Inner.getEnd()))
        return true;
      Found =
          !Sources.isBeforeInTranslationUnit(Inner.getBegin(),
                                             Outer.getBegin()) &&
          !Sources.isBeforeInTranslationUnit(Outer.getEnd(), Inner.getEnd());
      return !Found;
    }

    bool found() const { return Found; }

  private:
    const SourceManager &Sources;
    SourceRange Target;
    bool Found = false;
  };

  StaticAssertFinder Finder(AST->getSourceManager(), Source.getRange());
  Finder.TraverseDecl(AST->getTranslationUnitDecl());
  return Finder.found();
}

void ExecutionControl::endEvaluation(interp::DebugState &Debug, unsigned ID) {
  if ((Run == RunKind::Over || Run == RunKind::Out) &&
      ResumeEvaluationID == ID) {
    // The next point may be in a suspended parent's VM, whose depth is
    // unrelated to the state that just ended. Complete the semantic step
    // at that boundary instead of comparing those depths.
    Run = RunKind::Into;
    ResumeEvaluationID = 0;
    Debug.step(interp::DebugStepKind::Into, {}, 0, true);
  }
}
ExecutionControl::Decision
ExecutionControl::check(ASTContext &Context, interp::DebugState &State,
                        const interp::DebugStop &Stop,
                        const interp::DebugEvaluation *Root,
                        interp::DebugSource Presented, bool ByOpcode,
                        bool SkipSystem, bool Restored) {
  bool EvaluationBreakpoint =
      Stop.Operation == interp::DebugPoint::NoOperation && Root &&
      isBreakpoint(Context, Root->RequiredAt);
  // A return also changes the frame pointer, and sibling calls can reuse
  // storage. Track depth on every instruction within this evaluation.
  bool IsInstruction = Stop.Operation != interp::DebugPoint::NoOperation;
  bool EnteredFrame = IsInstruction && Stop.Frame &&
                      (!Position.VMDepth || Stop.Depth > *Position.VMDepth);
  if (IsInstruction)
    Position.VMDepth = Stop.Depth;
  bool HeaderBreakpoint = isFunctionHeaderBreakpoint(
      &Context, Stop.getFunction(), Presented, EnteredFrame);
  bool DirectBreakpoint = EvaluationBreakpoint || HeaderBreakpoint ||
                          isBreakpoint(Context, Presented.getLoc());
  bool SamePresentation =
      Presented && Presented == Position.Source && Stop.Depth == Position.Depth;
  bool Breakpoint = HeaderBreakpoint || (DirectBreakpoint && !SamePresentation);
  if (!Restored && IsInstruction && !Breakpoint &&
      !State.shouldStop(Stop.Source, Stop.Depth))
    return Decision::Resume;
  // VM depths are relative to an InterpState. A semantic child evaluation
  // can start at depth zero while its parent's function is still active.
  // Keep the parent's step target until the child returns; breakpoints may
  // still interrupt it. Do not resume() here, which would replace that target.
  bool NestedRoot = (Run == RunKind::Over || Run == RunKind::Out) &&
                    ResumeEvaluationID && Root &&
                    Root->ID != ResumeEvaluationID;
  if (!Restored && NestedRoot && !Breakpoint)
    return Decision::Resume;
  if (!Restored && !ByOpcode && !DirectBreakpoint &&
      Stop.Operation != interp::DebugPoint::NoOperation &&
      !Presented.asExpr()) {
    resume(State, Stop, Root ? Root->ID : 0);
    return Decision::Resume;
  }
  if (!Restored && !ByOpcode && !DirectBreakpoint &&
      isInternalStepOperation(Stop.Operation)) {
    resume(State, Stop, Root ? Root->ID : 0);
    return Decision::Resume;
  }
  bool StablePresentation = !isa_and_nonnull<VarDecl>(Presented.asDecl());
  if (!Restored && !ByOpcode && !StablePresentation && !DirectBreakpoint) {
    resume(State, Stop, Root ? Root->ID : 0);
    return Decision::Resume;
  }
  Position.Source = Presented;
  Position.Depth = Stop.Depth;
  if (!Restored && SkipSystem && !Breakpoint && Run != RunKind::Continue &&
      isInSystemHeader(&Context, Presented)) {
    Run = RunKind::Over;
    resume(State, Stop, Root ? Root->ID : 0);
    return Decision::Resume;
  }
  if (Run == RunKind::Continue && !Breakpoint) {
    resume(State, Stop, Root ? Root->ID : 0);
    return Decision::Resume;
  }
  if (!Restored && !ByOpcode && Run != RunKind::Entry && !Breakpoint &&
      SamePresentation) {
    resume(State, Stop, Root ? Root->ID : 0);
    return Decision::Resume;
  }
  return Breakpoint ? Decision::Breakpoint : Decision::Step;
}
} // namespace clang::constexpr_tools
