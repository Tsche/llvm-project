//===--- Evaluation.cpp - Shared constexpr evaluation roots --------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Evaluation.h"
#include <cassert>

using namespace clang;
using namespace clang::constexpr_tools;

bool EvaluationTracker::isExecutionMode(interp::DebugEvaluationMode Mode) {
  return Mode != interp::DebugEvaluationMode::PotentialConstantExpression &&
         Mode != interp::DebugEvaluationMode::ConstantExpressionUnevaluated;
}

const EvaluationRoot &
EvaluationTracker::begin(const interp::DebugEvaluation &Event) {
  assert(Event.Phase == interp::DebugEvaluationPhase::Begin);
  assert((Roots.empty() ? Event.ParentID == 0
                        : Event.ParentID == Roots.back().Begin.ID) &&
         "evaluation parent does not match active root");
  EvaluationRoot Root;
  Root.Begin = Event;
  // Diagnostic availability is the existing evaluator's signal for required
  // work versus preparatory folding. Keep this policy in one place; it is not
  // a claim that diagnostic suppression changes the language's semantics.
  Root.IsPreparatory = isPreparatory(Event);
  Root.InstantiationContext = Instantiations.activeContext(Event.Source);
  if (Root.InstantiationContext) {
    Root.Begin.RequiredAt = Root.InstantiationContext->RequiredAt;
    Root.Begin.Kind = interp::DebugEvaluationKind::TemplateInstantiation;
  }
  Instantiations.beginEvaluation(Event.ID, Root.Begin.RequiredAt,
                                 Root.Begin.Source.getRange());
  Roots.push_back(std::move(Root));
  return Roots.back();
}

void EvaluationTracker::end(unsigned ID) {
  assert(!Roots.empty() && Roots.back().Begin.ID == ID &&
         "evaluations must end in nesting order");
  Instantiations.endEvaluation(ID);
  Roots.pop_back();
}
