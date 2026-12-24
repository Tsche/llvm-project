//===--- DAP.cpp - Constexpr debug adapter protocol server ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "DAP.h"
#include "clang/ConstexprTooling/Debug.h"
#include "clang/ConstexprTooling/DebugSession.h"
#include "clang/ConstexprTooling/Evaluation.h"
#include "clang/ConstexprTooling/Expression.h"
#include "clang/ConstexprTooling/Instantiation.h"
#include "DAPTransport.h"
#include "Memory.h"
#include "Observation.h"
#include "Replay.h"
#include "StopHandles.h"
#include "clang/AST/APValue.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Base64.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"
#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace clang;

namespace clang::constexpr_tools {
namespace {

struct LaunchConfiguration : DebugLaunch {
  bool EmitOpcodes = false;
  bool Inspection = false;
  std::string RunID;
  unsigned ObservationLimit = 50000;
  std::optional<ReplayPoint> ReplayTarget;
};

class Session final : public DebugSession {
public:
  explicit Session(DAPTransport &IO) : IO(IO) {}

  int run() {
    while (auto Request = IO.read()) {
      llvm::StringRef Command = Request->getString("command").value_or("");
      if (Command == "initialize") {
        IO.response(
            *Request,
            llvm::json::Object{
                {"supportsConfigurationDoneRequest", true},
                {"supportsTerminateRequest", true},
                {"clangConstexpr",
                 llvm::json::Object{{"version", InspectionProtocolVersion},
                                    {"observations", true},
                                    {"replay", "reexecute"},
                                    {"memoryVersion", 1},
                                    {"bytecode", true}}},
                {"supportsSetVariable", true},
                {"supportsReadMemoryRequest", true},
                {"supportsEvaluateForHovers", true},
                {"supportsCompletionsRequest", true},
                {"completionTriggerCharacters",
                 llvm::json::Array{".", ":", ">"}}});
      } else if (Command == "launch") {
        if (parseLaunch(*Request)) {
          IO.response(*Request, nullptr);
          IO.event("initialized");
        }
      } else if (Command == "setBreakpoints") {
        setBreakpoints(*Request);
      } else if (Command == "setExceptionBreakpoints") {
        IO.response(*Request, llvm::json::Object{});
      } else if (Command == "configurationDone") {
        if (!Launch) {
          IO.response(*Request, nullptr, false,
                      "configurationDone requires a launch request");
          continue;
        }
        IO.response(*Request, nullptr);
        HasMutated = false;
        ReplayFailure.clear();
        RequestedReplay = Launch->ReplayTarget;
        TerminationRequested = false;
        Terminated = false;
        ForceReplayStop = false;
        int Result = compile();
        if (RequestedReplay && !TerminationRequested && ReplayFailure.empty()) {
          IO.event("output",
                   llvm::json::Object{
                       {"category", "stderr"},
                       {"output", "Replay target was not reached; sources or "
                                  "evaluation order may have changed.\n"}});
          Result = 1;
        }
        IO.event("exited", llvm::json::Object{{"exitCode", Result}});
        IO.event("terminated");
        Terminated = true;
        Launch.reset();
        if (ExitAfterCompile)
          return 0;
      } else if (Command == "threads") {
        sendThreads(*Request, !Terminated);
      } else if (Command == "disconnect" || Command == "terminate") {
        IO.response(*Request, nullptr);
        if (!Terminated)
          IO.event("terminated");
        return 0;
      } else {
        IO.response(*Request, nullptr, false, "request is not supported");
      }
    }
    return 0;
  }

  void attached(CompilerInstance &, interp::DebugState &Debugger) override {
    ASTContext &Context = *AST;
    Catalog =
        std::make_unique<ObservationCatalog>(Context, Launch->ObservationLimit);
    Debugger.OnObservedEvaluation = observedEvaluation;
    Debugger.ObservedEvaluationContext = this;
    if (RequestedReplay)
      Debugger.InspectEvaluationID = RequestedReplay->Evaluation;
    Debugger.WantsDisassembly = Launch && Launch->EmitOpcodes;
    Debugger.OnPoint = point;
    Debugger.PointContext = this;
    Debugger.OnPointResult = pointResult;
    Debugger.PointResultContext = this;
    Debugger.OnFilteredEvaluation = filteredEvaluation;
    Debugger.FilteredEvaluationContext = this;
  }

private:
  bool cancelled() const override {
    return TerminationRequested || !ReplayFailure.empty();
  }
  bool seeking() const override { return RequestedReplay.has_value(); }
  bool takeRestoredStop() override {
    return std::exchange(ForceReplayStop, false);
  }

  bool parseLaunch(const llvm::json::Object &Request) {
    const llvm::json::Object *Args = Request.getObject("arguments");
    if (!Args || !Args->getString("program")) {
      IO.response(Request, nullptr, false,
                  "launch requires a source path in 'program'");
      return false;
    }
    LaunchConfiguration Config;
    Config.Program = Args->getString("program")->str();
    Config.WorkingDirectory = Args->getString("cwd").value_or(".").str();
    Config.StopOnEntry = Args->getBoolean("stopOnEntry").value_or(true);
    Config.SkipStandardLibrary =
        Args->getBoolean("skipStandardLibrary").value_or(false);
    Config.SkipTemplateInstantiations =
        Args->getBoolean("skipTemplateInstantiations").value_or(false);
    llvm::StringRef Granularity =
        Args->getString("stepGranularity").value_or("expression");
    if (Granularity != "expression" && Granularity != "opcode") {
      IO.response(Request, nullptr, false,
                  "stepGranularity must be 'expression' or 'opcode'");
      return false;
    }
    Config.StepByOpcode = Granularity == "opcode";
    Config.EmitOpcodes = Args->getBoolean("opcodeEvents").value_or(false);
    if (const auto *Inspection = Args->getObject("inspection")) {
      if (Inspection->getInteger("version") != InspectionProtocolVersion) {
        IO.response(Request, nullptr, false,
                    "unsupported inspection protocol version");
        return false;
      }
      Config.Inspection = true;
      Config.RunID = Inspection->getString("runId").value_or("").str();
      int64_t Limit = Inspection->getInteger("maxRecords").value_or(50000);
      if (Limit < 1 || Limit > 1000000) {
        IO.response(Request, nullptr, false,
                    "maxRecords must be between 1 and 1000000");
        return false;
      }
      Config.ObservationLimit = Limit;
      if (const auto *Replay = Inspection->getObject("replay")) {
        auto Evaluation = Replay->getInteger("evaluation");
        auto Instruction = Replay->getInteger("instruction");
        auto Location = Replay->getString("location");
        auto Group = Replay->getString("group");
        if (!Evaluation || *Evaluation <= 0 || *Evaluation > UINT32_MAX ||
            !Instruction || *Instruction < -1 || !Location || !Group) {
          IO.response(Request, nullptr, false, "invalid replay position");
          return false;
        }
        Config.ReplayTarget =
            ReplayPoint{static_cast<unsigned>(*Evaluation), *Instruction,
                        Location->str(), Group->str()};
      }
    }
    Config.RunID +=
        ":" + std::to_string(
                  std::chrono::steady_clock::now().time_since_epoch().count());

    if (const llvm::json::Array *Values = Args->getArray("args"))
      for (const llvm::json::Value &Value : *Values)
        if (auto Text = Value.getAsString())
          Config.Arguments.push_back(Text->str());
    Launch = std::move(Config);
    TerminationRequested = false;
    return true;
  }

