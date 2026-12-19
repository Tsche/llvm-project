//===--- SourceLocationTest.cpp - Constexpr inspection tests --------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "SourceLocation.h"
#include "gtest/gtest.h"

using namespace clang::constexpr_tools;

namespace {
TEST(InspectionSource, PhysicalUTF16ColumnsAndEOF) {
  llvm::StringRef Buffer = u8"a\u00e9\U0001f600\tz\n\u03bb";
  EXPECT_EQ(sourceColumn(Buffer, 0), 1u);
  EXPECT_EQ(sourceColumn(Buffer, 1), 2u);
  EXPECT_EQ(sourceColumn(Buffer, 3), 3u);
  EXPECT_EQ(sourceColumn(Buffer, 7), 5u);
  EXPECT_EQ(sourceColumn(Buffer, 8), 6u);
  EXPECT_EQ(sourceColumn(Buffer, 10), 1u);
  EXPECT_EQ(sourceColumn(Buffer, Buffer.size()), 2u);
  EXPECT_FALSE(sourceColumn(Buffer, Buffer.size() + 1));
  EXPECT_FALSE(sourceColumn(Buffer, 2));
  EXPECT_EQ(sourceColumn("", 0), 1u);
  EXPECT_EQ(sourceColumn("a\n", 2), 1u);
}
} // namespace
