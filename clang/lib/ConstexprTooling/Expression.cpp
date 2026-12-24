//===--- Expression.cpp - Debug expression evaluation --------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Expression.h"
#include "clang/AST/APValue.h"
#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Frontend/TextDiagnosticPrinter.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/raw_ostream.h"
#include <memory>
#include <vector>

using namespace clang;

namespace {
static bool filterDebugExpressionEvaluation(void *Opaque,
                                            interp::DebugEvaluationKind,
                                            interp::DebugEvaluationMode,
                                            interp::DebugSource Source, bool,
                                            bool) {
  const auto &SM = *static_cast<const SourceManager *>(Opaque);
  SourceLocation Loc = Source.getLoc();
  return Loc.isValid() && SM.isWrittenInMainFile(SM.getExpansionLoc(Loc));
}

struct DebugExpressionSource {
  const SourceManager *Sources = nullptr;
  unsigned Line = 0;
};

static bool filterDebugExpressionPoint(void *Opaque, interp::DebugSource Source,
                                       const ASTContext &) {
  const auto &Filter = *static_cast<const DebugExpressionSource *>(Opaque);
  SourceLocation Loc = Source.getLoc();
  if (!Filter.Sources || Loc.isInvalid())
    return false;
  PresumedLoc Presumed =
      Filter.Sources->getPresumedLoc(Filter.Sources->getExpansionLoc(Loc));
  return Presumed.isValid() && Presumed.getLine() == Filter.Line;
}

class ExpressionConsumer final : public ASTConsumer {
public:
  ExpressionConsumer(APValue &Result, std::string &PrintedResult,
                     std::string &Error)
      : Result(Result), PrintedResult(PrintedResult), Error(Error) {}

  void HandleTranslationUnit(ASTContext &AST) override {
    for (const Decl *D : AST.getTranslationUnitDecl()->decls()) {
      const auto *Variable = dyn_cast<VarDecl>(D);
      if (!Variable || Variable->getName() != "__clang_constexpr_debug_result")
        continue;
      const Expr *Initializer = Variable->getInit();
      if (Variable->isInvalidDecl() || !Initializer ||
          Initializer->containsErrors() || Initializer->isValueDependent())
        return;
      if (const APValue *Value = Variable->evaluateValue()) {
        // Other APValues may borrow declarations or types from this temporary
        // AST, which is destroyed before evaluateExpression returns.
        if (!Value->isInt() && !Value->isFloat() && !Value->isFixedPoint()) {
          Error = "expression result requires temporary AST storage; only "
                  "integer, floating and fixed-point results are supported";
          return;
        }
        Result = *Value;
        llvm::raw_string_ostream Printed(PrintedResult);
        Value->printPretty(Printed, AST.getPrintingPolicy(),
                           Variable->getType(), &AST);
      }
      return;
    }
  }

private:
  APValue &Result;
  std::string &PrintedResult;
  std::string &Error;
};

class ExpressionAction final : public ASTFrontendAction {
public:
  ExpressionAction(interp::DebugState *Debugger, unsigned ExpressionLine,
                   APValue &Result, std::string &PrintedResult,
                   std::string &Error, bool &HadErrors)
      : Debugger(Debugger), Result(Result), PrintedResult(PrintedResult),
        HadErrors(HadErrors), Error(Error), DiagnosticStream(Error),
        DiagnosticPrinter(DiagnosticStream, DiagnosticOpts) {
    DebugSource.Line = ExpressionLine;
    if (Debugger) {
      PreviousEvaluationFilter = Debugger->FilterEvaluation;
      PreviousEvaluationContext = Debugger->EvaluationFilterContext;
      PreviousPointFilter = Debugger->FilterPoint;
      PreviousPointContext = Debugger->PointFilterContext;
    }
  }

  ~ExpressionAction() override {
    if (Debugger) {
      Debugger->FilterEvaluation = PreviousEvaluationFilter;
      Debugger->EvaluationFilterContext = PreviousEvaluationContext;
      Debugger->FilterPoint = PreviousPointFilter;
      Debugger->PointFilterContext = PreviousPointContext;
    }
  }

  bool BeginInvocation(CompilerInstance &CI) override {
    CI.getDiagnostics().setClient(&DiagnosticPrinter,
                                  /*ShouldOwnClient=*/false);
    return true;
  }

  std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance &CI,
                                                 llvm::StringRef) override {
    if (Debugger) {
      Debugger->FilterEvaluation = filterDebugExpressionEvaluation;
      Debugger->EvaluationFilterContext = &CI.getSourceManager();
      DebugSource.Sources = &CI.getSourceManager();
      Debugger->FilterPoint = filterDebugExpressionPoint;
      Debugger->PointFilterContext = &DebugSource;
      ByteCode = &CI.getASTContext().getInterpContext();
      Debugger->attach(*ByteCode);
    }
    return std::make_unique<ExpressionConsumer>(Result, PrintedResult, Error);
  }

