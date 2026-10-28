//===--- Trace.h - Constant-evaluation trace recorder ----------*- C++ -*-===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_TRACE_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_TRACE_H

#include "ConstexprTooling/Debug.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/Support/JSON.h"
#include <memory>
#include <string>
#include <vector>

namespace llvm {
class raw_ostream;
}

namespace clang {
class ASTContext;
class ASTMutationListener;
class CompilerInstance;

namespace tooling {
class CompilationDatabase;
}

namespace constexpr_tools {

class TraceWriter {
public:
  explicit TraceWriter(llvm::raw_ostream &OS);
  ~TraceWriter();
  void finish();

  // TraceRecorder's internal streaming interface.
  void emit(llvm::json::Object Event);
  void emitComplete(llvm::StringRef Name, llvm::StringRef Category,
                    uint64_t Begin, uint64_t End, llvm::json::Object Args,
                    llvm::StringRef Color = {});
  void flush();
  uint64_t currentInstruction() const { return LastInstruction; }

private:
  void write(llvm::json::Object Event);

  llvm::raw_ostream &OS;
  std::vector<llvm::json::Object> PendingEvents;
  bool FirstEvent = true;
  bool Finished = false;
  uint64_t LastInstruction = 0;
};

/// Converts evaluator notifications into Chrome Trace Event JSON. Interpreter
/// instruction counts provide the trace clock, so event widths represent
/// constexpr work rather than wall-clock time.
class TraceRecorder {
public:
  TraceRecorder(TraceWriter &Output, CompilerInstance &Compiler);
  ~TraceRecorder();

  interp::DebugState &debugger() { return Debugger; }
  ASTMutationListener *mutationListener();
  void finish();

private:
  struct Impl;
  std::unique_ptr<Impl> State;
  interp::DebugState Debugger;
};

int runTraceFrontend(const tooling::CompilationDatabase &Compilations,
                     llvm::ArrayRef<std::string> Sources,
                     llvm::raw_ostream &Trace);

} // namespace constexpr_tools
} // namespace clang

#endif
