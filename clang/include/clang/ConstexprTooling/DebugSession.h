//===--- DebugSession - Shared interactive execution ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_CONSTEXPRTOOLING_DEBUGSESSION_H
#define LLVM_CLANG_CONSTEXPRTOOLING_DEBUGSESSION_H

#include "clang/ConstexprTooling/Evaluation.h"
#include "clang/ConstexprTooling/ExecutionControl.h"
#include <vector>

namespace clang::constexpr_tools {

struct DebugFrame {
  std::string Name;
  SourceRange Range;
  bool IsEvaluation = false;
};

struct DebugLaunch {
  std::string Program;
  std::string WorkingDirectory;
  std::vector<std::string> Arguments;
  bool StopOnEntry = true;
  bool SkipStandardLibrary = false;
  bool SkipTemplateInstantiations = false;
  bool StepByOpcode = false;
};

/// One synchronous compilation. Frontends control suspension by returning
/// from stopped() with the next run mode or aborting. Borrowed AST and VM
/// objects are only valid on the compiler thread, during the callback.
class DebugSession {
public:
  virtual ~DebugSession() = default;
  int runDebug(DebugLaunch &Options, std::string &Diagnostics);
  ExecutionControl Control;

protected:
  ASTContext *AST = nullptr;
  interp::DebugState *Debug = nullptr;
  std::string ResourceDirectory;
  std::unique_ptr<TemplateInstantiationTracker> Instantiations;
  std::optional<interp::DebugEvaluation> ActiveEvaluation;
  bool ActiveDependentEvaluation = false;
  bool ActiveEvaluationIsStaticAssert = false;

  // Frame indices and variable handles expire when stopped() returns.
  std::vector<DebugFrame> frames(const interp::DebugStop &Stop) const;
  std::vector<interp::DebugVariable> variables(const interp::DebugStop &Stop,
                                               unsigned Index) const;
  bool evaluateInFrame(const interp::DebugStop &Stop, unsigned Index,
                       llvm::StringRef Expression, APValue &Result,
                       std::string &Printed, std::string &Error,
                       interp::DebugState *ExpressionObserver = nullptr);
  void setStepByOpcode(const interp::DebugStop &Stop, bool Enable);
  std::string evaluationFrameName() const;
  SourceRange evaluationRange() const;

  virtual interp::DebugAction stopped(const interp::DebugStop &Stop,
                                      interp::DebugSource Presented,
                                      bool Breakpoint, bool Restored) = 0;
  virtual void attached(CompilerInstance &, interp::DebugState &) {}
  virtual void detached() {}
  virtual void finished() {}
  virtual void beginRoot(const interp::DebugEvaluation &, bool Nested) {}
  virtual void endRoot(const interp::DebugEvaluation &) {}
  virtual void restoreRoot(bool Nested) {}
  virtual void enteringInstantiation(const interp::DebugEvaluation &) {}
  virtual void instantiation(const TemplateInstantiation &) {}
  virtual bool cancelled() const { return false; }
  virtual bool interruptRequested() const { return false; }
  virtual bool seeking() const { return false; }
  virtual bool takeRestoredStop() { return false; }

private:
  class InteractiveObserver;
  DebugLaunch *Options = nullptr;
  std::unique_ptr<EvaluationTracker> Evaluations;
  static void evaluation(void *, const interp::DebugEvaluation &);
  static void templateInstantiation(void *, const TemplateInstantiation &);
  static bool filterEvaluation(void *, interp::DebugEvaluationKind,
                               interp::DebugEvaluationMode, interp::DebugSource,
                               bool, bool);
  interp::DebugAction handleStop(const interp::DebugStop &);
  void flushPendingInstantiation();
  void stopAtTemplateInstantiation(const TemplateInstantiation &);
  SourceLocation instantiationLocation(SourceLocation Loc) const;
  void reset();
  llvm::SmallVector<std::pair<const Decl *, SourceLocation>, 4>
      ActiveInstantiationStack;
  std::optional<TemplateInstantiation> PendingInstantiation;
  struct SuspendedEvaluation {
    interp::DebugEvaluation Evaluation;
    llvm::SmallVector<std::pair<const Decl *, SourceLocation>, 4>
        Instantiations;
    bool Dependent;
    bool StaticAssert;
    StepPosition Position;
  };
  llvm::SmallVector<SuspendedEvaluation, 4> SuspendedEvaluations;
  std::set<SourceLocation::UIntTy> RootedInstantiationLocations;
};
} // namespace clang::constexpr_tools
#endif