  void EndSourceFileAction() override {
    if (ByteCode) {
      Debugger->detach(*ByteCode);
      ByteCode = nullptr;
    }
    HadErrors = getCompilerInstance().getDiagnostics().hasErrorOccurred();
    DiagnosticStream.flush();
  }

private:
  interp::DebugState *Debugger;
  APValue &Result;
  std::string &PrintedResult;
  bool &HadErrors;
  std::string &Error;
  DiagnosticOptions DiagnosticOpts;
  llvm::raw_string_ostream DiagnosticStream;
  TextDiagnosticPrinter DiagnosticPrinter;
  DebugExpressionSource DebugSource;
  interp::Context *ByteCode = nullptr;
  interp::DebugState::EvaluationFilter PreviousEvaluationFilter = nullptr;
  void *PreviousEvaluationContext = nullptr;
  interp::DebugState::PointFilter PreviousPointFilter = nullptr;
  void *PreviousPointContext = nullptr;
};
} // namespace

const Expr *constexpr_tools::sourceExpression(interp::DebugSource Source) {
  if (const Expr *Expression = Source.asExpr())
    return Expression;
  if (const auto *Parameter =
          dyn_cast_or_null<NonTypeTemplateParmDecl>(Source.asDecl())) {
    if (Parameter->hasDefaultArgument()) {
      const TemplateArgumentLoc &Argument = Parameter->getDefaultArgument();
      if (Argument.getArgument().getKind() == TemplateArgument::Expression)
        return Argument.getSourceExpression();
    }
  }
  if (const auto *Variable = dyn_cast_or_null<VarDecl>(Source.asDecl()))
    return Variable->getInit();
  if (const auto *Assertion =
          dyn_cast_or_null<StaticAssertDecl>(Source.asDecl()))
    return Assertion->getAssertExpr();
  return nullptr;
}

std::string constexpr_tools::printExpression(const ASTContext &AST,
                                             const Expr *Expression) {
  if (!Expression)
    return {};
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  Expression->printPretty(OS, nullptr, AST.getPrintingPolicy());
  return Text;
}

std::string
constexpr_tools::printVariable(ASTContext &AST,
                               const interp::DebugVariable &Variable) {
  APValue Value;
  if (!Variable.getValue(Value))
    return {};
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  Value.printPretty(OS, AST.getPrintingPolicy(), Variable.getType(), &AST);
  return Text;
}

bool constexpr_tools::evaluateExpression(
    ASTContext &AST, llvm::ArrayRef<interp::DebugVariable> Variables,
    llvm::StringRef Expression, llvm::ArrayRef<std::string> Arguments,
    llvm::StringRef ResourceDirectory, interp::DebugState *Debugger,
    APValue &Result, std::string &PrintedResult, std::string &Error) {
  Result = APValue();
  PrintedResult.clear();
  Error.clear();
  std::string Declarations;
  llvm::raw_string_ostream Locals(Declarations);
  llvm::StringSet<> Names;
  for (const interp::DebugVariable &Variable : Variables) {
    llvm::StringRef Name = Variable.getName();
    if (Name.empty() || !Names.insert(Name).second)
      continue;
    APValue Value;
    if (!Variable.getValue(Value))
      continue;
    QualType Type =
        Variable.getType().getNonReferenceType().getUnqualifiedType();
    Type = AST.getCanonicalType(Type);
    if (!Type->isBuiltinType() && !Type->isBitIntType())
      continue;
    // These are snapshots of live interpreter locals. They intentionally are
    // ordinary variables inside an immediate function: a constant-evaluated
    // execution does not imply that the source declarations were constexpr.
    Locals << Type.getAsString(AST.getPrintingPolicy()) << ' ' << Name << " = ";
    Value.printPretty(Locals, AST.getPrintingPolicy(), Type, &AST);
    Locals << ";\n";
  }
  Locals.flush();
  std::string Code;
  llvm::raw_string_ostream Source(Code);
  const SourceManager &SM = AST.getSourceManager();
  if (auto MainFile = SM.getFileEntryRefForID(SM.getMainFileID())) {
    llvm::StringRef MainPath = MainFile->getFileEntry().tryGetRealPathName();
    if (MainPath.empty())
      MainPath = MainFile->getName();
    Source << "#include \"";
    for (char Character : MainPath) {
      if (Character == '\\' || Character == '"')
        Source << '\\';
      Source << Character;
    }
    Source << "\"\n";
  }
  Source << "constexpr auto __clang_constexpr_debug_evaluate() {\n"
         << Declarations;
  unsigned ExpressionLine = 1 + static_cast<unsigned>(llvm::count(Code, '\n'));
  Source << "return (" << Expression
         << ");\n}\nconstexpr auto __clang_constexpr_debug_result = "
            "__clang_constexpr_debug_evaluate();\n";
  Source.flush();

  std::vector<std::string> Args(Arguments.begin(), Arguments.end());
  Args.emplace_back("-fexperimental-new-constant-interpreter");
  if (!ResourceDirectory.empty())
    Args.emplace_back("-resource-dir=" + ResourceDirectory.str());
  bool HadErrors = false;
  bool Parsed = tooling::runToolOnCodeWithArgs(
      std::make_unique<ExpressionAction>(Debugger, ExpressionLine, Result,
                                         PrintedResult, Error, HadErrors),
      Code, Args, "constexpr-debug-expression.cc", "clang-constexpr-debug",
      std::make_shared<PCHContainerOperations>());
  if (!Parsed) {
    if (Error.empty())
      Error = "invalid expression";
    return false;
  }
  if (HadErrors) {
    if (Error.empty())
      Error = "invalid expression";
    return false;
  }
  if (!PrintedResult.empty())
    return true;
  if (Error.empty())
    Error = "expression is not a constant value";
  return false;
}
