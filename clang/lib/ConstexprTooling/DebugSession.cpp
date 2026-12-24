//===--- DebugSession - Shared interactive execution ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/DebugSession.h"
#include "clang/ConstexprTooling/Expression.h"
#include "clang/ConstexprTooling/Frontend.h"
#include "clang/ConstexprTooling/Interpreter.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/TextDiagnosticPrinter.h"
#include "clang/Tooling/CompilationDatabase.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/raw_ostream.h"

namespace clang::constexpr_tools {
class DebugSession::InteractiveObserver final : public Observer {
  DebugSession &Owner;

public:
  InteractiveObserver(DebugSession &S, CompilerInstance &CI) : Owner(S) {
    // The host presents captured diagnostics. Clang's summary would go to
    // process stderr, including when a user deliberately aborts a session.
    CI.getDiagnosticOpts().ShowCarets = false;
    S.AST = &CI.getASTContext();
    S.ResourceDirectory = CI.getHeaderSearchOpts().ResourceDir;
    S.Debug = &Debugger;
    S.Instantiations = std::make_unique<TemplateInstantiationTracker>(
        CI, &S, templateInstantiation);
    S.Evaluations = std::make_unique<EvaluationTracker>(*S.Instantiations);
    Debugger.CheckEveryInstruction = true;
    Debugger.Handler = [](void *Opaque, const interp::DebugStop &Stop) {
      return static_cast<DebugSession *>(Opaque)->handleStop(Stop);
    };
    Debugger.HandlerContext = &S;
    Debugger.OnEvaluation = evaluation;
    Debugger.EvaluationContext = &S;
    Debugger.FilterEvaluation = filterEvaluation;
    Debugger.EvaluationFilterContext = &S;
    Debugger.EvaluationLocation = [](void *Opaque) {
      return defaultArgumentUseLocation(
          *static_cast<CompilerInstance *>(Opaque));
    };
    Debugger.EvaluationLocationContext = &CI;
    Debugger.stepByOpcode(S.seeking() || S.Options->StepByOpcode);
    Debugger.step(interp::DebugStepKind::Into, {}, 0);
    S.attached(CI, Debugger);
  }
  ~InteractiveObserver() override {
    Owner.detached();
    Owner.reset();
  }
  ASTMutationListener *mutationListener() override {
    return Owner.Instantiations->listener();
  }
  void finish() override {
    Owner.flushPendingInstantiation();
    Owner.finished();
  }
};

int DebugSession::runDebug(DebugLaunch &Launch, std::string &Diagnostics) {
  assert(!Options);
  Diagnostics.clear();
  Options = &Launch;
  llvm::scope_exit Clear([&] { Options = nullptr; });
  bool HasBreakpoints =
      llvm::any_of(Control.Breakpoints,
                   [](const auto &Entry) { return !Entry.second.empty(); });
  Control.Run = Launch.StopOnEntry && !HasBreakpoints ? RunKind::Entry
                                                      : RunKind::Continue;
  tooling::FixedCompilationDatabase Database(Launch.WorkingDirectory,
                                             Launch.Arguments);
  DiagnosticOptions DiagnosticOpts;
  llvm::raw_string_ostream Stream(Diagnostics);
  TextDiagnosticPrinter Printer(Stream, DiagnosticOpts);
  return runObserved(
      Database, {Launch.Program},
      [this](CompilerInstance &CI) {
        return std::make_unique<InteractiveObserver>(*this, CI);
      },
      &Printer);
}
void DebugSession::reset() {
  ActiveEvaluation.reset();
  ActiveInstantiationStack.clear();
  ActiveDependentEvaluation = false;
  ActiveEvaluationIsStaticAssert = false;
  PendingInstantiation.reset();
  SuspendedEvaluations.clear();
  RootedInstantiationLocations.clear();
  auto Breakpoints = std::move(Control.Breakpoints);
  Control = {};
  Control.Breakpoints = std::move(Breakpoints);
  Evaluations.reset();
  Instantiations.reset();
  AST = nullptr;
  Debug = nullptr;
}

SourceLocation DebugSession::instantiationLocation(SourceLocation Loc) const {
  return AST->getSourceManager().getExpansionLoc(Loc);
}

void DebugSession::evaluation(void *Opaque,
                              const interp::DebugEvaluation &Event) {
  DebugSession &Self = *static_cast<DebugSession *>(Opaque);
  if (Event.Phase == interp::DebugEvaluationPhase::Begin) {
    if (Self.ActiveEvaluation)
      Self.SuspendedEvaluations.push_back(
          {*Self.ActiveEvaluation, std::move(Self.ActiveInstantiationStack),
           Self.ActiveDependentEvaluation, Self.ActiveEvaluationIsStaticAssert,
           Self.Control.Position});
    Self.beginRoot(Event, Self.ActiveEvaluation.has_value());
    EvaluationRoot Root = Self.Evaluations->begin(Event);
    interp::DebugEvaluation Contextual = Root.Begin;
    std::optional<TemplateInstantiation> Instantiation =
        std::move(Root.InstantiationContext);
    if (Self.PendingInstantiation) {
      bool IsRoot =
          Instantiation &&
          llvm::any_of(Instantiation->Stack, [&](const auto &Frame) {
            return Self.PendingInstantiation->Declaration == Frame.first &&
                   Self.instantiationLocation(
                       Self.PendingInstantiation->RequiredAt) ==
                       Self.instantiationLocation(Frame.second);
          });
      if (IsRoot)
        Self.PendingInstantiation.reset();
      else if (!Self.ActiveEvaluation)
        Self.flushPendingInstantiation();
    }
    if (Instantiation)
      Self.enteringInstantiation(Event);
    Self.ActiveInstantiationStack.clear();
    if (Instantiation) {
      for (const auto &[Declaration, RequiredAt] : Instantiation->Stack) {
        (void)Declaration;
        Self.RootedInstantiationLocations.insert(
            Self.instantiationLocation(RequiredAt).getRawEncoding());
      }
      Self.ActiveInstantiationStack = Instantiation->Stack;
      if (Self.ActiveInstantiationStack.empty() ||
          Self.ActiveInstantiationStack.back().first !=
              Instantiation->Declaration)
        Self.ActiveInstantiationStack.emplace_back(Instantiation->Declaration,
                                                   Instantiation->RequiredAt);
    }
    Self.ActiveEvaluation = Contextual;
    Self.ActiveDependentEvaluation = Instantiation.has_value();
    Self.ActiveEvaluationIsStaticAssert =
        Event.HasDiagnostics || isInsideStaticAssert(Self.AST, Event.Source);
    Self.Control.Position = {};
  } else {
    Self.Evaluations->end(Event.ID);
    if (!(Self.ActiveEvaluation && Self.ActiveEvaluation->ID == Event.ID))
      return;
    if (!Self.cancelled())
      Self.Control.endEvaluation(*Self.Debug, Event.ID);
    Self.endRoot(Event);
    Self.restoreRoot(!Self.SuspendedEvaluations.empty());
    if (Self.SuspendedEvaluations.empty()) {
      Self.ActiveEvaluation.reset();
      Self.ActiveDependentEvaluation = false;
      Self.ActiveEvaluationIsStaticAssert = false;
      Self.ActiveInstantiationStack.clear();
      Self.flushPendingInstantiation();
    } else {
      SuspendedEvaluation Parent = std::move(Self.SuspendedEvaluations.back());
      Self.SuspendedEvaluations.pop_back();
      Self.ActiveEvaluation = std::move(Parent.Evaluation);
      Self.ActiveInstantiationStack = std::move(Parent.Instantiations);
      Self.ActiveDependentEvaluation = Parent.Dependent;
      Self.ActiveEvaluationIsStaticAssert = Parent.StaticAssert;
      Self.Control.Position = Parent.Position;
    }
  }
}
bool DebugSession::filterEvaluation(void *Opaque, interp::DebugEvaluationKind,
                                    interp::DebugEvaluationMode Mode,
                                    interp::DebugSource Source,
                                    bool InConstantContext,
                                    bool HasDiagnostics) {
  DebugSession &Self = *static_cast<DebugSession *>(Opaque);
  if (Self.cancelled())
    return false;
  if (Self.Options->SkipTemplateInstantiations &&
      Self.Instantiations->belongsToTemplateInstantiation(Source))
    return false;
  return (HasDiagnostics || isInsideStaticAssert(Self.AST, Source) ||
          (InConstantContext &&
           Mode == interp::DebugEvaluationMode::ConstantExpression)) &&
         EvaluationTracker::isExecutionMode(Mode);
}

std::vector<DebugFrame>
DebugSession::frames(const interp::DebugStop &Stop) const {
  std::vector<DebugFrame> Frames;
  unsigned Count = visibleFrameCount(Stop);
  for (unsigned I = 0; I < Count; ++I)
    Frames.push_back({Stop.getFrameName(I),
                      I == 0 ? presentationSource(AST, Stop.Source).getRange()
                             : Stop.getFrameRange(I)});
  if (ActiveEvaluation)
    Frames.push_back(
        {evaluationFrameName() + " (atomic)", evaluationRange(), true});
  return Frames;
}

std::vector<interp::DebugVariable>
DebugSession::variables(const interp::DebugStop &Stop, unsigned Index) const {
  std::vector<interp::DebugVariable> Result;
  if (Index < visibleFrameCount(Stop))
    Stop.visitFrameVariables(
        Index, &Result, [](void *Opaque, const interp::DebugVariable &V) {
          static_cast<std::vector<interp::DebugVariable> *>(Opaque)->push_back(
              V);
        });
  return Result;
}

bool DebugSession::evaluateInFrame(const interp::DebugStop &Stop,
                                   unsigned Index, llvm::StringRef Expression,
                                   APValue &Result, std::string &Printed,
                                   std::string &Error,
                                   interp::DebugState *ExpressionObserver) {
  if (ExpressionObserver) {
    installDebugInterpreter(*ExpressionObserver);
    ExpressionObserver->debuggerCaused(true);
  }
  return evaluateExpression(*AST, variables(Stop, Index), Expression,
                            Options->Arguments, ResourceDirectory,
                            ExpressionObserver, Result, Printed, Error);
}

std::string DebugSession::evaluationFrameName() const {
  if (!ActiveEvaluation)
    return "constexpr evaluation";
  switch (ActiveEvaluation->Kind) {
  case interp::DebugEvaluationKind::Initializer:
    return "constant initializer";
  case interp::DebugEvaluationKind::Destruction:
    return "constant destruction";
  case interp::DebugEvaluationKind::TemplateInstantiation:
    for (const auto &Frame : llvm::reverse(ActiveInstantiationStack))
      if (const auto *D = dyn_cast_or_null<NamedDecl>(Frame.first))
        if (!D->getDeclName().isEmpty())
          return D->getQualifiedNameAsString();
    return "template instantiation";
  case interp::DebugEvaluationKind::Expression:
  case interp::DebugEvaluationKind::Count:
    return "constant expression evaluation";
  }
  llvm_unreachable("invalid debug evaluation kind");
}

SourceRange DebugSession::evaluationRange() const {
  if (!ActiveEvaluation)
    return {};
  if (ActiveEvaluation->RequiredAt.isValid() &&
      ActiveEvaluation->RequiredAt != ActiveEvaluation->Source.getLoc())
    return ActiveEvaluation->RequiredAt;
  return ActiveEvaluation->Source.getRange();
}

void DebugSession::setStepByOpcode(const interp::DebugStop &Stop, bool Enable) {
  Options->StepByOpcode = Enable;
  Debug->stepByOpcode(Enable);
  Control.Position.Source =
      Enable ? interp::DebugSource{} : presentationSource(AST, Stop.Source);
  Control.Position.Depth = Stop.Depth;
}

interp::DebugAction DebugSession::handleStop(const interp::DebugStop &Stop) {
  if (cancelled())
    return interp::DebugAction::AbortEvaluation;
  if (seeking())
    return interp::DebugAction::ContinueEvaluation;
  bool Restored = takeRestoredStop();
  if (Restored) {
    Control.Run = RunKind::Entry;
    Debug->stepByOpcode(Options->StepByOpcode);
  }
  interp::DebugSource Presented = presentationSource(AST, Stop.Source);
  bool Interrupted = interruptRequested();
  auto Decision =
      Interrupted
          ? ExecutionControl::Decision::Step
          : Control.check(*AST, *Debug, Stop,
                          ActiveEvaluation ? &*ActiveEvaluation : nullptr,
                          Presented, Options->StepByOpcode,
                          Options->SkipStandardLibrary, Restored);
  if (Decision == ExecutionControl::Decision::Resume)
    return interp::DebugAction::ContinueEvaluation;
  bool Breakpoint = Decision == ExecutionControl::Decision::Breakpoint;

  auto Action = stopped(Stop, Presented, Breakpoint, Restored);
  if (Action == interp::DebugAction::ContinueEvaluation)
    Control.resume(*Debug, Stop, ActiveEvaluation ? ActiveEvaluation->ID : 0);
  return Action;
}
void DebugSession::templateInstantiation(void *Opaque,
                                         const TemplateInstantiation &Event) {
  DebugSession &Self = *static_cast<DebugSession *>(Opaque);
  Self.instantiation(Event);
  if (Self.cancelled() || (Self.Options->SkipTemplateInstantiations))
    return;
  if (Self.RootedInstantiationLocations.erase(
          Self.instantiationLocation(Event.RequiredAt).getRawEncoding()))
    return;
  // Delay the stop until the next compiler event. A dependent evaluation
  // can then consume this event as its real root instead of presenting a
  // synthetic root followed by a second evaluation root.
  Self.flushPendingInstantiation();
  Self.PendingInstantiation = Event;
}

void DebugSession::flushPendingInstantiation() {
  if (!PendingInstantiation || ActiveEvaluation)
    return;
  TemplateInstantiation Event = std::move(*PendingInstantiation);
  PendingInstantiation.reset();
  stopAtTemplateInstantiation(Event);
}

void DebugSession::stopAtTemplateInstantiation(
    const TemplateInstantiation &Event) {
  if (ActiveEvaluation || Event.RequiredAt.isInvalid())
    return;

  interp::DebugSource Instantiation(Event.Declaration);

  interp::DebugEvaluation Evaluation;
  Evaluation.Source = Instantiation;
  Evaluation.RequiredAt = Event.RequiredAt;
  Evaluation.Kind = interp::DebugEvaluationKind::TemplateInstantiation;
  ActiveEvaluation = Evaluation;
  Control.Position = {};
  ActiveInstantiationStack = Event.Stack;
  if (ActiveInstantiationStack.empty() ||
      ActiveInstantiationStack.back().first != Event.Declaration)
    ActiveInstantiationStack.emplace_back(Event.Declaration, Event.RequiredAt);

  interp::DebugStop Stop;
  Stop.Source = Instantiation;
  Stop.Operation = interp::DebugPoint::NoOperation;
  handleStop(Stop);
  ActiveInstantiationStack.clear();
  ActiveEvaluation.reset();
}

} // namespace clang::constexpr_tools
