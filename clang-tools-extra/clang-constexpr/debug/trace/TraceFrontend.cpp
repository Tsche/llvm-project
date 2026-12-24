//===--- TraceFrontend.cpp - constexpr trace frontend -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Trace.h"

using namespace clang;
using namespace clang::constexpr_tools;

int constexpr_tools::runTraceFrontend(
    const tooling::CompilationDatabase &Compilations,
    llvm::ArrayRef<std::string> Sources, llvm::raw_ostream &Trace) {
  TraceWriter Output(Trace);
  int Result = runObserved(Compilations, Sources, [&](CompilerInstance &CI) {
    return std::make_unique<TraceRecorder>(Output, CI);
  });
  Output.finish();
  return Result;
}
