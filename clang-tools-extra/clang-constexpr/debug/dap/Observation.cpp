//===--- Observation.cpp - Source-oriented evaluation observations --------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Observation.h"
#include "clang/ConstexprTooling/Debug.h"
#include "clang/ConstexprTooling/Evaluation.h"
#include "clang/ConstexprTooling/Instantiation.h"
#include "SourceLocation.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/Basic/FileManager.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/SHA256.h"

using namespace clang;
using namespace clang::constexpr_tools;

static llvm::StringRef modeName(interp::DebugEvaluationMode Mode) {
  switch (Mode) {
  case interp::DebugEvaluationMode::ConstantExpression:
    return "constantExpression";
  case interp::DebugEvaluationMode::ConstantExpressionUnevaluated:
    return "unevaluated";
  case interp::DebugEvaluationMode::ConstantFold:
    return "fold";
  case interp::DebugEvaluationMode::IgnoreSideEffects:
    return "ignoreSideEffects";
  case interp::DebugEvaluationMode::PotentialConstantExpression:
    return "potential";
  case interp::DebugEvaluationMode::Count:
    return "unknown";
  }
  return "unknown";
}

static llvm::StringRef kindName(interp::DebugEvaluationKind Kind) {
  switch (Kind) {
  case interp::DebugEvaluationKind::Expression:
    return "expression";
  case interp::DebugEvaluationKind::Initializer:
    return "initializer";
  case interp::DebugEvaluationKind::Destruction:
    return "destruction";
  case interp::DebugEvaluationKind::TemplateInstantiation:
    return "templateInstantiation";
  case interp::DebugEvaluationKind::Count:
    return "unknown";
  }
  return "unknown";
}

static std::string text(const llvm::json::Object &Object) {
  const auto *Source = Object.getObject("source");
  std::string Key = Source ? Source->getString("path").value_or("").str() : "";
  for (auto Field : {"line", "column", "endLine", "endColumn"})
    Key += ":" + std::to_string(Object.getInteger(Field).value_or(0));
  return Key + ":" + Object.getString("digest").value_or("").str();
}

llvm::json::Object ObservationCatalog::location(SourceRange Range) {
  SourceManager &SM = AST.getSourceManager();
  if (Range.isInvalid())
    return {};
  CharSourceRange Expanded = SM.getExpansionRange(Range);
  CharSourceRange FileRange =
      Lexer::makeFileCharRange(Expanded, SM, AST.getLangOpts());
  if (FileRange.isInvalid())
    return {};
  SourceLocation Begin = FileRange.getBegin();
  SourceLocation End = FileRange.getEnd();
  if (SM.getFileID(Begin) != SM.getFileID(End))
    return {};
  auto Entry = SM.getFileEntryRefForID(SM.getFileID(Begin));
  if (!Entry)
    return {};
  llvm::StringRef Path = Entry->getFileEntry().tryGetRealPathName();
  if (Path.empty())
    Path = Entry->getName();
  llvm::SmallString<256> AbsolutePath(Path);
  SM.getFileManager().makeAbsolutePath(AbsolutePath);
  Path = AbsolutePath;
  if (!llvm::json::isUTF8(Path))
    return {};
  auto [It, Inserted] = Digests.try_emplace(Path.str());
  if (Inserted) {
    llvm::StringRef Buffer = SM.getBufferData(SM.getFileID(Begin));
    It->second =
        llvm::toHex(llvm::SHA256::hash(llvm::arrayRefFromStringRef(Buffer)),
                    /*LowerCase=*/true);
  }
  auto Column = [&](SourceLocation Loc) {
    llvm::StringRef Buffer = SM.getBufferData(SM.getFileID(Loc));
    return sourceColumn(Buffer, SM.getFileOffset(Loc));
  };
  auto BeginColumn = Column(Begin);
  auto EndColumn = Column(End);
  if (!BeginColumn || !EndColumn)
    return {};
  return llvm::json::Object{
      {"source",
       llvm::json::Object{{"name", llvm::sys::path::filename(Path).str()},
                          {"path", Path.str()}}},
      {"line", SM.getSpellingLineNumber(Begin)},
      {"column", *BeginColumn},
      {"endLine", SM.getSpellingLineNumber(End)},
      {"endColumn", *EndColumn},
      {"digest", It->second}};
}

