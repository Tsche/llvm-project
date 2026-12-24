//===--- LLVMReport.h - Bytecode source line coverage ----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_COV_LLVMREPORT_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_COV_LLVMREPORT_H

#include "clang/ConstexprTooling/Frontend.h"
#include "llvm/Support/Error.h"
#include <map>

namespace clang::constexpr_tools {

/// Binary reachability of source lines mapped by entered bytecode functions.
/// No AST pointers survive the translation unit.
class LLVMReport {
public:
  std::unique_ptr<Observer> observe(CompilerInstance &CI);
  llvm::Error write(llvm::StringRef Prefix) const;

private:
  class Recorder;
  struct Line {
    unsigned EndColumn;
    bool Hit;
  };
  struct Function {
    std::string File;
    std::map<unsigned, Line> Lines;
  };
  std::map<std::string, Function> Functions;
  std::map<std::string, uint64_t> Digests;
  bool Inconsistent = false;
};

} // namespace clang::constexpr_tools
#endif