  void setBreakpoints(const llvm::json::Object &Request) {
    const llvm::json::Object *Args = Request.getObject("arguments");
    const llvm::json::Object *Source =
        Args ? Args->getObject("source") : nullptr;
    llvm::StringRef Path = Source ? Source->getString("path").value_or("") : "";
    llvm::SmallString<256> AbsolutePath(Path);
    if (!Path.empty()) {
      llvm::SmallString<256> Directory(Launch ? Launch->WorkingDirectory : ".");
      llvm::sys::fs::make_absolute(Directory);
      llvm::sys::path::make_absolute(Directory, AbsolutePath);
      llvm::SmallString<256> RealPath;
      if (!llvm::sys::fs::real_path(AbsolutePath, RealPath) &&
          llvm::json::isUTF8(RealPath))
        AbsolutePath = RealPath;
    }
    std::set<unsigned> &Lines = Control.Breakpoints[AbsolutePath.str().str()];
    Lines.clear();
    llvm::json::Array Result;
    if (const llvm::json::Array *Requested =
            Args ? Args->getArray("breakpoints") : nullptr) {
      for (const llvm::json::Value &Value : *Requested) {
        const llvm::json::Object *Breakpoint = Value.getAsObject();
        int64_t RequestedLine =
            Breakpoint ? Breakpoint->getInteger("line").value_or(0) : 0;
        unsigned Line =
            !Path.empty() && RequestedLine > 0 && RequestedLine <= UINT32_MAX
                ? static_cast<unsigned>(RequestedLine)
                : 0;
        if (Line)
          Lines.insert(Line);
        Result.push_back(llvm::json::Object{
            {"verified", Line != 0},
            {"line", Line},
            {"source",
             llvm::json::Object{{"path", AbsolutePath.str().str()}}}});
      }
    }
    IO.response(Request,
                llvm::json::Object{{"breakpoints", std::move(Result)}});
  }

  void flushObservations() {
    if (!Catalog || !Catalog->hasPending())
      return;
    auto Records = Catalog->takeBatch();
    if (Launch && Launch->Inspection)
      IO.event("clangConstexpr/observations",
               llvm::json::Object{{"version", InspectionProtocolVersion},
                                  {"runId", CurrentRunID},
                                  {"records", std::move(Records)},
                                  {"limits", Catalog->limits()},
                                  {"truncation", Catalog->truncation()},
                                  {"truncated", Catalog->truncated()}});
  }

  void markMutation() {
    HasMutated = true;
    if (Launch && Launch->Inspection)
      IO.event("clangConstexpr/run",
               llvm::json::Object{{"version", InspectionProtocolVersion},
                                  {"runId", CurrentRunID},
                                  {"phase", "modified"},
                                  {"modified", true}});
  }

  // Launch-to-position is a forward search in a fresh compilation. No
  // instruction history is needed for either this search or ordinary runs.
  void checkpoint(const ReplayPoint &Point) {
    if (!RequestedReplay || TerminationRequested || !ReplayFailure.empty() ||
        RequestedReplay->Evaluation != Point.Evaluation ||
        RequestedReplay->Instruction != Point.Instruction)
      return;
    if (!RequestedReplay->samePosition(Point)) {
      ReplayFailure = "Re-execution diverged at the requested position.";
      return;
    }
    RequestedReplay.reset();
    ForceReplayStop = true;
    Control.Position.Source = {};
    Control.Run = RunKind::Into;
    if (Debug) {
      Debug->stepByOpcode(true);
      Debug->step(interp::DebugStepKind::Into, {}, 0, true);
    }
  }

  static void observedEvaluation(void *Opaque,
                                 const interp::DebugEvaluation &Event) {
    auto &Self = *static_cast<Session *>(Opaque);
    if (!Self.Catalog)
      return;
    // A nested root can start during dispatch. Publish the caller's opcode
    // before the child's begin, and the child's last opcode before its end.
    Self.flushOpcodes();
    auto Context = Event.Phase == interp::DebugEvaluationPhase::Begin
                       ? Self.Instantiations->activeContext(Event.Source)
                       : std::nullopt;
    ReplayPoint Point =
        Self.Catalog->evaluation(Event, Context ? &*Context : nullptr);
    if (Event.Phase == interp::DebugEvaluationPhase::Begin)
      Self.checkpoint(std::move(Point));
    Self.flushObservations();
  }

  void flushOpcodes() {
    if (PendingOpcodes.empty() && PendingOpcodeResults.empty())
      return;
    llvm::json::Array Opcodes = std::move(PendingOpcodes);
    llvm::json::Array Results = std::move(PendingOpcodeResults);
    PendingOpcodes = {};
    PendingOpcodeResults = {};
    IO.event("clangConstexpr/opcodes",
             llvm::json::Object{
                 {"version", InspectionProtocolVersion},
                 {"runId", CurrentRunID},
                 {"granularity",
                  Launch && Launch->StepByOpcode ? "opcode" : "expression"},
                 {"groupId", static_cast<int64_t>(CurrentOpcodeGroupID)},
                 {"opcodes", std::move(Opcodes)},
                 {"results", std::move(Results)}});
  }

  void recordOpcode(const interp::DebugPoint &Point) {
    if (!(Launch && Launch->EmitOpcodes))
      return;
    interp::DebugSource Group = Point.DebuggerCaused
                                    ? Point.Source
                                    : presentationSource(AST, Point.Source);
    unsigned EvaluationID =
        Point.DebuggerCaused ? DebuggerEvaluationDisplayIDs[Point.EvaluationID]
                             : EvaluationDisplayIDs[Point.EvaluationID];
    bool NewGroup = Group != LastOpcodeGroup ||
                    Point.Function != LastOpcodeFunction ||
                    Point.Depth != LastOpcodeDepth ||
                    EvaluationID != LastOpcodeEvaluationID ||
                    Point.DebuggerCaused != LastOpcodeDebuggerCaused;
    if (NewGroup) {
      LastOpcodeGroup = Group;
      LastOpcodeFunction = Point.Function;
      LastOpcodeDepth = Point.Depth;
      LastOpcodeEvaluationID = EvaluationID;
      LastOpcodeDebuggerCaused = Point.DebuggerCaused;
      ++CurrentOpcodeGroupID;
    }

    llvm::json::Object GroupInfo{
        {"id", static_cast<int64_t>(CurrentOpcodeGroupID)},
        {"label", Point.DebuggerCaused ? ActiveDebuggerExpression
                                       : rewrittenExpression(Group)}};
    if (const Stmt *Statement = Group.asStmt())
      GroupInfo["kind"] = Statement->getStmtClassName();
    else if (const Decl *Declaration = Group.asDecl())
      GroupInfo["kind"] = Declaration->getDeclKindName();

    std::string FunctionName = "<global>";
    if (Point.Function)
      FunctionName = Point.Function->getQualifiedNameAsString();
    llvm::json::Object Opcode{
        {"step", static_cast<int64_t>(Point.EvaluationInstruction)},
        {"evaluation", static_cast<int64_t>(EvaluationID)},
        {"debuggerCaused", Point.DebuggerCaused},
        {"opcode", interp::debugOperationName(Point.Operation)},
        {"bytes", Point.OperationBytes},
        {"opcodeByteCount", static_cast<int64_t>(sizeof(uint32_t))},
        {"text", Point.OperationText},
        {"function", std::move(FunctionName)},
        {"depth", static_cast<int64_t>(Point.Depth)},
        {"group", std::move(GroupInfo)}};
    if (!Point.DebuggerCaused && Point.Context)
      addOpcodeLocation(Opcode, Point.Source.getRange(), *Point.Context);
    PendingOpcodes.push_back(std::move(Opcode));
    if (PendingOpcodes.size() >= 256)
      flushOpcodes();
  }

