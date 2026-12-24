//===--- EvaluationTest.cpp - Constexpr evaluation roots ------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Evaluation.h"
#include "clang/ConstexprTooling/Debug.h"
#include "clang/ConstexprTooling/Interpreter.h"
#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/APValue.h"
#include "clang/AST/Expr.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Tooling/Tooling.h"
#include "gtest/gtest.h"
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
struct Observation {
  std::vector<interp::DebugEvaluation> Events;
  std::vector<interp::DebugEvaluation> Filtered;
  std::vector<std::string> Operations;
  bool TriggerNested = false;
  bool RejectEvaluations = false;
  bool InspectVariables = false;
  bool SawStackArgument = false;
  bool SkipExplicitDetach = false;
  unsigned Attachments = 0;
  unsigned EndedFiles = 0;
};

class ObserverAction final : public ASTFrontendAction {
public:
  explicit ObserverAction(Observation &Result) : Result(Result) {}

  std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance &CI,
                                                 llvm::StringRef) override {
    AST = &CI.getASTContext();
    Instantiations =
        std::make_unique<TemplateInstantiationTracker>(CI, nullptr, nullptr);
    Roots = std::make_unique<EvaluationTracker>(*Instantiations);
    installDebugInterpreter(Debugger);
    Debugger.OnEvaluation = [](void *Opaque,
                               const interp::DebugEvaluation &Event) {
      auto &Self = *static_cast<ObserverAction *>(Opaque);
      Self.Result.Events.push_back(Event);
      if (Event.Phase == interp::DebugEvaluationPhase::Begin) {
        Self.Roots->begin(Event);
        // Template locals can already be cached before their use. Force
        // re-entry into this same interpreter to exercise real nesting.
        if (std::exchange(Self.Result.TriggerNested, false)) {
          ASTContext &AST = *Self.AST;
          auto *Literal = IntegerLiteral::Create(
              AST, llvm::APInt(AST.getIntWidth(AST.IntTy), 7), AST.IntTy,
              Event.Source.getLoc());
          Expr::EvalResult Nested;
          auto *Sum = BinaryOperator::Create(
              AST, Literal, Literal, BO_Add, AST.IntTy, VK_PRValue, OK_Ordinary,
              Event.Source.getLoc(), FPOptionsOverride());
          EXPECT_TRUE(Sum->EvaluateAsRValue(Nested, AST));
        }
      } else
        Self.Roots->end(Event.ID);
    };
    Debugger.EvaluationContext = this;
    Debugger.OnPoint = [](void *Opaque, const interp::DebugPoint &Point) {
      auto &Self = *static_cast<ObserverAction *>(Opaque);
      Self.Result.Operations.push_back(
          interp::debugOperationName(Point.Operation).str());
    };
    Debugger.PointContext = this;
    Debugger.FilterEvaluation = [](void *Opaque, interp::DebugEvaluationKind,
                                   interp::DebugEvaluationMode,
                                   interp::DebugSource, bool, bool) {
      return !static_cast<ObserverAction *>(Opaque)->Result.RejectEvaluations;
    };
    Debugger.EvaluationFilterContext = this;
    Debugger.OnFilteredEvaluation = [](void *Opaque,
                                       const interp::DebugEvaluation &Event) {
      static_cast<ObserverAction *>(Opaque)->Result.Filtered.push_back(Event);
    };
    Debugger.FilteredEvaluationContext = this;
    if (Result.InspectVariables) {
      Debugger.stepByOpcode(true);
      Debugger.step(interp::DebugStepKind::Into, {}, 0, true);
      Debugger.HandlerContext = this;
      Debugger.Handler = [](void *Opaque, const interp::DebugStop &Stop) {
        auto &Self = *static_cast<ObserverAction *>(Opaque);
        std::set<uintptr_t> Stack;
        Stop.visitStack(&Stack, [](void *Opaque,
                                  const interp::DebugStackValue &Value) {
          static_cast<std::set<uintptr_t> *>(Opaque)->insert(
              Value.getMemoryAddress());
        });
        std::vector<interp::DebugVariable> Variables;
        for (unsigned I = 0; I != Stop.getFrameCount(); ++I)
          Stop.visitFrameVariables(
              I, &Variables, [](void *Opaque, const interp::DebugVariable &V) {
                static_cast<std::vector<interp::DebugVariable> *>(Opaque)
                    ->push_back(V);
              });
        for (const auto &V : Variables) {
          if (V.getKind() != interp::DebugVariableKind::Argument ||
              V.getName() != "n")
            continue;
          Self.Result.SawStackArgument |= Stack.count(V.getMemoryAddress());
          APValue Value;
          EXPECT_TRUE(V.isAlive());
          EXPECT_TRUE(V.isInitialized());
          EXPECT_TRUE(V.getValue(Value));
          EXPECT_TRUE(Value.isInt());
          if (Value.isInt())
            EXPECT_EQ(Value.getInt(), 3);
        }
        return interp::DebugAction::ContinueEvaluation;
      };
    }
    ByteCode = &CI.getASTContext().getInterpContext();
    {
      interp::DebugState Temporary;
      Temporary.attach(*ByteCode);
    }
    // A detached context accepts a new registration without retaining the
    // previous callback's owner.
    Debugger.attach(*ByteCode);
    ++Result.Attachments;
    Debugger.detach(*ByteCode);
    Debugger.attach(*ByteCode);
    return std::make_unique<ASTConsumer>();
  }

  void EndSourceFileAction() override {
    ++Result.EndedFiles;
    if (ByteCode && !Result.SkipExplicitDetach) {
      Debugger.detach(*ByteCode);
      ByteCode = nullptr;
    }
  }

