//===--- DebugSessionTest.cpp - Interactive session API ------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/DebugSession.h"
#include "clang/AST/APValue.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FileUtilities.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"
#include "gtest/gtest.h"

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
class TestSession final : public DebugSession {
public:
  std::vector<std::string> Names;
  interp::DebugAction stopped(const interp::DebugStop &Stop,
                              interp::DebugSource, bool Breakpoint,
                              bool Restored) override {
    EXPECT_TRUE(Breakpoint);
    EXPECT_FALSE(Restored);
    auto Frames = frames(Stop);
    if (Frames.empty()) {
      ADD_FAILURE() << "missing stack";
      return interp::DebugAction::AbortEvaluation;
    }
    EXPECT_TRUE(Frames.back().IsEvaluation);
    EXPECT_FALSE(Frames.front().IsEvaluation);
    Names.push_back(Frames.front().Name);
    auto &Lines = Control.Breakpoints.begin()->second;
    if (Frames.front().Name == "outer") {
      Lines = {1};
      Control.Run = RunKind::Out;
    } else {
      EXPECT_EQ(Frames.size(), 3u);
      if (Frames.size() == 3)
        EXPECT_EQ(Frames[1].Name, "outer");
      APValue Result;
      std::string Printed, Error;
      EXPECT_TRUE(evaluateInFrame(Stop, 0, "n + 1", Result, Printed, Error))
          << Error;
      EXPECT_EQ(Printed, "2");
      Lines.clear();
      Control.Run = RunKind::Continue;
    }
    return interp::DebugAction::ContinueEvaluation;
  }
};

TEST(DebugSession, CalleeInterruptsStepOutAndRelaunchResetsState) {
  llvm::SmallString<128> Path;
  int FD;
  ASSERT_FALSE(llvm::sys::fs::createTemporaryFile("constexpr", "cpp", FD, Path));
  llvm::FileRemover Remove(Path);
  {
    llvm::raw_fd_ostream OS(FD, true);
    OS << "constexpr int inner(int n) {\n  return n + 1;\n}\n"
          "constexpr int outer(int n) {\n  return inner(n);\n}\n"
          "static_assert(outer(1) == 2);\n";
  }
  llvm::SmallString<128> Real;
  ASSERT_FALSE(llvm::sys::fs::real_path(Path, Real));
  DebugLaunch Launch;
  Launch.Program = Real.str().str();
  Launch.WorkingDirectory = llvm::sys::path::parent_path(Real).str();
  Launch.Arguments = {"-std=c++20"};
  TestSession Session;
  for (int I = 0; I < 2; ++I) {
    std::string Diagnostics;
    Session.Control.Breakpoints[Launch.Program] = {5};
    ASSERT_EQ(Session.runDebug(Launch, Diagnostics), 0) << Diagnostics;
    EXPECT_EQ(Session.Names, (std::vector<std::string>{"outer", "inner"}));
    Session.Names.clear();
  }
}
} // namespace