  static void point(void *Opaque, const interp::DebugPoint &Point) {
    Session &Self = *static_cast<Session *>(Opaque);
    if (!Point.DebuggerCaused && Self.Catalog) {
      auto Presented = Point;
      Presented.Source = presentationSource(Self.AST, Point.Source);
      Self.checkpoint(Self.Catalog->point(Presented));
      if (Point.Instruction % 256 == 0)
        Self.flushObservations();
    }
    Self.recordOpcode(Point);
    if (Point.DebuggerCaused)
      return;
    if (Point.InputValue) {
      SourceRange Range =
          Point.CallRange.isValid() ? Point.CallRange : Point.Source.getRange();
      std::optional<std::string> Foldable = Self.takeFoldedResult(Range);
      bool FoldWasEmitted = Self.wasFoldedResultEmitted(Range);
      Self.rememberLiveResult(Range, *Point.InputValue);
      if (Foldable && *Foldable == *Point.InputValue) {
        if (!FoldWasEmitted)
          Self.emitInlineResult(Range, *Foldable, "folded", "folded");
      } else {
        std::string DisplayValue = *Point.InputValue;
        if (Foldable)
          DisplayValue += " (foldable to " + *Foldable + ")";
        Self.emitInlineResult(Range, DisplayValue, "call",
                              Point.Function ? Point.Function->getNameAsString()
                                             : "constexpr call");
      }
    }
    if (Point.ConditionValue)
      Self.emitInlineResult(
          Point.Source.getRange(), *Point.ConditionValue ? "true" : "false",
          "conditional", "condition", Self.rewrittenExpression(Point.Source));
    if (Point.RecalledValue) {
      bool FoldWasEmitted =
          Self.wasFoldedResultEmitted(Point.Source.getRange());
      Self.takeFoldedResult(Point.Source.getRange());
      Self.rememberLiveResult(Point.Source.getRange(), *Point.RecalledValue);
      if (!FoldWasEmitted)
        Self.emitInlineResult(Point.Source.getRange(), *Point.RecalledValue,
                              "folded", "folded",
                              Self.rewrittenExpression(Point.Source));
    }
  }

  static void pointResult(void *Opaque, unsigned EvaluationID,
                          uint64_t Instruction, uint64_t EvaluationInstruction,
                          llvm::StringRef Value) {
    Session &Self = *static_cast<Session *>(Opaque);
    if (Self.Catalog && !Self.DebuggerEvaluationDisplayIDs.count(EvaluationID))
      Self.Catalog->result(EvaluationID, Instruction, Value);
    if (!(Self.Launch && Self.Launch->EmitOpcodes))
      return;
    unsigned DisplayEvaluation =
        Self.DebuggerEvaluationDisplayIDs.count(EvaluationID)
            ? Self.DebuggerEvaluationDisplayIDs[EvaluationID]
            : Self.EvaluationDisplayIDs[EvaluationID];
    Self.PendingOpcodeResults.push_back(llvm::json::Object{
        {"evaluation", static_cast<int64_t>(DisplayEvaluation)},
        {"step", static_cast<int64_t>(EvaluationInstruction)},
        {"value", Value.str()}});
  }

  void beginRoot(const interp::DebugEvaluation &Event, bool Nested) override {
    if (Nested)
      SuspendedValues.push_back({std::move(LiveExpressionValues),
                                 std::move(FoldedResults),
                                 std::move(EmittedFoldedResults)});
    LiveExpressionValues.clear();
    FoldedResults.clear();
    EmittedFoldedResults.clear();
    EvaluationDisplayIDs[Event.ID] = ++NextDisplayEvaluationID;
  }
  void enteringInstantiation(const interp::DebugEvaluation &Event) override {
    emitFoldedResult(sourceExpression(Event.Source), true);
    LiveExpressionValues.clear();
  }
  void endRoot(const interp::DebugEvaluation &Event) override {
    flushOpcodes();
    std::string RewrittenExpression =
        rewrittenExpression(ActiveEvaluation->Source);
    bool SuppressTemplateParameter =
        ActiveDependentEvaluation &&
        Instantiations->isTemplateParameterReference(ActiveEvaluation->Source);
    if (Event.Value && !SuppressTemplateParameter) {
      bool StaticAssert = ActiveEvaluationIsStaticAssert;
      SourceRange ResultRange = ActiveDependentEvaluation
                                    ? ActiveEvaluation->Source.getRange()
                                    : evaluationRange();
      emitInlineResult(ResultRange, *Event.Value,
                       StaticAssert ? "staticAssert" : "evaluation",
                       StaticAssert ? "static_assert" : "evaluation",
                       RewrittenExpression);
    }
    if (Event.Value && ActiveEvaluation->HasDiagnostics) {
      auto [Path, Line] = location(ActiveEvaluation->RequiredAt);
      IO.event(
          "output",
          llvm::json::Object{
              {"category", "console"},
              {"output", "evaluation result at " + Path + ":" +
                             std::to_string(Line) + ": " + RewrittenExpression +
                             " evaluated to " + *Event.Value + "\n"}});
    }
    flushFoldedResults();
    if (isTransientEvaluation())
      IO.event("clangConstexpr/clearInlineResults",
               llvm::json::Object{{"transientOnly", true}});
    EvaluationDisplayIDs.erase(Event.ID);
  }
  void restoreRoot(bool Nested) override {
    if (!Nested) {
      LiveExpressionValues.clear();
      return;
    }
    auto Parent = SuspendedValues.pop_back_val();
    LiveExpressionValues = std::move(Parent.LiveExpressionValues);
    FoldedResults = std::move(Parent.FoldedResults);
    EmittedFoldedResults = std::move(Parent.EmittedFoldedResults);
  }

  static void debuggerEvaluation(void *Opaque,
                                 const interp::DebugEvaluation &Event) {
    Session &Self = *static_cast<Session *>(Opaque);
    if (Event.Phase == interp::DebugEvaluationPhase::Begin)
      Self.DebuggerEvaluationDisplayIDs[Event.ID] =
          ++Self.NextDisplayEvaluationID;
    else
      Self.DebuggerEvaluationDisplayIDs.erase(Event.ID);
  }

  static void filteredEvaluation(void *Opaque,
                                 const interp::DebugEvaluation &Evaluation) {
    if (Evaluation.Status != interp::DebugEvaluationStatus::Completed ||
        !Evaluation.Value ||
        (Evaluation.Mode != interp::DebugEvaluationMode::ConstantFold &&
         Evaluation.Mode != interp::DebugEvaluationMode::IgnoreSideEffects))
      return;
    Session &Self = *static_cast<Session *>(Opaque);
    interp::DebugEvaluation Contextual = Evaluation;
    bool Transient = false;
    if (std::optional<TemplateInstantiation> Instantiation =
            Self.Instantiations->activeContext(Evaluation.Source)) {
      Contextual.RequiredAt = Instantiation->RequiredAt;
      Transient = true;
    }
    Self.rememberFoldedResult(Contextual, *Evaluation.Value, Transient);
  }

  std::pair<std::string, unsigned> location(SourceLocation Loc) const {
    if (!Catalog || Loc.isInvalid())
      return {};
    auto Position = Catalog->location(SourceRange(Loc));
    const auto *Source = Position.getObject("source");
    if (!Source)
      return {};
    return {Source->getString("path").value_or("").str(),
            static_cast<unsigned>(Position.getInteger("line").value_or(0))};
  }

  void addOpcodeLocation(llvm::json::Object &Object, SourceRange Range,
                         const ASTContext &Context) {
    if (!Catalog || &Context != AST)
      return;
    for (auto &&[Key, Value] : Catalog->location(Range))
      Object[Key] = std::move(Value);
  }

