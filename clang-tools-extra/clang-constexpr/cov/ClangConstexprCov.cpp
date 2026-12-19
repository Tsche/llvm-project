//===--- ClangConstexprCov.cpp - constexpr source coverage ----------------===//

#include "ConstexprTooling/Debug.h"
#include "ConstexprTooling/Evaluation.h"
#include "ConstexprTooling/Instantiation.h"
#include "ConstexprTooling/Interpreter.h"
#include "Coverage.h"
#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Expr.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Tooling/CommonOptionsParser.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/raw_ostream.h"
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>

using namespace clang;
using namespace clang::constexpr_tools;
using namespace clang::tooling;

namespace {
llvm::cl::OptionCategory Category("clang-constexpr-cov options");
llvm::cl::opt<std::string>
    Format("format", llvm::cl::desc("Coverage format: lcov or gcov"),
           llvm::cl::init("lcov"), llvm::cl::cat(Category));
llvm::cl::opt<std::string> Output("output", llvm::cl::desc("Output path"),
                                  llvm::cl::init("-"), llvm::cl::cat(Category));

class CoverageRecorder {
  struct Evaluation {
    interp::DebugEvaluation Begin;
    llvm::SmallVector<interp::DebugPoint, 16> Points;
    bool IsFold = false;
    std::optional<std::string> Value;
  };

public:
  CoverageRecorder(CompilerInstance &Compiler, CoverageReport &Report)
      : Context(Compiler.getASTContext()), Report(Report),
        Instantiations(Compiler, this, templateInstantiation),
        Evaluations(Instantiations) {
    installDebugInterpreter(Debugger);
    Debugger.FilterEvaluation = filterEvaluation;
    Debugger.EvaluationFilterContext = this;
    Debugger.OnPoint = trace;
    Debugger.PointContext = this;
    Debugger.OnEvaluation = evaluation;
    Debugger.EvaluationContext = this;
  }

  interp::DebugState &debugger() { return Debugger; }
  ASTMutationListener *listener() { return Instantiations.listener(); }

private:
  static bool filterEvaluation(void *, interp::DebugEvaluationKind,
                               interp::DebugEvaluationMode Mode,
                               interp::DebugSource, bool InConstantContext,
                               bool HasDiagnostics) {
    return EvaluationTracker::isExecutionMode(Mode) &&
           (Mode != interp::DebugEvaluationMode::IgnoreSideEffects ||
            (InConstantContext && HasDiagnostics));
  }

  static void trace(void *Opaque, const interp::DebugPoint &Point) {
    auto &Self = *static_cast<CoverageRecorder *>(Opaque);
    auto It = Self.ActiveEvaluations.find(Point.EvaluationID);
    if (It == Self.ActiveEvaluations.end())
      return;
    interp::DebugPoint Spelled = Point;
    if (const auto *E = dyn_cast_if_present<Expr>(Point.Source.asStmt()))
      Spelled.Source = E->IgnoreUnlessSpelledInSource();
    It->second.Points.push_back(std::move(Spelled));
  }

  static void evaluation(void *Opaque, const interp::DebugEvaluation &Event) {
    auto &Self = *static_cast<CoverageRecorder *>(Opaque);
    if (Event.Phase == interp::DebugEvaluationPhase::Begin) {
      EvaluationRoot Root = Self.Evaluations.begin(Event);
      Evaluation &Current = Self.ActiveEvaluations[Event.ID];
      Current.Begin = Root.Begin;
      Current.IsFold = Root.IsPreparatory;
      return;
    }
    Self.Evaluations.end(Event.ID);
    auto It = Self.ActiveEvaluations.find(Event.ID);
    if (It == Self.ActiveEvaluations.end())
      return;
    Evaluation Completed = std::move(It->second);
    Self.ActiveEvaluations.erase(It);
    Completed.Value = Event.Value;
    if (Completed.IsFold) {
      if (Event.Status == interp::DebugEvaluationStatus::Completed &&
          llvm::none_of(Self.Folds, [&](const Evaluation &Fold) {
            return sameFold(Fold, Completed);
          }))
        Self.Folds.push_back(std::move(Completed));
    } else {
      std::set<unsigned> ActiveFolds;
      Self.count(Completed.Points, ActiveFolds);
    }
  }

  static void templateInstantiation(void *Opaque,
                                    const TemplateInstantiation &Event) {
    auto &Self = *static_cast<CoverageRecorder *>(Opaque);
    Self.Report.count(SourceRange(Event.RequiredAt),
                      Self.Context.getSourceManager());
  }

  static bool matches(const Evaluation &Fold,
                      llvm::ArrayRef<interp::DebugPoint> Points, size_t Start) {
    return matchesRecordedPath(
        llvm::ArrayRef(Fold.Points), Points, Start,
        [](const interp::DebugPoint &P) -> const interp::DebugPoint & {
          return P;
        });
  }

