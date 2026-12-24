//===--- ObservationTest.cpp - Constexpr source observations --------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Debug.h"
#include "Observation.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/ASTUnit.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/SHA256.h"
#include "gtest/gtest.h"

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
TEST(ObservationSource, CacheReadDoesNotMergeWithAdjacentExecution) {
  auto AST = tooling::buildASTFromCode("constexpr int n = 42;");
  ASSERT_TRUE(AST);
  ObservationCatalog Catalog(AST->getASTContext(), 10);
  interp::DebugPoint Point;
  Point.EvaluationID = 1;
  Catalog.point(Point);
  Point.Instruction = Point.EvaluationInstruction = 1;
  Point.RecalledValue = "42";
  Catalog.point(Point);
  Point.Instruction = Point.EvaluationInstruction = 2;
  Point.RecalledValue.reset();
  Catalog.point(Point);
  auto Batch = Catalog.takeBatch();
  ASSERT_EQ(Batch.size(), 3u);
  ASSERT_TRUE(Batch[1].getAsObject());
  EXPECT_EQ(Batch[1].getAsObject()->getString("valueRole"), "cached");
  EXPECT_EQ(Batch[1].getAsObject()->getInteger("instruction"), 1);
}

TEST(ObservationSource, ReplayDistinguishesParentsAndUseSites) {
  auto AST = tooling::buildASTFromCode("constexpr int n = 42;");
  ASSERT_TRUE(AST);
  auto &SM = AST->getSourceManager();
  interp::DebugEvaluation Event;
  Event.ID = 3;
  Event.RequiredAt = SM.getLocForStartOfFile(SM.getMainFileID());
  auto Position = [&] {
    ObservationCatalog Catalog(AST->getASTContext(), 10);
    return Catalog.evaluation(Event);
  };
  auto Original = Position();
  Event.ObservedParentID = 1;
  EXPECT_FALSE(Original.samePosition(Position()));
  Event.ObservedParentID = 0;
  Event.RequiredAt = Event.RequiredAt.getLocWithOffset(10);
  EXPECT_FALSE(Original.samePosition(Position()));
}

TEST(ObservationSource, PhysicalLinesAndCompleteBufferDigest) {
  llvm::StringRef Code = "#line 900 \"presumed.cpp\"\nconstexpr int n = 123;";
  auto AST = tooling::buildASTFromCode(Code, "physical.cpp");
  ASSERT_TRUE(AST);
  auto &SM = AST->getSourceManager();
  SourceLocation Start = SM.getLocForStartOfFile(SM.getMainFileID());
  ObservationCatalog Catalog(AST->getASTContext(), 10);
  SourceLocation Number = Start.getLocWithOffset(Code.find("123"));
  auto Location = Catalog.location(SourceRange(Number));
  EXPECT_EQ(Location.getInteger("line"), 2);
  EXPECT_EQ(Location.getInteger("column"), 19);
  EXPECT_EQ(Location.getInteger("endLine"), 2);
  EXPECT_EQ(Location.getInteger("endColumn"), 22);
  ASSERT_TRUE(Location.getObject("source"));
  auto Path = Location.getObject("source")->getString("path");
  ASSERT_TRUE(Path);
  EXPECT_TRUE(Path->ends_with("physical.cpp"));
  EXPECT_FALSE(Path->contains("presumed.cpp"));
  EXPECT_EQ(Location.getString("digest"),
            llvm::toHex(llvm::SHA256::hash(llvm::arrayRefFromStringRef(Code)),
                        /*LowerCase=*/true));
  EXPECT_EQ(Catalog.sources().size(), 1u);

  // The last token ends exactly at EOF, even without a final newline.
  auto EOFToken =
      Catalog.location(SourceRange(Start.getLocWithOffset(Code.size() - 1)));
  EXPECT_EQ(EOFToken.getInteger("endColumn"), 23);
  EXPECT_TRUE(Catalog.location(SourceRange()).empty());
}

TEST(ObservationSource, FirstLineUsesUTF16HalfOpenColumns) {
  llvm::StringRef Code = u8"constexpr auto text = u8\"\u00e9\U0001f600\";";
  auto AST = tooling::buildASTFromCodeWithArgs(Code, {"-std=c++20"});
  ASSERT_TRUE(AST);
  auto &SM = AST->getSourceManager();
  SourceLocation Start = SM.getLocForStartOfFile(SM.getMainFileID());
  ObservationCatalog Catalog(AST->getASTContext(), 10);
  auto Literal =
      Catalog.location(SourceRange(Start.getLocWithOffset(Code.find("u8\""))));
  EXPECT_EQ(Literal.getInteger("line"), 1);
  EXPECT_EQ(Literal.getInteger("column"), 23);
  EXPECT_EQ(Literal.getInteger("endColumn"), 30);
  auto Semicolon =
      Catalog.location(SourceRange(Start.getLocWithOffset(Code.size() - 1)));
  EXPECT_EQ(Semicolon.getInteger("column"), 30);
  EXPECT_EQ(Semicolon.getInteger("endColumn"), 31);
}

TEST(ObservationSource, MacroLocationsUseExpansionTokenRange) {
  llvm::StringRef Code = "#define VALUE 123\nconstexpr int n = VALUE;\n";
  auto AST = tooling::buildASTFromCode(Code);
  ASSERT_TRUE(AST);
  const VarDecl *Variable = nullptr;
  for (const Decl *D : AST->getASTContext().getTranslationUnitDecl()->decls())
    if (const auto *V = dyn_cast<VarDecl>(D))
      Variable = V;
  ASSERT_TRUE(Variable);
  ASSERT_TRUE(Variable->getInit());
  ObservationCatalog Catalog(AST->getASTContext(), 10);
  auto Location = Catalog.location(Variable->getInit()->getSourceRange());
  EXPECT_EQ(Location.getInteger("line"), 2);
  EXPECT_EQ(Location.getInteger("column"), 19);
  EXPECT_EQ(Location.getInteger("endLine"), 2);
  EXPECT_EQ(Location.getInteger("endColumn"), 24);
}

TEST(ObservationSource, LongUnicodeNamesAreNotCutInsideACodePoint) {
  std::string Literal = "u8\"";
  for (unsigned I = 0; I != 119; ++I)
    Literal += u8"\u00e9";
  Literal += '"';
  auto AST = tooling::buildASTFromCodeWithArgs(
      "constexpr auto value = " + Literal + ";", {"-std=c++20"});
  ASSERT_TRUE(AST);
  const VarDecl *Variable = nullptr;
  for (const Decl *D : AST->getASTContext().getTranslationUnitDecl()->decls())
    if (const auto *V = dyn_cast<VarDecl>(D))
      Variable = V;
  ASSERT_TRUE(Variable);
  interp::DebugEvaluation Event;
  Event.Source = Variable->getInit();
  Event.ID = 1;
  ObservationCatalog Catalog(AST->getASTContext(), 10);
  Catalog.evaluation(Event);
  auto Batch = Catalog.takeBatch();
  ASSERT_EQ(Batch.size(), 1u);
  ASSERT_TRUE(Batch[0].getAsObject());
  EXPECT_EQ(Batch[0].getAsObject()->getString("name"), Literal);
}
} // namespace