  std::string sourceText(SourceRange Range) const {
    if (!AST || Range.isInvalid())
      return {};
    return Lexer::getSourceText(CharSourceRange::getTokenRange(Range),
                                AST->getSourceManager(), AST->getLangOpts())
        .str();
  }

  std::string expressionText(const Expr *Expression) const {
    if (!Expression || !AST)
      return {};
    if (std::string Text = sourceText(Expression->getSourceRange());
        !Text.empty())
      return Text;
    return printExpression(*AST, Expression);
  }

  std::optional<std::string> cachedScalarValue(const Expr *Expression) const {
    if (!Expression || !AST)
      return std::nullopt;
    if (auto Live =
            LiveExpressionValues.find(rangeKey(Expression->getSourceRange()));
        Live != LiveExpressionValues.end())
      return Live->second;
    if (const auto *CE = dyn_cast<ConstantExpr>(Expression)) {
      if (CE->hasAPValueResult()) {
        APValue Value = CE->getAPValueResult();
        if (Value.isInt() || Value.isFloat() || Value.isFixedPoint())
          return Value.getAsString(*AST, CE->getType());
      }
      return cachedScalarValue(CE->getSubExpr());
    }
    const Expr *Ignored = Expression->IgnoreParenImpCasts();
    if (Ignored != Expression)
      return cachedScalarValue(Ignored);
    return std::nullopt;
  }

  static std::pair<unsigned, unsigned> rangeKey(SourceRange Range) {
    return {Range.getBegin().getRawEncoding(), Range.getEnd().getRawEncoding()};
  }

  void rememberLiveResult(SourceRange Range, llvm::StringRef Value) {
    if (Range.isValid())
      LiveExpressionValues[rangeKey(Range)] = Value.str();
  }

  struct FoldedResult {
    SourceRange Range;
    std::string Value;
    std::string Expression;
    bool Transient = false;
  };

  void rememberFoldedResult(const interp::DebugEvaluation &Evaluation,
                            llvm::StringRef Value, bool Transient) {
    SourceRange Range = Evaluation.Source.getRange();
    if (Range.isInvalid())
      return;
    if (Instantiations->isTemplateParameterReference(Evaluation.Source))
      return;
    FoldedResults[rangeKey(Range)] = {
        Range, Value.str(), rewrittenExpression(Evaluation.Source), Transient};
  }

  std::optional<std::string> takeFoldedResult(SourceRange Range) {
    if (Range.isInvalid())
      return std::nullopt;
    auto Folded = FoldedResults.find(rangeKey(Range));
    if (Folded == FoldedResults.end())
      return std::nullopt;
    std::string Value = std::move(Folded->second.Value);
    FoldedResults.erase(Folded);
    return Value;
  }

  bool wasFoldedResultEmitted(SourceRange Range) const {
    return Range.isValid() && EmittedFoldedResults.count(rangeKey(Range));
  }

  void emitFoldedResult(const Expr *Expression, bool ForceTransient = false) {
    if (!Expression)
      return;
    SourceRange Range = Expression->getSourceRange();
    auto Folded = FoldedResults.find(rangeKey(Range));
    if (Folded == FoldedResults.end() ||
        !EmittedFoldedResults.insert(Folded->first).second)
      return;
    const FoldedResult &Result = Folded->second;
    emitInlineResult(
        Result.Range, Result.Value, "folded", "folded", Result.Expression,
        ForceTransient || Result.Transient || isTransientEvaluation());
  }

  void flushFoldedResults() {
    auto Results = std::move(FoldedResults);
    FoldedResults.clear();
    for (const auto &Entry : Results) {
      if (EmittedFoldedResults.count(Entry.first))
        continue;
      const FoldedResult &Result = Entry.second;
      emitInlineResult(Result.Range, Result.Value, "folded", "folded",
                       Result.Expression,
                       Result.Transient || isTransientEvaluation());
    }
    EmittedFoldedResults.clear();
  }

  bool isTransientEvaluation() const { return ActiveDependentEvaluation; }

  std::string rewrittenExpression(interp::DebugSource Source) const {
    const Expr *Expression = sourceExpression(Source);
    auto Rewrite = [&](const Expr *Node, bool UseCached,
                       auto &Rewrite) -> std::string {
      if (!Node)
        return {};
      if (UseCached)
        if (std::optional<std::string> Value = cachedScalarValue(Node))
          return *Value;
      if (const auto *CE = dyn_cast<ConstantExpr>(Node))
        return Rewrite(CE->getSubExpr(), false, Rewrite);
      if (const auto *Paren = dyn_cast<ParenExpr>(Node))
        return "(" + Rewrite(Paren->getSubExpr(), true, Rewrite) + ")";
      if (const auto *Cast = dyn_cast<ImplicitCastExpr>(Node))
        return Rewrite(Cast->getSubExpr(), UseCached, Rewrite);
      if (const auto *Binary = dyn_cast<BinaryOperator>(Node))
        return Rewrite(Binary->getLHS(), true, Rewrite) + " " +
               Binary->getOpcodeStr().str() + " " +
               Rewrite(Binary->getRHS(), true, Rewrite);
      if (const auto *Unary = dyn_cast<UnaryOperator>(Node)) {
        std::string Operand = Rewrite(Unary->getSubExpr(), true, Rewrite);
        std::string Opcode =
            UnaryOperator::getOpcodeStr(Unary->getOpcode()).str();
        return Unary->isPostfix() ? Operand + Opcode : Opcode + Operand;
      }
      return expressionText(Node);
    };
    if (Expression)
      return Rewrite(Expression, false, Rewrite);
    if (std::string Text = sourceText(Source.getRange()); !Text.empty())
      return Text;
    if (const auto *Named = dyn_cast_or_null<NamedDecl>(Source.asDecl()))
      return Named->getNameAsString();
    return {};
  }

  void emitInlineResult(SourceRange Range, llvm::StringRef Value,
                        llvm::StringRef Kind, llvm::StringRef Label,
                        std::string Expression = {},
                        std::optional<bool> Transient = std::nullopt) {
    auto [Path, Line] = location(Range.getBegin());
    if (Path.empty() || !Line)
      return;
    unsigned Column = Catalog->location(Range).getInteger("column").value_or(1);
    if (Expression.empty())
      Expression = sourceText(Range);
    if (Expression.empty())
      Expression = Label.str();
    IO.event("clangConstexpr/inlineResult",
             llvm::json::Object{
                 {"source", llvm::json::Object{{"path", Path}}},
                 {"line", Line},
                 {"column", Column},
                 {"value", Value},
                 {"kind", Kind},
                 {"label", Label},
                 {"expression", std::move(Expression)},
                 {"transient", Transient.value_or(isTransientEvaluation())}});
  }

  void sendThreads(const llvm::json::Object &Request, bool Active = true) {
    llvm::json::Array Threads;
    if (Active)
      Threads.push_back(
          llvm::json::Object{{"id", 1}, {"name", "constexpr evaluator"}});
    IO.response(Request, llvm::json::Object{{"threads", std::move(Threads)}});
  }

