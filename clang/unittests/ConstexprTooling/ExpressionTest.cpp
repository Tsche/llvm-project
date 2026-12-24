//===--- ExpressionTest.cpp - Constexpr watch result lifetimes ------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Expression.h"
#include "clang/ConstexprTooling/Interpreter.h"
#include "clang/AST/APValue.h"
#include "clang/Frontend/ASTUnit.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FileUtilities.h"
#include "llvm/Support/raw_ostream.h"
#include "gtest/gtest.h"

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
TEST(Expression, ExportsOnlyASTIndependentResultsAndRestoresFilters) {
  llvm::SmallString<128> Path;
  int FD;
  ASSERT_FALSE(
      llvm::sys::fs::createTemporaryFile("constexpr-watch", "cpp", FD, Path));
  llvm::FileRemover Remove(Path);
  llvm::StringRef Code =
      "struct Box { int value; };\nconstexpr int seed = 1;\n";
  {
    llvm::raw_fd_ostream OS(FD, /*shouldClose=*/true);
    OS << Code;
  }
  auto AST = tooling::buildASTFromCodeWithArgs(Code, {"-std=c++20"}, Path);
  ASSERT_TRUE(AST);
  interp::DebugState Debugger;
  installDebugInterpreter(Debugger);
  int FilterContext = 0;
  auto Filter = [](void *, interp::DebugSource, const ASTContext &) {
    return false;
  };
  Debugger.FilterPoint = Filter;
  Debugger.PointFilterContext = &FilterContext;
  APValue Result;
  std::string Printed, Error;
  auto Evaluate = [&](llvm::StringRef Expression) {
    bool Success =
        evaluateExpression(AST->getASTContext(), {}, Expression, {"-std=c++20"},
                           {}, &Debugger, Result, Printed, Error);
    EXPECT_EQ(Debugger.FilterPoint, Filter);
    EXPECT_EQ(Debugger.PointFilterContext, &FilterContext);
    return Success;
  };
  ASSERT_TRUE(Evaluate("seed + 2"));
  ASSERT_TRUE(Result.isInt());
  EXPECT_EQ(Result.getInt(), 3);
  EXPECT_EQ(Printed, "3");
  EXPECT_TRUE(Error.empty());
  EXPECT_FALSE(Evaluate("static_cast<const int *>(nullptr)"));
  EXPECT_TRUE(Result.isAbsent());
  EXPECT_TRUE(Printed.empty());
  EXPECT_NE(Error.find("temporary AST"), std::string::npos);
  EXPECT_FALSE(Evaluate("Box{3}"));
  EXPECT_TRUE(Printed.empty());
  EXPECT_NE(Error.find("temporary AST"), std::string::npos);
  ASSERT_TRUE(Evaluate("4.5"));
  EXPECT_TRUE(Result.isFloat());
  EXPECT_TRUE(Error.empty());
}
} // namespace