ReplayPoint
ObservationCatalog::evaluation(const interp::DebugEvaluation &Event,
                               const TemplateInstantiation *Context) {
  std::string ID = "r:" + std::to_string(Event.ID);
  llvm::json::Object Loc = location(Event.Source.getRange());
  auto RequiredAt = location(SourceRange(Context ? Context->RequiredAt
                                                 : Event.RequiredAt));
  // Identical spellings can be evaluated under different semantic parents
  // or at different instantiation sites. Neither is a VM caller.
  ReplayPoint Point{
      Event.ID, -1, text(Loc),
      ID + ":" + std::to_string(static_cast<unsigned>(Event.Mode)) + ":" +
          std::to_string(static_cast<unsigned>(Event.Kind)) +
          ":parent=" + std::to_string(Event.ObservedParentID) +
          ":required=" + text(RequiredAt)};
  llvm::json::Object Record;
  if (const auto *Existing = Store.find(ID))
    Record = *Existing;
  else {
    Record = llvm::json::Object{
        {"kind", "evaluation"},
        {"evaluation", Event.ID},
        {"parent", Event.ObservedParentID
                       ? "r:" + std::to_string(Event.ObservedParentID)
                       : ""},
        {"location", llvm::json::Object(Loc)},
        {"requiredAt", std::move(RequiredAt)},
        {"mode", modeName(Event.Mode)},
        {"evaluationKind", kindName(Event.Kind)},
        {"preparatory", EvaluationTracker::isPreparatory(Event)},
        {"name", "constant evaluation"},
        {"startInstruction", static_cast<int64_t>(Event.Instruction)},
        {"replay", llvm::json::Object{{"evaluation", Point.Evaluation},
                                      {"instruction", -1},
                                      {"location", Point.Location},
                                      {"group", Point.Group}}}};
    const SourceManager &SM = AST.getSourceManager();
    std::string Source = Lexer::getSourceText(CharSourceRange::getTokenRange(
                                                  Event.Source.getRange()),
                                              SM, AST.getLangOpts())
                             .str();
    if (!Source.empty() && llvm::json::isUTF8(Source))
      Record["name"] = std::move(Source);
    if (Context) {
      llvm::json::Array Frames;
      for (const auto &[Declaration, RequiredAt] : Context->Stack) {
        const auto *Named = dyn_cast_or_null<NamedDecl>(Declaration);
        Frames.emplace_back(llvm::json::Object{
            {"name",
             Named ? Named->getQualifiedNameAsString() : "template context"},
            {"location", location(SourceRange(RequiredAt))}});
      }
      Record["templateContext"] = std::move(Frames);
    }
  }
  Record["status"] =
      Event.Phase == interp::DebugEvaluationPhase::Begin         ? "running"
      : Event.Status == interp::DebugEvaluationStatus::Completed ? "completed"
      : Event.Status == interp::DebugEvaluationStatus::Invalid   ? "invalid"
                                                                 : "aborted";
  if (Event.Value)
    Record["value"] = *Event.Value;
  if (Event.Phase == interp::DebugEvaluationPhase::End)
    Record["bytecodeInstructions"] =
        static_cast<int64_t>(Event.Instruction) -
        Record.getInteger("startInstruction").value_or(0);
  Store.publish(ID, std::move(Record));
  if (Event.Phase == interp::DebugEvaluationPhase::End)
    Store.end(Event.ID);
  return Point;
}

ReplayPoint ObservationCatalog::point(const interp::DebugPoint &Point) {
  llvm::json::Object Loc = location(Point.Source.getRange());
  std::string Group = "r:" + std::to_string(Point.EvaluationID) + ":" +
                      text(Loc) + ":" + std::to_string(Point.Depth);
  // Presentation can fold several operations onto one source range. Keep
  // a cache read distinct from the surrounding executed operations.
  if (Point.RecalledValue)
    Group += ":cached";
  else if (Point.InputValue)
    Group += ":returned";
  ReplayPoint Position{
      Point.EvaluationID, static_cast<int64_t>(Point.EvaluationInstruction),
      text(Loc) +
          ":opcode=" + interp::debugOperationName(Point.Operation).str(),
      Group};
  auto *Root = Store.root(Point.EvaluationID);
  if (!Root)
    return Position;
  if (Root->Group != Group) {
    Root->Group = Group;
    std::string ID = "p:" + std::to_string(Point.EvaluationID) + ":" +
                     std::to_string(Point.EvaluationInstruction);
    Root->Record = ID;
    llvm::json::Object Record{
        {"kind", "expression"},
        {"evaluation", Point.EvaluationID},
        {"parent", "r:" + std::to_string(Point.EvaluationID)},
        {"location", llvm::json::Object(Loc)},
        {"status", "observed"},
        {"name", interp::debugOperationName(Point.Operation)},
        {"instruction", static_cast<int64_t>(Point.EvaluationInstruction)},
        {"depth", Point.Depth},
        {"replay", llvm::json::Object{{"evaluation", Position.Evaluation},
                                      {"instruction", Position.Instruction},
                                      {"location", Position.Location},
                                      {"group", Position.Group}}}};
    if (const Expr *E = Point.Source.asExpr()) {
      std::string Source =
          Lexer::getSourceText(
              CharSourceRange::getTokenRange(E->getSourceRange()),
              AST.getSourceManager(), AST.getLangOpts())
              .str();
      if (!Source.empty() && llvm::json::isUTF8(Source))
        Record["name"] = std::move(Source);
    }
    if (Point.InputValue) {
      Record["value"] = *Point.InputValue;
      Record["valueRole"] = "returned";
    }
    if (Point.RecalledValue) {
      Record["value"] = *Point.RecalledValue;
      Record["reuse"] = "constantExprResult";
      Record["valueRole"] = "cached";
    }
    Store.publish(ID, std::move(Record));
  }
  Store.associate(Point.EvaluationID, Point.Instruction, Root->Record);
  return Position;
}

void ObservationCatalog::result(unsigned Evaluation, uint64_t Instruction,
                                llvm::StringRef Value) {
  Store.result(Evaluation, Instruction, Value);
}

void ObservationCatalog::instantiation(SourceRange Range,
                                       SourceRange RequiredAt,
                                       llvm::StringRef Name, unsigned Parent) {
  Store.publish("t:" + std::to_string(++NextInstantiation),
                llvm::json::Object{
                    {"kind", "templateInstantiation"},
                    {"name", Name.str()},
                    {"location", location(Range)},
                    {"requiredAt", location(RequiredAt)},
                    {"parent", Parent ? "r:" + std::to_string(Parent) : ""},
                    {"status", "completed"}});
}

llvm::json::Array ObservationCatalog::sources() const {
  llvm::json::Array Result;
  for (const auto &[Path, Digest] : Digests)
    Result.emplace_back(llvm::json::Object{{"path", Path}, {"digest", Digest}});
  return Result;
}