  interp::DebugAction stopped(const interp::DebugStop &Stop,
                              interp::DebugSource Presented, bool Breakpoint,
                              bool Restored) override {
    flushOpcodes();
    flushObservations();
    ++StopGeneration;
    if (!Handles.begin(visibleFrameCount(Stop), ActiveEvaluation.has_value())) {
      IO.event("output",
               llvm::json::Object{{"category", "stderr"},
                                  {"output",
                                   "DAP handle limit reached; start a fresh "
                                   "session.\n"}});
      return interp::DebugAction::AbortEvaluation;
    }
    llvm::scope_exit ExpireHandles([&] {
      Handles.expire();
      MemoryReferences.clear();
    });
    llvm::json::Object Stopped{
        {"reason", Breakpoint
                       ? "breakpoint"
                       : (Control.Run == RunKind::Entry ? "entry" : "step")},
        {"threadId", 1},
        {"allThreadsStopped", true}};
    if (ActiveEvaluation && AST) {
      llvm::json::Object Root;
      addOpcodeLocation(Root, evaluationRange(), *AST);
      if (Root.getObject("source"))
        Stopped["clangConstexprEvaluationRoot"] = std::move(Root);
    }
    Stopped["clangConstexprLocation"] = Catalog->location(Presented.getRange());
    Stopped["clangConstexprStopId"] = std::to_string(StopGeneration);
    Stopped["clangConstexprRunId"] = CurrentRunID;
    if (Restored)
      Stopped["description"] = "Restored by re-executing the translation unit";
    IO.event("stopped", std::move(Stopped));
    while (auto Request = IO.read()) {
      llvm::StringRef Command = Request->getString("command").value_or("");
      if (Command == "threads") {
        sendThreads(*Request);
      } else if (Command == "setBreakpoints") {
        setBreakpoints(*Request);
      } else if (Command == "setExceptionBreakpoints") {
        IO.response(*Request, llvm::json::Object{});
      } else if (Command == "stackTrace") {
        sendStackTrace(*Request, Stop);
      } else if (Command == "scopes") {
        sendScopes(*Request, Stop);
      } else if (Command == "variables") {
        sendVariables(*Request, Stop);
      } else if (Command == "setVariable") {
        setVariable(*Request, Stop);
      } else if (Command == "readMemory") {
        readMemory(*Request);
      } else if (Command == "clangConstexpr/bytecode") {
        const auto *Args = Request->getObject("arguments");
        int64_t Frame = Args ? Args->getInteger("frameId").value_or(0) : 0;
        auto Entry = Handles.lookup(Frame);
        if (!Args || Args->getInteger("version") != 1 ||
            Args->getString("stopId") != std::to_string(StopGeneration) ||
            !Entry || Entry->Type != StopHandles::Kind::Frame) {
          IO.response(*Request, nullptr, false,
                      "invalid frame, version or stopId");
          continue;
        }
        struct Listing {
          ObservationCatalog &Catalog;
          llvm::json::Array Rows;
        } ListingState{*Catalog, {}};
        bool Truncated = Stop.visitFrameBytecode(
            Entry->Frame, &ListingState,
            [](void *Opaque, uint64_t Offset, interp::DebugSource Source,
               llvm::StringRef Text, llvm::StringRef Bytes) {
              auto &State = *static_cast<Listing *>(Opaque);
              State.Rows.emplace_back(llvm::json::Object{
                  {"offset", static_cast<int64_t>(Offset)},
                  {"location", State.Catalog.location(Source.getRange())},
                  {"text", Text.str()},
                  {"bytes", Bytes.str()}});
            });
        IO.response(
            *Request,
            llvm::json::Object{{"version", 1},
                               {"stopId", std::to_string(StopGeneration)},
                               {"function", Stop.getFrameName(Entry->Frame)},
                               {"instructions", std::move(ListingState.Rows)},
                               {"truncated", Truncated}});
      } else if (Command == "clangConstexpr/memory") {
        sendInterpreterMemory(*Request, Stop);
      } else if (Command == "clangConstexpr/setStackValue") {
        setStackValue(*Request, Stop);
      } else if (Command == "evaluate") {
        evaluate(*Request, Stop);
      } else if (Command == "completions") {
        completions(*Request, Stop);
      } else if (Command == "clangConstexpr/setStepGranularity") {
        const llvm::json::Object *Args = Request->getObject("arguments");
        llvm::StringRef Value =
            Args ? Args->getString("granularity").value_or("") : "";
        if (!Launch || (Value != "expression" && Value != "opcode")) {
          IO.response(*Request, nullptr, false,
                      "granularity must be 'expression' or 'opcode'");
          continue;
        }
        setStepByOpcode(Stop, Value == "opcode");
        IO.response(*Request, llvm::json::Object{{"granularity", Value.str()}});
      } else if (Command == "stepBack" || Command == "reverseContinue") {
        IO.response(*Request, nullptr, false,
                    "Reverse execution is unavailable in this adapter.");
      } else if (Command == "continue" || Command == "next" ||
                 Command == "stepIn" || Command == "stepOut") {
        IO.response(*Request, Command == "continue"
                                  ? llvm::json::Value(llvm::json::Object{
                                        {"allThreadsContinued", true}})
                                  : llvm::json::Value(nullptr));
        Control.Run = Command == "continue"  ? RunKind::Continue
                      : Command == "next"    ? RunKind::Over
                      : Command == "stepOut" ? RunKind::Out
                                             : RunKind::Into;
        return interp::DebugAction::ContinueEvaluation;
      } else if (Command == "disconnect" || Command == "terminate") {
        IO.response(*Request, nullptr);
        ExitAfterCompile = true;
        TerminationRequested = true;
        Handles.expire();
        MemoryReferences.clear();
        return interp::DebugAction::AbortEvaluation;
      } else {
        IO.response(*Request, nullptr, false,
                    "request is unavailable while stopped");
      }
    }
    return interp::DebugAction::AbortEvaluation;
  }

  void sendStackTrace(const llvm::json::Object &Request,
                      const interp::DebugStop &Stop) {
    const auto *Args = Request.getObject("arguments");
    int64_t Start = Args ? Args->getInteger("startFrame").value_or(0) : 0;
    int64_t Levels = Args ? Args->getInteger("levels").value_or(0) : 0;
    if (Start < 0 || Levels < 0) {
      IO.response(Request, nullptr, false, "invalid stackTrace pagination");
      return;
    }
    llvm::json::Array Frames;
    auto AddFrame = [&](int64_t ID, std::string Name, SourceRange Range) {
      llvm::json::Object Frame{{"id", ID}, {"name", std::move(Name)}};
      auto Position = Catalog->location(Range);
      Frame["line"] = Position.getInteger("line").value_or(0);
      Frame["column"] = Position.getInteger("column").value_or(0);
      for (auto Field : {"source", "endLine", "endColumn"})
        if (auto *Value = Position.get(Field))
          Frame[Field] = std::move(*Value);
      Frames.emplace_back(std::move(Frame));
    };
    unsigned I = 0;
    for (auto &Frame : frames(Stop)) {
      auto ID = Frame.IsEvaluation ? Handles.evaluationFrame()
                                   : Handles.frames()[I++];
      AddFrame(ID, std::move(Frame.Name), Frame.Range);
    }
    int64_t Total = Frames.size();
    Start = std::min(Start, Total);
    int64_t End = Levels == 0 ? Total : Start + std::min(Levels, Total - Start);
    llvm::json::Array Page;
    for (int64_t I = Start; I < std::min(End, Total); ++I)
      Page.emplace_back(std::move(Frames[I]));
    IO.response(Request, llvm::json::Object{{"stackFrames", std::move(Page)},
                                            {"totalFrames", Total}});
  }

