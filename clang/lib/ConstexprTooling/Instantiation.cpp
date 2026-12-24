//===--- Instantiation.cpp - Template-instantiation observation ----------===//

#include "clang/ConstexprTooling/Instantiation.h"
#include "clang/ConstexprTooling/Debug.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/ASTMutationListener.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Sema/Sema.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include <set>
#include <string>
#include <tuple>
#include <utility>

using namespace clang;
using namespace clang::constexpr_tools;

SourceLocation clang::constexpr_tools::defaultArgumentUseLocation(
    const CompilerInstance &Compiler) {
  if (!Compiler.hasSema())
    return {};
  const Sema &SemaRef = Compiler.getSema();
  for (const Sema::CodeSynthesisContext &Context :
       llvm::reverse(SemaRef.CodeSynthesisContexts)) {
    switch (Context.Kind) {
    case Sema::CodeSynthesisContext::DefaultTemplateArgumentInstantiation:
    case Sema::CodeSynthesisContext::DefaultFunctionArgumentInstantiation:
    case Sema::CodeSynthesisContext::DefaultTemplateArgumentChecking:
      return Context.PointOfInstantiation;
    default:
      break;
    }
  }
  return {};
}

struct TemplateInstantiationTracker::Impl final : ASTMutationListener {
  struct Location {
    std::string File;
    unsigned Line = 0;
    unsigned Column = 0;

    friend bool operator==(const Location &LHS, const Location &RHS) {
      return LHS.File == RHS.File && LHS.Line == RHS.Line &&
             LHS.Column == RHS.Column;
    }
  };

  struct ActiveEvaluation {
    unsigned ID;
    Location RequiredAt;
    SourceRange Root;
  };

  static const Decl *canonical(const Decl *D) {
    return D ? D->getCanonicalDecl() : nullptr;
  }

  Impl(CompilerInstance &Compiler, void *HandlerContext,
       Handler OnInstantiation)
      : Compiler(Compiler), Context(Compiler.getASTContext()),
        HandlerContext(HandlerContext), OnInstantiation(OnInstantiation) {}

  llvm::SmallVector<std::pair<const Decl *, SourceLocation>, 4>
  synthesisStack() const {
    llvm::SmallVector<std::pair<const Decl *, SourceLocation>, 4> Result;
    if (!Compiler.hasSema())
      return Result;
    for (const Sema::CodeSynthesisContext &Synthesis :
         Compiler.getSema().CodeSynthesisContexts) {
      const Decl *Entity = canonical(Synthesis.Entity);
      if (!Entity || Synthesis.PointOfInstantiation.isInvalid())
        continue;
      // Preserve the full synthesis chain, not just TemplateInstantiation.
      // Constraint substitution, default arguments, aliases, exception
      // specifications, and synthesized functions can all initiate constant
      // evaluation while retaining an outer template as the real root.
      if (Result.empty() || Result.back().first != Entity ||
          Result.back().second != Synthesis.PointOfInstantiation)
        Result.emplace_back(Entity, Synthesis.PointOfInstantiation);
    }
    return Result;
  }

  Location location(SourceLocation Loc) const {
    if (Loc.isInvalid())
      return {};
    PresumedLoc Presumed = Context.getSourceManager().getPresumedLoc(Loc);
    if (Presumed.isInvalid())
      return {};
    return {Presumed.getFilename(), Presumed.getLine(), Presumed.getColumn()};
  }

  void observe(const Decl *Declaration, SourceLocation RequiredAt) {
    Location RequiredLocation = location(RequiredAt);
    if (!OnInstantiation || RequiredLocation.File.empty())
      return;
    Declaration = canonical(Declaration);
    auto Key = std::make_tuple(Declaration, RequiredLocation.File,
                               RequiredLocation.Line, RequiredLocation.Column);
    if (!Observed.insert(std::move(Key)).second)
      return;
    InstantiatedDeclarations.push_back(Declaration);
    TemplateInstantiation Event{Declaration, RequiredAt};
    for (const ActiveEvaluation &Evaluation :
         llvm::reverse(ActiveEvaluations)) {
      if (Evaluation.RequiredAt == RequiredLocation) {
        Event.RequiredByEvaluation = Evaluation.ID;
        break;
      }
    }
    if (Event.RequiredByEvaluation == 0)
      for (const ActiveEvaluation &Evaluation :
           llvm::reverse(ActiveEvaluations)) {
        if (contains(Evaluation.Root, SourceRange(RequiredAt))) {
          Event.RequiredByEvaluation = Evaluation.ID;
          break;
        }
      }
    if (Event.RequiredByEvaluation == 0 && !ActiveEvaluations.empty())
      Event.RequiredByEvaluation = ActiveEvaluations.back().ID;
    Event.Stack = synthesisStack();
    if (Event.Stack.empty() ||
        canonical(Event.Stack.back().first) != Declaration)
      Event.Stack.emplace_back(Declaration, RequiredAt);
    OnInstantiation(HandlerContext, Event);
  }

