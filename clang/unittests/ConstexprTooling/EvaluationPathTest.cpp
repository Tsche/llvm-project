//===--- EvaluationPathTest.cpp - Recorded constexpr paths ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Evaluation.h"
#include "gtest/gtest.h"
#include <limits>
#include <vector>

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
bool matches(llvm::ArrayRef<interp::DebugPoint> Pattern,
             llvm::ArrayRef<interp::DebugPoint> Points, size_t Start = 0) {
  return matchesRecordedPath(
      Pattern, Points, Start,
      [](const interp::DebugPoint &P) -> const interp::DebugPoint & {
        return P;
      });
}

TEST(EvaluationPath, MatchesRelativeCallDepth) {
  std::vector<interp::DebugPoint> Pattern(3);
  Pattern[0].Depth = 1;
  Pattern[1].Depth = 2;
  Pattern[2].Depth = 1;
  std::vector<interp::DebugPoint> Points = Pattern;
  for (auto &Point : Points)
    Point.Depth += 4;
  EXPECT_TRUE(matches(Pattern, Points));
  Points[1].Depth += 1;
  EXPECT_FALSE(matches(Pattern, Points));
}

TEST(EvaluationPath, RejectsDifferentOperationsAndSources) {
  std::vector<interp::DebugPoint> Pattern(1);
  std::vector<interp::DebugPoint> Points = Pattern;
  Points[0].Operation = 0;
  EXPECT_FALSE(matches(Pattern, Points));
  Points = Pattern;
  // Opaque identities are sufficient: the matcher must never dereference ASTs.
  char Identity;
  Points[0].Source = reinterpret_cast<const Stmt *>(&Identity);
  EXPECT_FALSE(matches(Pattern, Points));
}

TEST(EvaluationPath, RejectsDifferentASTContexts) {
  std::vector<interp::DebugPoint> Pattern(1);
  std::vector<interp::DebugPoint> Points = Pattern;
  char Identity;
  Points[0].Context = reinterpret_cast<const ASTContext *>(&Identity);
  EXPECT_FALSE(matches(Pattern, Points));
}

TEST(EvaluationPath, ChecksBoundsWithoutOverflow) {
  std::vector<interp::DebugPoint> Pattern(2);
  std::vector<interp::DebugPoint> Points(3);
  EXPECT_TRUE(matches(Pattern, Points, 1));
  EXPECT_FALSE(matches(Pattern, Points, 2));
  EXPECT_FALSE(matches(Pattern, Points, std::numeric_limits<size_t>::max()));
  EXPECT_FALSE(matches({}, Points));
  EXPECT_FALSE(matches(Pattern, {}));
}
} // namespace