  void sendScopes(const llvm::json::Object &Request,
                  const interp::DebugStop &) {
    const auto *Args = Request.getObject("arguments");
    int64_t Frame = Args ? Args->getInteger("frameId").value_or(0) : 0;
    auto Entry = Handles.lookup(Frame);
    if (!Entry || (Entry->Type != StopHandles::Kind::Frame &&
                   Entry->Type != StopHandles::Kind::EvaluationFrame)) {
      IO.response(Request, nullptr, false, "invalid or expired frameId");
      return;
    }
    llvm::json::Array Scopes;
    auto AddScope = [&](llvm::StringRef Name, StopHandles::Kind Kind) {
      Scopes.emplace_back(llvm::json::Object{
          {"name", Name.str()},
          {"variablesReference", Handles.scope(Entry->Frame, Kind)},
          {"expensive", false}});
    };
    if (Entry->Type == StopHandles::Kind::EvaluationFrame)
      AddScope("Evaluation", StopHandles::Kind::Evaluation);
    else {
      AddScope("Locals", StopHandles::Kind::Locals);
      AddScope("Arguments", StopHandles::Kind::Arguments);
    }
    IO.response(Request, llvm::json::Object{{"scopes", std::move(Scopes)}});
  }

  void sendVariables(const llvm::json::Object &Request,
                     const interp::DebugStop &Stop) {
    const auto *Args = Request.getObject("arguments");
    int64_t Reference =
        Args ? Args->getInteger("variablesReference").value_or(0) : 0;
    auto Entry = Handles.lookup(Reference);
    if (!Entry || (Entry->Type != StopHandles::Kind::Locals &&
                   Entry->Type != StopHandles::Kind::Arguments &&
                   Entry->Type != StopHandles::Kind::Evaluation)) {
      IO.response(Request, nullptr, false,
                  "invalid or expired variablesReference");
      return;
    }
    llvm::json::Array Variables;
    if (Entry->Type == StopHandles::Kind::Evaluation) {
      auto [Path, Line] = location(evaluationRange().getBegin());
      Variables.emplace_back(
          llvm::json::Object{{"name", "kind"},
                             {"value", evaluationFrameName()},
                             {"variablesReference", 0}});
      Variables.emplace_back(
          llvm::json::Object{{"name", "required at"},
                             {"value", Path + ":" + std::to_string(Line)},
                             {"variablesReference", 0}});
    } else {
      VariableCollector Collector{*this,
                                  Entry->Type == StopHandles::Kind::Locals
                                      ? interp::DebugVariableKind::Local
                                      : interp::DebugVariableKind::Argument,
                                  *AST, Variables};
      Stop.visitFrameVariables(Entry->Frame, &Collector, collectVariable);
    }
    IO.response(Request,
                llvm::json::Object{{"variables", std::move(Variables)}});
  }

  void setVariable(const llvm::json::Object &Request,
                   const interp::DebugStop &Stop) {
    const llvm::json::Object *Args = Request.getObject("arguments");
    int64_t Reference =
        Args ? Args->getInteger("variablesReference").value_or(0) : 0;
    llvm::StringRef Name = Args ? Args->getString("name").value_or("") : "";
    llvm::StringRef Expression =
        Args ? Args->getString("value").value_or("") : "";
    auto Entry = Handles.lookup(Reference);
    bool Locals = Entry && Entry->Type == StopHandles::Kind::Locals;
    bool Arguments = Entry && Entry->Type == StopHandles::Kind::Arguments;
    if ((!Locals && !Arguments) || Name.empty() || Expression.empty()) {
      IO.response(Request, nullptr, false, "invalid variable assignment");
      return;
    }
    unsigned Frame = Entry->Frame;
    auto Variables = variables(Stop, Frame);
    auto Matches = [&](const auto &Variable) {
      return Variable.hasValue() && Variable.getName() == Name &&
             Variable.getKind() == (Locals
                                        ? interp::DebugVariableKind::Local
                                        : interp::DebugVariableKind::Argument);
    };
    if (llvm::count_if(Variables, Matches) > 1) {
      IO.response(Request, nullptr, false,
                  "variable name is ambiguous in the inspected scope");
      return;
    }
    auto It = llvm::find_if(Variables, Matches);
    if (It == Variables.end()) {
      IO.response(Request, nullptr, false, "variable is unavailable");
      return;
    }
    APValue Value;
    std::string Printed;
    std::string Error;
    if (!evaluateValue(Stop, Frame, Expression, Value, Printed, Error) ||
        !It->setValue(Value)) {
      IO.response(Request, nullptr, false,
                  Error.empty() ? "value cannot be assigned to this variable"
                                : Error);
      return;
    }
    markMutation();
    IO.response(Request, llvm::json::Object{{"value", std::move(Printed)},
                                            {"variablesReference", 0}});
  }

  void readMemory(const llvm::json::Object &Request) {
    const llvm::json::Object *Args = Request.getObject("arguments");
    llvm::StringRef Reference =
        Args ? Args->getString("memoryReference").value_or("") : "";
    int64_t Offset = Args ? Args->getInteger("offset").value_or(0) : 0;
    int64_t Count = Args ? Args->getInteger("count").value_or(0) : 0;
    auto It = MemoryReferences.find(Reference.str());
    if (It == MemoryReferences.end() || Offset < 0 || Count < 0) {
      IO.response(Request, nullptr, false, "invalid memory reference");
      return;
    }
    llvm::SmallVector<uint8_t, 16> Bytes;
    if (!It->second.readValueBytes(
            Bytes, static_cast<size_t>(std::min<int64_t>(
                       4096, Offset > 4096
                                 ? 4096
                                 : Offset + std::min<int64_t>(Count, 4096))))) {
      IO.response(Request, nullptr, false, "memory is unavailable");
      return;
    }
    size_t Begin = std::min<size_t>(Offset, Bytes.size());
    size_t End = std::min<size_t>(Begin + Count, Bytes.size());
    uintptr_t Address = It->second.getMemoryAddress();
    if (static_cast<uint64_t>(Offset) > UINTPTR_MAX - Address) {
      IO.response(Request, nullptr, false,
                  "memory offset overflows its address");
      return;
    }
    llvm::ArrayRef<uint8_t> Slice(Bytes.data() + Begin, End - Begin);
    llvm::json::Object Body{
        {"address", "0x" + llvm::utohexstr(Address + Offset)},
        {"data", llvm::encodeBase64(Slice)}};
    if (End - Begin < static_cast<size_t>(Count))
      Body["unreadableBytes"] = static_cast<int64_t>(Count - (End - Begin));
    IO.response(Request, std::move(Body));
  }

