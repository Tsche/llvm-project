//===--- ExecutionControl.h - Constexpr stepping policy ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_CONSTEXPRTOOLING_EXECUTIONCONTROL_H
#define LLVM_CLANG_CONSTEXPRTOOLING_EXECUTIONCONTROL_H

#include "clang/ConstexprTooling/Debug.h"
#include <map>
#include <set>

namespace clang::constexpr_tools {

enum class RunKind { Entry, Continue, Into, Over, Out };

struct SourcePosition {
  std::string File;
  unsigned Line = 0;
};

SourcePosition sourcePosition(ASTContext &AST, SourceLocation Loc);
interp::DebugSource presentationSource(ASTContext *AST,
                                       interp::DebugSource Source);
bool isInsideStaticAssert(ASTContext *AST, interp::DebugSource Source);
unsigned visibleFrameCount(const interp::DebugStop &Stop);

/// Each nested evaluation has an independent VM stack and stepping history.
/// The resume target belongs to the session, even while its root is suspended.
struct StepPosition {
  interp::DebugSource Source;
  unsigned Depth = 0;
  std::optional<unsigned> VMDepth;
};

class ExecutionControl {
public:
  RunKind Run = RunKind::Entry;
  StepPosition Position;
  std::map<std::string, std::set<unsigned>, std::less<>> Breakpoints;

  /// The requested location can differ from the current expression, e.g.
  /// when stopping at a function header or a template instantiation.
  SourcePosition MatchedBreakpoint;

  void resume(interp::DebugState &Debug, const interp::DebugStop &Stop,
              unsigned EvaluationID);
  void endEvaluation(interp::DebugState &Debug, unsigned ID);

  enum class Decision { Resume, Step, Breakpoint };
  Decision check(ASTContext &Context, interp::DebugState &State,
                 const interp::DebugStop &Stop,
                 const interp::DebugEvaluation *Root,
                 interp::DebugSource Presented, bool ByOpcode = false,
                 bool SkipSystem = false, bool Restored = false);

private:
  unsigned ResumeEvaluationID = 0;
  bool isBreakpoint(ASTContext &AST, SourceLocation Loc);
  bool isFunctionHeaderBreakpoint(ASTContext *AST,
                                  const FunctionDecl *CurrentFunction,
                                  interp::DebugSource Presented,
                                  bool EnteredFrame);
};
} // namespace clang::constexpr_tools
#endif