  bool contains(SourceRange Outer, SourceRange Inner) const {
    if (Outer.isInvalid() || Inner.isInvalid())
      return false;
    const SourceManager &SM = Context.getSourceManager();
    Outer = SM.getExpansionRange(Outer).getAsRange();
    Inner = SM.getExpansionRange(Inner).getAsRange();
    if (!SM.isWrittenInSameFile(Outer.getBegin(), Inner.getBegin()) ||
        !SM.isWrittenInSameFile(Outer.getEnd(), Inner.getEnd()))
      return false;
    return !SM.isBeforeInTranslationUnit(Inner.getBegin(), Outer.getBegin()) &&
           !SM.isBeforeInTranslationUnit(Outer.getEnd(), Inner.getEnd());
  }

  bool sameRange(SourceRange LHS, SourceRange RHS) const {
    return contains(LHS, RHS) && contains(RHS, LHS);
  }

  bool patternWasDependent(const Decl *Pattern, SourceRange Evaluated) const {
    // Substitution preserves source locations, so use the evaluated node only
    // to find its spelling in the template pattern.  The substituted node is
    // necessarily non-dependent by the time constant evaluation starts.
    class Finder final : public RecursiveASTVisitor<Finder> {
    public:
      Finder(const Impl &Tracker, SourceRange Evaluated)
          : Tracker(Tracker), Evaluated(Evaluated) {}

      bool VisitExpr(const Expr *Expression) {
        SourceRange Range = Expression->getSourceRange();
        if (!Tracker.contains(Range, Evaluated))
          return true;

        if (Tracker.sameRange(Range, Evaluated)) {
          FoundExact = true;
          ExactWasDependent |= Expression->isInstantiationDependent();
          return true;
        }

        if (!Closest || Tracker.contains(Closest->getSourceRange(), Range))
          Closest = Expression;
        return true;
      }

      bool wasDependent() const {
        if (FoundExact)
          return ExactWasDependent;
        return Closest && Closest->isInstantiationDependent();
      }

    private:
      const Impl &Tracker;
      SourceRange Evaluated;
      const Expr *Closest = nullptr;
      bool FoundExact = false;
      bool ExactWasDependent = false;
    };

    Finder Search(*this, Evaluated);
    Search.TraverseDecl(const_cast<Decl *>(Pattern));
    return Search.wasDependent();
  }

  const Decl *pattern(const ClassTemplateSpecializationDecl *D) const {
    return D->getTemplateInstantiationPattern();
  }

  const ClassTemplateSpecializationDecl *
  activeDefinition(const ClassTemplateSpecializationDecl *Candidate) const {
    const auto *Definition = dyn_cast_or_null<ClassTemplateSpecializationDecl>(
        Candidate->getDefinition());
    if (!Definition || !Definition->isBeingDefined() ||
        Definition->getPointOfInstantiation().isInvalid())
      return nullptr;
    return Definition;
  }

  bool patternReferencesTemplateParameter(const Decl *Pattern,
                                          SourceRange Evaluated) const {
    class Finder final : public RecursiveASTVisitor<Finder> {
    public:
      Finder(const Impl &Tracker, SourceRange Evaluated)
          : Tracker(Tracker), Evaluated(Evaluated) {}

      bool VisitDeclRefExpr(const DeclRefExpr *Reference) {
        if (isa<NonTypeTemplateParmDecl>(Reference->getDecl()) &&
            Tracker.sameRange(Reference->getSourceRange(), Evaluated))
          Found = true;
        return !Found;
      }

      bool found() const { return Found; }

    private:
      const Impl &Tracker;
      SourceRange Evaluated;
      bool Found = false;
    };

    Finder Search(*this, Evaluated);
    Search.TraverseDecl(const_cast<Decl *>(Pattern));
    return Search.found();
  }

  std::optional<TemplateInstantiation>
  dependentContext(interp::DebugSource Source) const {
    SourceRange Evaluated = Source.getRange();
    for (const ClassTemplateSpecializationDecl *Candidate :
         llvm::reverse(ClassSpecializations)) {
      const ClassTemplateSpecializationDecl *Specialization =
          activeDefinition(Candidate);
      if (!Specialization)
        continue;
      const Decl *Pattern = pattern(Specialization);
      if (Pattern && patternWasDependent(Pattern, Evaluated))
        return TemplateInstantiation{Specialization,
                                     Specialization->getPointOfInstantiation()};
    }
    return std::nullopt;
  }