  void sendInterpreterMemory(const llvm::json::Object &Request,
                             const interp::DebugStop &Stop) {
    if (const auto *Args = Request.getObject("arguments")) {
      if (Args->get("version")) {
        if (Args->getInteger("version") != 1 ||
            Args->getString("stopId") != std::to_string(StopGeneration)) {
          IO.response(Request, nullptr, false,
                      "unsupported memory version or stale stopId");
          return;
        }
        IO.response(
            Request,
            memorySnapshot(*AST, Stop, *Catalog, CurrentRunID, StopGeneration,
                           ActiveEvaluation ? ActiveEvaluation->ID : 0,
                           Args->getBoolean("includeBytes").value_or(false),
                           Handles.frames()));
        return;
      }
    }

    llvm::json::Array Locals;
    struct LocalCollector {
      Session &Self;
      llvm::json::Array &Rows;
      std::string Frame;
    } LocalState{*this, Locals, {}};
    for (unsigned Frame = 0; Frame != Stop.getFrameCount(); ++Frame) {
      LocalState.Frame = Stop.getFrameName(Frame);
      Stop.visitFrameVariables(
          Frame, &LocalState,
          [](void *Opaque, const interp::DebugVariable &Variable) {
            auto &State = *static_cast<LocalCollector *>(Opaque);
            llvm::SmallVector<uint8_t, 32> Bytes;
            if (!Variable.readValueBytes(Bytes))
              return;
            State.Rows.push_back(llvm::json::Object{
                {"frame", State.Frame},
                {"kind",
                 Variable.getKind() == interp::DebugVariableKind::Argument
                     ? "argument"
                     : "local"},
                {"name", Variable.getName()},
                {"value", printVariable(*State.Self.AST, Variable)},
                {"address",
                 "0x" + llvm::utohexstr(Variable.getMemoryAddress())},
                {"data", llvm::encodeBase64(Bytes)}});
          });
    }

    llvm::json::Array Stack;
    struct StackCollector {
      llvm::json::Array &Rows;
    } StackState{Stack};
    Stop.visitStack(
        &StackState, [](void *Opaque, const interp::DebugStackValue &Value) {
          auto &Rows = static_cast<StackCollector *>(Opaque)->Rows;
          llvm::SmallVector<uint8_t, 32> Bytes;
          Value.readBytes(Bytes);
          Rows.push_back(llvm::json::Object{
              {"index", static_cast<int64_t>(Value.getIndex())},
              {"type", Value.getTypeName()},
              {"value", Value.getValueText()},
              {"address", "0x" + llvm::utohexstr(Value.getMemoryAddress())},
              {"data", llvm::encodeBase64(Bytes)},
              {"writable", Value.isWritable()}});
        });

    llvm::json::Array Heap;
    struct HeapCollector {
      Session &Self;
      llvm::json::Array &Rows;
    } HeapState{*this, Heap};
    Stop.visitAllocations(
        &HeapState,
        [](void *Opaque, const interp::DebugAllocation &Allocation) {
          auto &State = *static_cast<HeapCollector *>(Opaque);
          llvm::SmallVector<uint8_t, 64> Bytes;
          Allocation.readBytes(Bytes);
          interp::DebugSource Source = Allocation.getSource();
          auto [Path, Line] = State.Self.location(Source.getLoc());
          llvm::json::Object Row{
              {"form", Allocation.getFormName()},
              {"alive", Allocation.isAlive()},
              {"address",
               "0x" + llvm::utohexstr(Allocation.getMemoryAddress())},
              {"data", llvm::encodeBase64(Bytes)},
              {"size", static_cast<int64_t>(Bytes.size())}};
          if (!Path.empty()) {
            Row["source"] = llvm::json::Object{{"path", std::move(Path)}};
            Row["line"] = static_cast<int64_t>(Line);
          }
          State.Rows.push_back(std::move(Row));
        });
    IO.response(Request, llvm::json::Object{{"locals", std::move(Locals)},
                                            {"stack", std::move(Stack)},
                                            {"heap", std::move(Heap)}});
  }

  void setStackValue(const llvm::json::Object &Request,
                     const interp::DebugStop &Stop) {
    const llvm::json::Object *Args = Request.getObject("arguments");
    int64_t Index = Args ? Args->getInteger("index").value_or(-1) : -1;
    llvm::StringRef Expression =
        Args ? Args->getString("value").value_or("") : "";
    if (Args && Args->get("stopId") &&
        Args->getString("stopId") != std::to_string(StopGeneration)) {
      IO.response(Request, nullptr, false,
                  "stack edit belongs to an expired stop");
      return;
    }
    if (Index < 0 || Index > UINT32_MAX || Expression.empty()) {
      IO.response(Request, nullptr, false,
                  "stack mutation requires an index and value");
      return;
    }
    APValue Result;
    std::string Printed;
    std::string Error;
    if (!evaluateValue(Stop, 0, Expression, Result, Printed, Error)) {
      IO.response(Request, nullptr, false, Error);
      return;
    }
    struct Setter {
      unsigned Index;
      const APValue &Value;
      bool Found = false;
      bool Written = false;
    } State{static_cast<unsigned>(Index), Result};
    Stop.visitStack(&State,
                    [](void *Opaque, const interp::DebugStackValue &Value) {
                      auto &State = *static_cast<Setter *>(Opaque);
                      if (Value.getIndex() != State.Index)
                        return;
                      State.Found = true;
                      State.Written = Value.setValue(State.Value);
                    });
    if (!State.Found || !State.Written) {
      IO.response(Request, nullptr, false,
                  State.Found ? "this stack value is read-only"
                              : "stack value is no longer available");
      return;
    }
    markMutation();
    IO.response(Request, llvm::json::Object{{"value", std::move(Printed)}});
  }

  void evaluate(const llvm::json::Object &Request,
                const interp::DebugStop &Stop) {
    const llvm::json::Object *Args = Request.getObject("arguments");
    llvm::StringRef Expression =
        Args ? Args->getString("expression").value_or("") : "";
    int64_t DefaultFrame =
        Handles.frames().empty() ? 0 : Handles.frames().front();
    int64_t FrameID = Args ? Args->getInteger("frameId").value_or(DefaultFrame)
                           : DefaultFrame;
    auto Entry = Handles.lookup(FrameID);
    if (Expression.empty() || !Entry ||
        Entry->Type != StopHandles::Kind::Frame) {
      IO.response(Request, nullptr, false,
                  "evaluate requires an expression and an interpreter frame");
      return;
    }
    APValue Result;
    std::string Printed;
    std::string Error;
    llvm::StringRef AssignmentName;
    size_t Equal = Expression.find('=');
    if (Equal != llvm::StringRef::npos &&
        (Equal == 0 || Expression[Equal - 1] != '=') &&
        (Equal + 1 == Expression.size() || Expression[Equal + 1] != '=')) {
      AssignmentName = Expression.take_front(Equal).trim();
    }
    bool Success =
        evaluateValue(Stop, Entry->Frame, Expression, Result, Printed, Error);
    if (Success && !AssignmentName.empty() &&
        llvm::all_of(AssignmentName,
                     [](char C) { return llvm::isAlnum(C) || C == '_'; })) {
      auto Variables = variables(Stop, Entry->Frame);
      auto Matches = [&](const auto &Variable) {
        return Variable.hasValue() && Variable.getName() == AssignmentName;
      };
      auto It = llvm::find_if(Variables, Matches);
      if (llvm::count_if(Variables, Matches) > 1) {
        Success = false;
        Error = "assignment target is ambiguous in the inspected scope";
      } else if (It == Variables.end() || !It->setValue(Result)) {
        Success = false;
        Error = "assignment target is unavailable or has an unsupported type";
      } else {
        markMutation();
      }
    }
    if (!Success) {
      IO.response(Request, nullptr, false, Error);
      return;
    }
    IO.response(Request, llvm::json::Object{{"result", std::move(Printed)},
                                            {"variablesReference", 0}});
  }

  bool evaluateValue(const interp::DebugStop &Stop, unsigned FrameIndex,
                     llvm::StringRef Expression, APValue &Result,
                     std::string &Printed, std::string &Error) {
    interp::DebugState EvaluationDebugger;
    EvaluationDebugger.WantsDisassembly = Launch && Launch->EmitOpcodes;
    EvaluationDebugger.OnPoint = point;
    EvaluationDebugger.PointContext = this;
    EvaluationDebugger.OnPointResult = pointResult;
    EvaluationDebugger.PointResultContext = this;
    EvaluationDebugger.OnEvaluation = debuggerEvaluation;
    EvaluationDebugger.EvaluationContext = this;
    ActiveDebuggerExpression = Expression.str();
    bool Success = evaluateInFrame(Stop, FrameIndex, Expression, Result,
                                   Printed, Error, &EvaluationDebugger);
    flushOpcodes();
    LastOpcodeGroup = {};
    LastOpcodeFunction = nullptr;
    DebuggerEvaluationDisplayIDs.clear();
    ActiveDebuggerExpression.clear();
    return Success;
  }

