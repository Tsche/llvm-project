//===--- Evaluation.h - Shared constexpr evaluation roots -------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_CONSTEXPRTOOLING_EVALUATION_H
#define LLVM_CLANG_CONSTEXPRTOOLING_EVALUATION_H

#include "clang/ConstexprTooling/Debug.h"
#include "clang/ConstexprTooling/Instantiation.h"
#include "llvm/ADT/ArrayRef.h"

namespace clang::constexpr_tools {

/// Compare recorded paths independently of their starting VM depth. This is
/// a presentation heuristic for grouping repeated folds, not evidence that
/// Clang actually reused a cached value. Never use it to alter VM execution.
template <typename Point, typename Projection>
bool matchesRecordedPath(llvm::ArrayRef<Point> Pattern,
                         llvm::ArrayRef<Point> Points, size_t Start,
                         Projection GetPoint) {
  if (Pattern.empty() || Start > Points.size() ||
      Pattern.size() > Points.size() - Start)
    return false;
  int64_t PatternDepth = GetPoint(Pattern.front()).Depth;
  int64_t PointDepth = GetPoint(Points[Start]).Depth;
  for (size_t I = 0; I != Pattern.size(); ++I) {
    const interp::DebugPoint &LHS = GetPoint(Pattern[I]);
    const interp::DebugPoint &RHS = GetPoint(Points[Start + I]);
    if (LHS.Source != RHS.Source || LHS.Context != RHS.Context ||
        LHS.Operation != RHS.Operation ||
        int64_t(LHS.Depth) - PatternDepth != int64_t(RHS.Depth) - PointDepth)
      return false;
  }
  return true;
}

/// The semantic context of an evaluation root. Template synthesis frames
/// explain why evaluation was requested; they are not interpreter call frames.
struct EvaluationRoot {
  interp::DebugEvaluation Begin;
  std::optional<TemplateInstantiation> InstantiationContext;
  bool IsPreparatory = false;
};

/// Common root attribution for the debugger, trace and coverage frontends.
/// Consumers may choose which roots to display, but share their identity,
/// nesting, template context and preparatory-evaluation classification.
class EvaluationTracker {
public:
  explicit EvaluationTracker(TemplateInstantiationTracker &Instantiations)
      : Instantiations(Instantiations) {}

  const EvaluationRoot &begin(const interp::DebugEvaluation &Event);
  void end(unsigned ID);

  /// Speculative suitability checks are not executions of the user's program.
  static bool isExecutionMode(interp::DebugEvaluationMode Mode);

  static bool isPreparatory(const interp::DebugEvaluation &Event) {
    return !Event.HasDiagnostics && isExecutionMode(Event.Mode);
  }

private:
  TemplateInstantiationTracker &Instantiations;
  llvm::SmallVector<EvaluationRoot, 4> Roots;
};

} // namespace clang::constexpr_tools

#endif
