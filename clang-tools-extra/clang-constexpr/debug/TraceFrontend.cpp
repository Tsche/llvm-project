//===--- TraceFrontend.cpp - constexpr trace frontend -------------------===//

#include "Trace.h"
#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/Support/raw_ostream.h"
#include <memory>

using namespace clang;
using namespace clang::tooling;

namespace {
class TraceConsumer final : public ASTConsumer {
public:
  explicit TraceConsumer(ASTMutationListener *Listener) : Listener(Listener) {}

  ASTMutationListener *GetASTMutationListener() override { return Listener; }

private:
  ASTMutationListener *Listener;
};

class TraceAction final : public ASTFrontendAction {
public:
  explicit TraceAction(constexpr_tools::TraceWriter &Trace) : Trace(Trace) {}

  std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance &CI,
                                                 llvm::StringRef) override {
    Recorder = std::make_unique<constexpr_tools::TraceRecorder>(Trace, CI);
    Recorder->debugger().attach(CI.getASTContext().getInterpContext());
    return std::make_unique<TraceConsumer>(Recorder->mutationListener());
  }

  void EndSourceFileAction() override {
    if (Recorder)
      Recorder->finish();
  }

private:
  constexpr_tools::TraceWriter &Trace;
  std::unique_ptr<constexpr_tools::TraceRecorder> Recorder;
};

class TraceActionFactory final : public FrontendActionFactory {
public:
  explicit TraceActionFactory(constexpr_tools::TraceWriter &Trace)
      : Trace(Trace) {}
  std::unique_ptr<FrontendAction> create() override {
    return std::make_unique<TraceAction>(Trace);
  }

private:
  constexpr_tools::TraceWriter &Trace;
};
} // namespace

int constexpr_tools::runTraceFrontend(const CompilationDatabase &Compilations,
                                      llvm::ArrayRef<std::string> Sources,
                                      llvm::raw_ostream &Trace) {
  ClangTool Tool(Compilations, Sources);
  Tool.appendArgumentsAdjuster(
      getInsertArgumentAdjuster("-fexperimental-new-constant-interpreter",
                                ArgumentInsertPosition::BEGIN));
  TraceWriter Output(Trace);
  TraceActionFactory Factory(Output);
  int Result = Tool.run(&Factory);
  Output.finish();
  return Result;
}