private:
  ASTContext *AST = nullptr;
  Observation &Result;
  std::unique_ptr<TemplateInstantiationTracker> Instantiations;
  std::unique_ptr<EvaluationTracker> Roots;
  interp::DebugState Debugger;
  interp::Context *ByteCode = nullptr;
};

bool observe(llvm::StringRef Code, Observation &Result,
             std::vector<std::string> Args = {"-std=c++20"}) {
  Args.emplace_back("-fexperimental-new-constant-interpreter");
  return tooling::runToolOnCodeWithArgs(
      std::make_unique<ObserverAction>(Result), Code, Args);
}

TEST(Evaluation, InspectionDoesNotMaterializeScalarArguments) {
  Observation Result;
  Result.InspectVariables = true;
  ASSERT_TRUE(observe("constexpr int f(int n) { return n + 1; }\n"
                      "static_assert(f(3) == 4);", Result));
  EXPECT_TRUE(Result.SawStackArgument);
}

TEST(Evaluation, RegistrationSurvivesEitherOwnerDestructionOrder) {
  Observation Result;
  Result.SkipExplicitDetach = true;
  EXPECT_TRUE(observe("constexpr int n = 3;", Result));
  EXPECT_EQ(Result.Attachments, 1u);
  EXPECT_EQ(Result.EndedFiles, 1u);
}

TEST(Evaluation, FailedStartupDetachesBeforeActionDestruction) {
  Observation Result;
  // The chained PCH has its own diagnostics engine. The outer tool may
  // report success even though BeginSourceFile aborted before EndSourceFile.
  observe("constexpr int n = 3;", Result,
          {"-std=c++20", "-Xclang", "-chain-include", "-Xclang",
           "/nonexistent-constexpr-registration-test.h"});
  EXPECT_EQ(Result.Attachments, 1u);
  EXPECT_EQ(Result.EndedFiles, 0u);
}

TEST(Evaluation, PreservesBeginMetadataAndNesting) {
  Observation Result;
  Result.TriggerNested = true;
  ASSERT_TRUE(observe(R"cpp(
    template <int N> constexpr int value() {
      constexpr int local = N + 1;
      return local;
    }
    constexpr int initialized = value<2>();
    static_assert(initialized == 3);
  )cpp",
                      Result));
  ASSERT_FALSE(Result.Events.empty());
  std::vector<unsigned> Stack;
  std::map<unsigned, interp::DebugEvaluation> Begins;
  bool SawInitializer = false;
  bool SawNested = false;
  for (const auto &Event : Result.Events) {
    if (Event.Phase == interp::DebugEvaluationPhase::Begin) {
      EXPECT_EQ(Event.ParentID, Stack.empty() ? 0 : Stack.back());
      EXPECT_TRUE(Begins.emplace(Event.ID, Event).second);
      Stack.push_back(Event.ID);
      SawInitializer |= Event.Kind == interp::DebugEvaluationKind::Initializer;
      SawNested |= Event.ParentID != 0;
      continue;
    }
    ASSERT_FALSE(Stack.empty());
    EXPECT_EQ(Stack.back(), Event.ID);
    Stack.pop_back();
    const auto &Begin = Begins.at(Event.ID);
    EXPECT_EQ(Begin.Source, Event.Source);
    EXPECT_EQ(Begin.RequiredAt, Event.RequiredAt);
    EXPECT_EQ(Begin.Kind, Event.Kind);
    EXPECT_EQ(Begin.Mode, Event.Mode);
    EXPECT_EQ(Begin.HasDiagnostics, Event.HasDiagnostics);
    EXPECT_EQ(Begin.ParentID, Event.ParentID);
    EXPECT_LE(Begin.Instruction, Event.Instruction);
  }
  EXPECT_TRUE(Stack.empty());
  EXPECT_TRUE(SawInitializer);
  EXPECT_TRUE(SawNested);
}

TEST(Evaluation, FilteredRootsHaveNoVisibleInstructions) {
  Observation Result;
  Result.RejectEvaluations = true;
  ASSERT_TRUE(observe(R"cpp(
    constexpr int add(int n) { return n + 1; }
    constexpr int initialized = add(2);
  )cpp",
                      Result));
  EXPECT_TRUE(Result.Events.empty());
  EXPECT_TRUE(Result.Operations.empty());
  ASSERT_FALSE(Result.Filtered.empty());
  bool SawInitializer = false;
  for (const auto &Event : Result.Filtered) {
    EXPECT_NE(Event.ID, 0u);
    EXPECT_EQ(Event.ParentID, 0u);
    EXPECT_EQ(Event.Phase, interp::DebugEvaluationPhase::End);
    SawInitializer |= Event.Kind == interp::DebugEvaluationKind::Initializer;
  }
  EXPECT_TRUE(SawInitializer);
}

TEST(Evaluation, SpeculativeBytecodeUsesDebugLoop) {
  Observation Result;
  ASSERT_TRUE(observe(R"cpp(
    constexpr int constant(int n) {
      return __builtin_constant_p(n * 2);
    }
    static_assert(constant(3) == 1);
  )cpp",
                      Result));
  EXPECT_NE(std::find(Result.Operations.begin(), Result.Operations.end(),
                      "EndSpeculation"),
            Result.Operations.end());
}

TEST(Evaluation, ReflectionReturnsExitDebugLoop) {
  Observation Result;
  ASSERT_TRUE(observe(R"cpp(
    consteval auto reflected() { return ^^int; }
    constexpr auto info = reflected();
  )cpp",
                      Result, {"-std=c++26", "-Xclang", "-freflection"}));
  EXPECT_NE(std::find(Result.Operations.begin(), Result.Operations.end(),
                      "RetReflect"),
            Result.Operations.end());
}
} // namespace
