//===--- StopHandlesTest.cpp - Constexpr inspection tests -----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "StopHandles.h"
#include "gtest/gtest.h"

using namespace clang::constexpr_tools;

namespace {
TEST(StopHandles, VMAndAtomicEvaluationHandlesAreDistinct) {
  StopHandles Handles;
  ASSERT_TRUE(Handles.begin(2, true));
  ASSERT_EQ(Handles.frames().size(), 2u);
  EXPECT_EQ(Handles.lookup(Handles.frames()[0])->Frame, 0u);
  EXPECT_EQ(Handles.lookup(Handles.frames()[1])->Frame, 1u);
  EXPECT_NE(Handles.frames()[1], Handles.frames()[0] + 1);
  EXPECT_EQ(Handles.lookup(Handles.evaluationFrame())->Type,
            StopHandles::Kind::EvaluationFrame);
  for (unsigned I = 0; I != 2; ++I) {
    auto Locals = Handles.lookup(Handles.scope(I, StopHandles::Kind::Locals));
    ASSERT_TRUE(Locals);
    EXPECT_EQ(Locals->Type, StopHandles::Kind::Locals);
    EXPECT_EQ(Locals->Frame, I);
  }
}

TEST(StopHandles, ExpiredHandlesNeverReferToANewStop) {
  StopHandles Handles;
  ASSERT_TRUE(Handles.begin(1, true));
  int64_t Frame = Handles.frames()[0];
  int64_t Scope = Handles.scope(0, StopHandles::Kind::Arguments);
  int64_t Root = Handles.evaluationFrame();
  Handles.expire();
  EXPECT_FALSE(Handles.lookup(Frame));
  ASSERT_TRUE(Handles.begin(1, true));
  EXPECT_GT(Handles.frames()[0], Root);
  EXPECT_FALSE(Handles.lookup(Frame));
  EXPECT_FALSE(Handles.lookup(Scope));
  EXPECT_FALSE(Handles.lookup(Root));
  EXPECT_FALSE(Handles.lookup(-1));
}

TEST(StopHandles, HandleLimitDoesNotWrapOrLeavePartialFrames) {
  StopHandles Handles(5);
  ASSERT_TRUE(Handles.begin(1, true));
  int64_t Frame = Handles.frames()[0];
  EXPECT_FALSE(Handles.begin(1, false));
  EXPECT_TRUE(Handles.frames().empty());
  EXPECT_FALSE(Handles.lookup(Frame));
  EXPECT_EQ(Handles.evaluationFrame(), 0);
  EXPECT_TRUE(Handles.begin(0, false));
  EXPECT_FALSE(Handles.begin(0, true));
}
} // namespace
