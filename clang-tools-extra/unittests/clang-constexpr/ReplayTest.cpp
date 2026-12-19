//===--- ReplayTest.cpp - Constexpr inspection tests ----------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Replay.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/SHA256.h"
#include "gtest/gtest.h"
#include <utility>

using namespace clang::constexpr_tools;

namespace {
ReplayPoint point(int64_t Instruction, std::string Group = "expression") {
  return {1, Instruction, "source-digest:opcode", std::move(Group)};
}

TEST(ReplayHistory, OpcodeAndExpressionBoundaries) {
  ReplayHistory History;
  History.visit(point(0, "a"));
  History.visit(point(1, "a"));
  History.visit(point(2, "b"));
  History.visit(point(3, "b"));
  ASSERT_TRUE(History.previous(true, false));
  EXPECT_EQ(History.previous(true, false)->Instruction, 2);
  ASSERT_TRUE(History.previous(false, false));
  EXPECT_EQ(History.previous(false, false)->Instruction, 0);
}

TEST(ReplayHistory, ReverseContinueFindsPreviousBreakpoint) {
  ReplayHistory History;
  History.visit(point(0));
  History.markBreakpoint();
  History.visit(point(1));
  History.visit(point(2));
  History.markBreakpoint();
  ASSERT_TRUE(History.previous(false, true));
  EXPECT_EQ(History.previous(false, true)->Instruction, 0);
}

TEST(ReplayHistory, ValidatedPrefixAndBranchTruncation) {
  ReplayHistory History;
  History.visit(point(0));
  History.visit(point(1));
  History.visit(point(2));
  ASSERT_TRUE(History.seek(point(1)));
  EXPECT_EQ(History.visit(point(0)), ReplayHistory::Visit::Seeking);
  EXPECT_EQ(History.visit(point(1)), ReplayHistory::Visit::Reached);
  ASSERT_TRUE(History.current());
  EXPECT_EQ(History.current()->Instruction, 1);
  EXPECT_EQ(History.previous(true, false)->Instruction, 0);
  EXPECT_FALSE(History.seek(point(2)));
}

TEST(ReplayHistory, SourceOrOpcodeDivergenceFailsClosed) {
  ReplayHistory History;
  History.visit(point(0));
  History.visit(point(1));
  ASSERT_TRUE(History.seek(point(1)));
  ReplayPoint Changed = point(0);
  Changed.Location = "modified-source-digest:other-opcode";
  EXPECT_EQ(History.visit(Changed), ReplayHistory::Visit::Diverged);
  EXPECT_TRUE(History.seeking());
}

TEST(ReplayHistory, ValuesBeforeTargetAreValidated) {
  ReplayHistory History;
  History.visit(point(0));
  History.result(1, 0, "3");
  History.visit(point(1));
  ASSERT_TRUE(History.seek(point(1)));
  History.visit(point(0));
  EXPECT_TRUE(History.result(1, 0, "3"));
  EXPECT_FALSE(History.result(1, 0, "4"));
}

TEST(ReplayHistory, LimitsNeverSilentlyWrap) {
  ReplayHistory History(2);
  History.visit(point(0));
  History.visit(point(1));
  History.visit(point(2));
  EXPECT_TRUE(History.truncated());
  EXPECT_FALSE(History.current());
  EXPECT_FALSE(History.previous(true, false));
}

TEST(ReplayHistory, ExternalReplayChecksTargetIdentity) {
  ReplayHistory History;
  History.seekExternal(point(1));
  EXPECT_EQ(History.visit(point(0)), ReplayHistory::Visit::Seeking);
  ReplayPoint Wrong = point(1);
  Wrong.Group = "other-expression";
  EXPECT_EQ(History.visit(Wrong), ReplayHistory::Visit::Diverged);
}

TEST(ReplayHistory, EvaluationIdentitySeparatesRepeatedLocations) {
  ReplayHistory History;
  ReplayPoint First = point(0), Second = point(0);
  Second.Evaluation = 2;
  History.visit(First);
  History.visit(Second);
  ASSERT_TRUE(History.seek(First));
  EXPECT_EQ(History.visit(Second), ReplayHistory::Visit::Diverged);
}

TEST(ReplayHistory, RewindDiscardsResultsAtAndBeyondTarget) {
  ReplayHistory History(3);
  for (int64_t I = 0; I != 3; ++I) {
    History.visit(point(I));
    History.result(1, I, "old");
  }
  ASSERT_TRUE(History.seek(point(1)));
  EXPECT_EQ(History.visit(point(0)), ReplayHistory::Visit::Seeking);
  EXPECT_TRUE(History.result(1, 0, "old"));
  EXPECT_EQ(History.visit(point(1)), ReplayHistory::Visit::Reached);
  History.result(1, 1, "new");
  History.visit(point(2));
  History.result(1, 2, "new");

  ASSERT_TRUE(History.seek(point(2)));
  History.visit(point(0));
  EXPECT_FALSE(History.result(1, 0, "new"));
  History.visit(point(1));
  EXPECT_TRUE(History.result(1, 1, "new"));
  EXPECT_FALSE(History.result(1, 1, "old"));
}

TEST(ReplayHistory, RewindRetainsResultsByExecutionOrder) {
  ReplayHistory History;
  ReplayPoint OuterBegin = point(0), Nested = point(0), OuterEnd = point(1);
  Nested.Evaluation = 2;
  History.visit(OuterBegin);
  History.result(1, 0, "outer");
  History.visit(Nested);
  History.result(2, 0, "nested");
  History.visit(OuterEnd);
  History.result(1, 1, "future");

  ASSERT_TRUE(History.seek(OuterEnd));
  History.visit(OuterBegin);
  History.visit(Nested);
  History.visit(OuterEnd);
  ASSERT_TRUE(History.seek(OuterEnd));
  History.visit(OuterBegin);
  EXPECT_FALSE(History.result(1, 0, "changed"));
  History.visit(Nested);
  EXPECT_FALSE(History.result(2, 0, "changed"));
}

TEST(ReplayHistory, ExternalReplayReportsMissingHistoryBeforeTarget) {
  ReplayHistory History(1);
  History.seekExternal(point(3));
  EXPECT_EQ(History.visit(point(0)), ReplayHistory::Visit::Seeking);
  EXPECT_FALSE(History.truncated());
  EXPECT_EQ(History.visit(point(1)), ReplayHistory::Visit::Seeking);
  EXPECT_TRUE(History.truncated());
  EXPECT_EQ(History.visit(point(2)), ReplayHistory::Visit::Seeking);
  EXPECT_EQ(History.visit(point(3)), ReplayHistory::Visit::Reached);
  EXPECT_FALSE(History.current());
  EXPECT_FALSE(History.previous(true, false));
}

TEST(ReplayHistory, ExternalReplayResetsOldResultsAndLimits) {
  ReplayHistory History(1);
  History.visit(point(0));
  History.result(1, 0, "old");
  History.visit(point(1));
  ASSERT_TRUE(History.truncated());
  History.seekExternal(point(0));
  EXPECT_FALSE(History.truncated());
  EXPECT_EQ(History.visit(point(0)), ReplayHistory::Visit::Reached);
  History.result(1, 0, "new");
  ASSERT_TRUE(History.seek(point(0)));
  EXPECT_EQ(History.visit(point(0)), ReplayHistory::Visit::Reached);
}

TEST(ReplayHistory, RepeatedExpressionGroupsAreDistinctOccurrences) {
  ReplayHistory History;
  History.visit(point(0, "condition"));
  History.visit(point(1, "body"));
  History.visit(point(2, "condition"));
  History.visit(point(3, "body"));
  ASSERT_TRUE(History.previous(false, false));
  EXPECT_EQ(History.previous(false, false)->Instruction, 2);
  ASSERT_TRUE(History.seek(point(2, "condition")));
  EXPECT_EQ(History.visit(point(0, "condition")),
            ReplayHistory::Visit::Seeking);
  EXPECT_EQ(History.visit(point(1, "body")), ReplayHistory::Visit::Seeking);
  EXPECT_EQ(History.visit(point(2, "condition")),
            ReplayHistory::Visit::Reached);
}

TEST(ReplayHistory, ReturnAndCachedValuesValidateBeforeTargetDispatch) {
  for (bool Cached : {false, true}) {
    ReplayHistory History;
    ReplayPoint Recorded = point(0);
    (Cached ? Recorded.RecalledDigest : Recorded.InputDigest) =
        llvm::SHA256::hash(llvm::arrayRefFromStringRef("3"));
    History.visit(Recorded);
    ASSERT_TRUE(History.seek(Recorded));
    ReplayPoint Changed = Recorded;
    (Cached ? Changed.RecalledDigest : Changed.InputDigest) =
        llvm::SHA256::hash(llvm::arrayRefFromStringRef("4"));
    EXPECT_EQ(History.visit(Changed), ReplayHistory::Visit::Diverged);
    (Cached ? Changed.RecalledDigest : Changed.InputDigest).reset();
    EXPECT_EQ(History.visit(Changed), ReplayHistory::Visit::Diverged);
    EXPECT_EQ(History.visit(Recorded), ReplayHistory::Visit::Reached);
  }
}

TEST(ReplayHistory, AtomicRootCompletionsValidateBeforeTheNextRoot) {
  ReplayHistory History;
  ReplayPoint First{1, -1, "source", "root"};
  ReplayPoint Second{2, -1, "source", "root"};
  History.visit(First);
  History.result(1, -1, "completed:value:3");
  History.visit(Second);
  ASSERT_TRUE(History.seek(Second));
  EXPECT_EQ(History.visit(First), ReplayHistory::Visit::Seeking);
  EXPECT_TRUE(History.result(1, -1, "completed:value:3"));
  EXPECT_FALSE(History.result(1, -1, "completed:value:4"));
  EXPECT_FALSE(History.result(1, -1, "invalid:no-value"));
}

TEST(ReplayHistory, SuspendedParentsDoNotRetainFutureCompletionResults) {
  ReplayHistory History;
  ReplayPoint Parent{1, -1, "parent", "root"};
  ReplayPoint Child{2, -1, "child", "root"};
  ReplayPoint Later = point(0);
  History.visit(Parent);
  History.visit(Child);
  History.visit(Later);
  History.result(1, -1, "future parent completion");
  ASSERT_TRUE(History.seek(Child));
  History.visit(Parent);
  EXPECT_EQ(History.visit(Child), ReplayHistory::Visit::Reached);
  ASSERT_TRUE(History.seek(Child));
  History.visit(Parent);
  // The parent's future result is no longer a known result in this prefix.
  EXPECT_TRUE(History.result(1, -1, "unrecorded value"));
}

TEST(ReplayHistory, ResultsMustAppearAtTheRecordedPrefixPosition) {
  ReplayHistory History;
  ReplayPoint Parent{1, -1, "parent", "root"};
  ReplayPoint Child{2, -1, "child", "root"};
  ReplayPoint Later = point(0);
  History.visit(Parent);
  History.visit(Child);
  History.result(2, -1, "child completion");
  History.visit(Later);
  ASSERT_TRUE(History.seek(Later));
  History.visit(Parent);
  EXPECT_FALSE(History.result(2, -1, "child completion"));
  History.visit(Child);
  EXPECT_TRUE(History.result(2, -1, "child completion"));
}
} // namespace
