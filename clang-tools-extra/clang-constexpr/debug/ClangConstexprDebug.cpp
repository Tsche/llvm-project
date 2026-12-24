//===--- ClangConstexprDebug.cpp - constexpr debugger driver -------------===//

#include "dap/DAP.h"
#include "trace/Trace.h"
#include "clang/Tooling/CommonOptionsParser.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/raw_ostream.h"
#include <memory>
#include <string>

using namespace clang::tooling;

namespace {
llvm::cl::OptionCategory Category("clang-constexpr-debug options");
llvm::cl::opt<std::string> Output("output",
                                  llvm::cl::desc("Chrome Trace JSON output"),
                                  llvm::cl::init("-"), llvm::cl::cat(Category));

static bool dapRequested(int argc, const char **argv) {
  return argc == 2 && llvm::StringRef(argv[1]) == "--dap";
}
} // namespace

int main(int argc, const char **argv) {
  llvm::sys::PrintStackTraceOnErrorSignal(argv[0]);
  if (dapRequested(argc, argv))
    return clang::constexpr_tools::runDAPServer();

  auto Options = CommonOptionsParser::create(argc, argv, Category);
  if (!Options) {
    llvm::errs() << llvm::toString(Options.takeError()) << '\n';
    return 1;
  }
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
  return clang::constexpr_tools::runTraceFrontend(
      Options->getCompilations(), Options->getSourcePathList(), *OS);
}
