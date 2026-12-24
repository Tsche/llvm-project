//===--- Frontend.h - Observed constexpr compilation ------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_CONSTEXPRTOOLING_FRONTEND_H
#define LLVM_CLANG_CONSTEXPRTOOLING_FRONTEND_H

#include "clang/ConstexprTooling/Debug.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include <memory>

namespace clang {
class ASTMutationListener;
class CompilerInstance;
class DiagnosticConsumer;
namespace tooling {
class CompilationDatabase;
}

namespace constexpr_tools {

/// One observer per translation unit. All callbacks, including finish(), run
/// synchronously on the compiler thread while the source manager is alive.
class Observer {
public:
  virtual ~Observer() = default;
  virtual ASTMutationListener *mutationListener() { return nullptr; }
  virtual void finish() {}
  interp::DebugState &debugger() { return Debugger; }

protected:
  interp::DebugState Debugger;
};

using CreateObserver =
    llvm::function_ref<std::unique_ptr<Observer>(CompilerInstance &)>;

int runObserved(const tooling::CompilationDatabase &Database,
                llvm::ArrayRef<std::string> Sources, CreateObserver Create,
                DiagnosticConsumer *Diagnostics = nullptr);
} // namespace constexpr_tools
} // namespace clang
#endif