  void completions(const llvm::json::Object &Request,
                   const interp::DebugStop &Stop) {
    const llvm::json::Object *Args = Request.getObject("arguments");
    int64_t DefaultFrame =
        Handles.frames().empty() ? 0 : Handles.frames().front();
    int64_t FrameID = Args ? Args->getInteger("frameId").value_or(DefaultFrame)
                           : DefaultFrame;
    auto Entry = Handles.lookup(FrameID);
    llvm::json::Array Targets;
    if (Entry && Entry->Type == StopHandles::Kind::Frame) {
      auto Variables = variables(Stop, Entry->Frame);
      llvm::StringSet<> Seen;
      for (const interp::DebugVariable &Variable : Variables)
        if (!Variable.getName().empty() &&
            Seen.insert(Variable.getName()).second)
          Targets.push_back(llvm::json::Object{
              {"label", Variable.getName().str()}, {"type", "variable"}});
    }
    IO.response(Request, llvm::json::Object{{"targets", std::move(Targets)}});
  }

  struct VariableCollector {
    Session &Self;
    interp::DebugVariableKind Kind;
    ASTContext &AST;
    llvm::json::Array &Variables;
  };

  static void collectVariable(void *Opaque,
                              const interp::DebugVariable &Variable) {
    auto &Collector = *static_cast<VariableCollector *>(Opaque);
    if (Variable.getKind() != Collector.Kind || Variable.getName().empty() ||
        !Variable.hasValue())
      return;
    std::string Value = printVariable(Collector.AST, Variable);
    if (Value.empty())
      Value = "<" + Variable.getType().getAsString() + ">";
    std::string MemoryReference =
        "memory:" + std::to_string(Collector.Self.StopGeneration) + ":" +
        llvm::utohexstr(Variable.getMemoryAddress());
    Collector.Self.MemoryReferences.emplace(MemoryReference, Variable);
    llvm::json::Object Result{{"name", Variable.getName().str()},
                              {"value", std::move(Value)},
                              {"variablesReference", 0}};
    llvm::SmallVector<uint8_t, 16> Bytes;
    if (Variable.readValueBytes(Bytes)) {
      Result["memoryReference"] = std::move(MemoryReference);
      Result["clangConstexprMemorySize"] = static_cast<int64_t>(Bytes.size());
    }
    Collector.Variables.push_back(std::move(Result));
  }

  void instantiation(const TemplateInstantiation &Event) override {
    if (Catalog && Event.Declaration) {
      const auto *Named = dyn_cast<NamedDecl>(Event.Declaration);
      Catalog->instantiation(
          Event.Declaration->getSourceRange(), SourceRange(Event.RequiredAt),
          Named ? Named->getQualifiedNameAsString() : "template instantiation",
          Event.RequiredByEvaluation);
      flushObservations();
    }
  }

public:
  void detached() override {
    flushOpcodes();
    flushObservations();
    Handles.expire();
    MemoryReferences.clear();
    SuspendedValues.clear();
    LiveExpressionValues.clear();
    FoldedResults.clear();
    EmittedFoldedResults.clear();
    LastOpcodeGroup = {};
    LastOpcodeFunction = nullptr;
  }
  void finished() override {
    // Folded results contain SourceLocations into this translation unit.  Emit
    // them while its ASTContext and SourceManager are still alive.
    flushFoldedResults();
  }

private:
  int compile();

  DAPTransport &IO;
  std::optional<LaunchConfiguration> Launch;
  bool Terminated = false;
  bool ExitAfterCompile = false;
  bool TerminationRequested = false;
  struct SavedValues {
    std::map<std::pair<unsigned, unsigned>, std::string> LiveExpressionValues;
    std::map<std::pair<unsigned, unsigned>, FoldedResult> FoldedResults;
    std::set<std::pair<unsigned, unsigned>> EmittedFoldedResults;
  };
  llvm::SmallVector<SavedValues, 4> SuspendedValues;
  std::map<std::pair<unsigned, unsigned>, std::string> LiveExpressionValues;
  std::map<std::pair<unsigned, unsigned>, FoldedResult> FoldedResults;
  std::set<std::pair<unsigned, unsigned>> EmittedFoldedResults;
  interp::DebugSource LastOpcodeGroup;
  const FunctionDecl *LastOpcodeFunction = nullptr;
  unsigned LastOpcodeDepth = 0;
  unsigned LastOpcodeEvaluationID = 0;
  bool LastOpcodeDebuggerCaused = false;
  unsigned CurrentOpcodeGroupID = 0;
  unsigned NextDisplayEvaluationID = 0;
  std::string ActiveDebuggerExpression;
  llvm::DenseMap<unsigned, unsigned> EvaluationDisplayIDs;
  llvm::DenseMap<unsigned, unsigned> DebuggerEvaluationDisplayIDs;
  llvm::json::Array PendingOpcodes;
  llvm::json::Array PendingOpcodeResults;
  std::map<std::string, interp::DebugVariable> MemoryReferences;
  std::unique_ptr<ObservationCatalog> Catalog;
  StopHandles Handles;
  std::optional<ReplayPoint> RequestedReplay;
  bool ForceReplayStop = false;
  bool HasMutated = false;
  unsigned Attempt = 0;
  uint64_t StopGeneration = 0;
  std::string CurrentRunID;
  std::string ReplayFailure;
};

int Session::compile() {
  detached();
  Catalog.reset();
  CurrentRunID = Launch->RunID + ":" + std::to_string(++Attempt);
  if (Launch->Inspection) {
    llvm::json::Array Args;
    for (const auto &Arg : Launch->Arguments)
      Args.emplace_back(Arg);
    IO.event("clangConstexpr/run",
             llvm::json::Object{{"version", InspectionProtocolVersion},
                                {"runId", CurrentRunID},
                                {"phase", "begin"},
                                {"translationUnit", Launch->Program},
                                {"cwd", Launch->WorkingDirectory},
                                {"arguments", std::move(Args)},
                                {"reexecution", RequestedReplay.has_value()}});
  }
  LastOpcodeGroup = {};
  LastOpcodeFunction = nullptr;
  LastOpcodeDepth = 0;
  LastOpcodeEvaluationID = 0;
  LastOpcodeDebuggerCaused = false;
  CurrentOpcodeGroupID = 0;
  NextDisplayEvaluationID = 0;
  EvaluationDisplayIDs.clear();
  DebuggerEvaluationDisplayIDs.clear();
  PendingOpcodes = {};
  PendingOpcodeResults = {};
  std::string Diagnostics;
  int Result = runDebug(*Launch, Diagnostics);
  if (!ReplayFailure.empty() || (RequestedReplay && !TerminationRequested))
    Result = 1;
  flushObservations();
  if (Launch->Inspection && Catalog)
    IO.event(
        "clangConstexpr/run",
        llvm::json::Object{{"version", InspectionProtocolVersion},
                           {"runId", CurrentRunID},
                           {"phase", Result == 0 ? "completed" : "incomplete"},
                           {"sources", Catalog->sources()},
                           {"truncated", Catalog->truncated()},
                           {"limits", Catalog->limits()},
                           {"truncation", Catalog->truncation()},
                           {"modified", HasMutated},
                           {"historyTruncated", false}});
  Catalog.reset();
  detached();
  if (!ReplayFailure.empty())
    IO.event("output", llvm::json::Object{{"category", "stderr"},
                                          {"output", ReplayFailure + "\n"}});
  if (!Diagnostics.empty()) {
    IO.event("output", llvm::json::Object{{"category", "stderr"},
                                          {"output", Diagnostics}});
  } else if (Result != 0) {
    IO.event("output",
             llvm::json::Object{
                 {"category", "stderr"},
                 {"output", "Clang failed without emitting a diagnostic.\n"}});
  }
  return Result;
}
} // namespace

int runDAPServer() {
  DAPTransport IO;
  return Session(IO).run();
}
} // namespace clang::constexpr_tools