  std::optional<TemplateInstantiation>
  activeContext(interp::DebugSource Source) const {
    auto Stack = synthesisStack();
    if (Stack.empty())
      return dependentContext(Source);
    TemplateInstantiation Result;
    Result.Declaration = Stack.back().first;
    Result.RequiredAt = Stack.front().second;
    Result.Stack = std::move(Stack);
    return Result;
  }

  bool isTemplateParameterReference(interp::DebugSource Source) const {
    SourceRange Evaluated = Source.getRange();
    for (const ClassTemplateSpecializationDecl *Candidate :
         llvm::reverse(ClassSpecializations)) {
      const ClassTemplateSpecializationDecl *Specialization =
          activeDefinition(Candidate);
      if (!Specialization)
        continue;
      const Decl *Pattern = pattern(Specialization);
      if (Pattern && patternReferencesTemplateParameter(Pattern, Evaluated))
        return true;
    }
    return false;
  }

  bool belongsToTemplateInstantiation(interp::DebugSource Source) const {
    if (Compiler.hasSema() &&
        llvm::any_of(Compiler.getSema().CodeSynthesisContexts,
                     [](const Sema::CodeSynthesisContext &Synthesis) {
                       return Synthesis.Kind ==
                              Sema::CodeSynthesisContext::TemplateInstantiation;
                     }))
      return true;
    SourceRange Evaluated = Source.getRange();
    return llvm::any_of(InstantiatedDeclarations, [&](const Decl *D) {
      return D && contains(D->getSourceRange(), Evaluated);
    });
  }

  void AddedCXXTemplateSpecialization(
      const ClassTemplateDecl *,
      const ClassTemplateSpecializationDecl *D) override {
    ClassSpecializations.push_back(D);
    if (D->getPointOfInstantiation().isValid())
      observe(D, D->getPointOfInstantiation());
  }

  void CompletedTagDefinition(const TagDecl *D) override {
    if (const auto *Specialization =
            dyn_cast<ClassTemplateSpecializationDecl>(D))
      observe(Specialization, Specialization->getPointOfInstantiation());
  }

  void FunctionDefinitionInstantiated(const FunctionDecl *D) override {
    observe(D, D->getPointOfInstantiation());
  }

  void VariableDefinitionInstantiated(const VarDecl *D) override {
    observe(D, D->getPointOfInstantiation());
  }

  CompilerInstance &Compiler;
  ASTContext &Context;
  void *HandlerContext;
  Handler OnInstantiation;
  llvm::SmallVector<ActiveEvaluation, 4> ActiveEvaluations;
  llvm::SmallVector<const ClassTemplateSpecializationDecl *, 8>
      ClassSpecializations;
  llvm::SmallVector<const Decl *, 16> InstantiatedDeclarations;
  std::set<std::tuple<const Decl *, std::string, unsigned, unsigned>> Observed;
};

TemplateInstantiationTracker::TemplateInstantiationTracker(
    CompilerInstance &Compiler, void *HandlerContext, Handler OnInstantiation)
    : State(std::make_unique<Impl>(Compiler, HandlerContext, OnInstantiation)) {
}

TemplateInstantiationTracker::~TemplateInstantiationTracker() = default;

ASTMutationListener *TemplateInstantiationTracker::listener() {
  return State.get();
}

void TemplateInstantiationTracker::beginEvaluation(unsigned ID,
                                                   SourceLocation RequiredAt,
                                                   SourceRange Root) {
  State->ActiveEvaluations.push_back({ID, State->location(RequiredAt), Root});
}

void TemplateInstantiationTracker::endEvaluation(unsigned ID) {
  auto Active =
      llvm::find_if(State->ActiveEvaluations,
                    [ID](const auto &Entry) { return Entry.ID == ID; });
  if (Active != State->ActiveEvaluations.end())
    State->ActiveEvaluations.erase(Active);
}

std::optional<TemplateInstantiation>
TemplateInstantiationTracker::dependentContext(
    interp::DebugSource Source) const {
  return State->dependentContext(Source);
}

std::optional<TemplateInstantiation>
TemplateInstantiationTracker::activeContext(interp::DebugSource Source) const {
  return State->activeContext(Source);
}

bool TemplateInstantiationTracker::isTemplateParameterReference(
    interp::DebugSource Source) const {
  return State->isTemplateParameterReference(Source);
}

bool TemplateInstantiationTracker::belongsToTemplateInstantiation(
    interp::DebugSource Source) const {
  return State->belongsToTemplateInstantiation(Source);
}