  static bool sameFold(const Evaluation &LHS, const Evaluation &RHS) {
    return LHS.Value && LHS.Value == RHS.Value &&
           LHS.Begin.Source == RHS.Begin.Source &&
           LHS.Points.size() == RHS.Points.size() &&
           (LHS.Points.empty() || matches(LHS, RHS.Points, 0));
  }

  void count(llvm::ArrayRef<interp::DebugPoint> Points,
             std::set<unsigned> &ActiveFolds) {
    for (size_t I = 0; I != Points.size();) {
      const Evaluation *Best = nullptr;
      for (const Evaluation &Fold : Folds)
        if (!ActiveFolds.count(Fold.Begin.ID) && matches(Fold, Points, I) &&
            (!Best || Fold.Points.size() > Best->Points.size()))
          Best = &Fold;
      Report.count(Points[I].Source.getRange(), Context.getSourceManager());
      if (!Best) {
        ++I;
        continue;
      }
      ActiveFolds.insert(Best->Begin.ID);
      count(Best->Points, ActiveFolds);
      ActiveFolds.erase(Best->Begin.ID);
      I += Best->Points.size();
    }
  }

  ASTContext &Context;
  CoverageReport &Report;
  interp::DebugState Debugger;
  TemplateInstantiationTracker Instantiations;
  EvaluationTracker Evaluations;
  llvm::DenseMap<unsigned, Evaluation> ActiveEvaluations;
  llvm::SmallVector<Evaluation, 4> Folds;
};

class CoverageConsumer final : public ASTConsumer {
public:
  explicit CoverageConsumer(ASTMutationListener *Listener)
      : Listener(Listener) {}
  ASTMutationListener *GetASTMutationListener() override { return Listener; }

private:
  ASTMutationListener *Listener;
};

class CoverageAction final : public ASTFrontendAction {
public:
  explicit CoverageAction(CoverageReport &Report) : Report(Report) {}
  std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance &CI,
                                                 llvm::StringRef) override {
    Recorder = std::make_unique<CoverageRecorder>(CI, Report);
    ByteCode = &CI.getASTContext().getInterpContext();
    Recorder->debugger().attach(*ByteCode);
    return std::make_unique<CoverageConsumer>(Recorder->listener());
  }

  void EndSourceFileAction() override {
    if (ByteCode) {
      Recorder->debugger().detach(*ByteCode);
      ByteCode = nullptr;
    }
  }

private:
  CoverageReport &Report;
  std::unique_ptr<CoverageRecorder> Recorder;
  interp::Context *ByteCode = nullptr;
};

class CoverageActionFactory final : public FrontendActionFactory {
public:
  explicit CoverageActionFactory(CoverageReport &Report) : Report(Report) {}
  std::unique_ptr<FrontendAction> create() override {
    return std::make_unique<CoverageAction>(Report);
  }

private:
  CoverageReport &Report;
};
} // namespace

int main(int argc, const char **argv) {
  llvm::sys::PrintStackTraceOnErrorSignal(argv[0]);
  auto Options = CommonOptionsParser::create(argc, argv, Category);
  if (!Options) {
    llvm::errs() << llvm::toString(Options.takeError()) << '\n';
    return 1;
  }
  if (Format != "lcov" && Format != "gcov") {
    llvm::errs() << "unsupported format: " << Format << '\n';
    return 1;
  }
  if (Format == "gcov" && Options->getSourcePathList().size() != 1) {
    llvm::errs() << "gcov output requires exactly one source file\n";
    return 1;
  }

  CoverageReport Report;
  ClangTool Tool(Options->getCompilations(), Options->getSourcePathList());
  Tool.appendArgumentsAdjuster(
      getInsertArgumentAdjuster("-fexperimental-new-constant-interpreter",
                                ArgumentInsertPosition::BEGIN));
  CoverageActionFactory Factory(Report);
  int Result = Tool.run(&Factory);
  if (Result)
    return Result;
  std::error_code EC;
  std::unique_ptr<llvm::raw_fd_ostream> File;
  llvm::raw_ostream *OS = &llvm::outs();
  if (Output != "-") {
    File = std::make_unique<llvm::raw_fd_ostream>(Output, EC);
    if (EC) {
      llvm::errs() << "cannot open " << Output << ": " << EC.message() << '\n';
      return 1;
    }
    OS = File.get();
  }
  llvm::Error Error =
      Format == "lcov"
          ? Report.printLCOV(*OS)
          : Report.printGCOV(*OS, Options->getSourcePathList().front());
  if (Error) {
    llvm::errs() << llvm::toString(std::move(Error)) << '\n';
    return 1;
  }
  return 0;
}
