//===--- Instantiation.h - Template-instantiation observation --*- C++ -*-===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_INSTANTIATION_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_INSTANTIATION_H

#include "clang/Basic/SourceLocation.h"
#include "llvm/ADT/SmallVector.h"
#include <memory>
#include <optional>

namespace clang {
class ASTContext;
class ASTMutationListener;
class CompilerInstance;
class Decl;

namespace interp {
class DebugSource;
}

namespace constexpr_tools {

struct TemplateInstantiation {
  const Decl *Declaration = nullptr;
  SourceLocation RequiredAt;
  /// Evaluation which directly required this instantiation, or zero when it
  /// was required by ordinary translation-unit processing. Nested
  /// instantiation parents are represented by Stack.
  unsigned RequiredByEvaluation = 0;
  /// Active template-instantiation contexts, ordered outermost first. This is
  /// captured while Sema still has the synthesis stack and lets clients
  /// reconstruct the template call tree rather than seeing completion events
  /// as an unrelated flat stream.
  llvm::SmallVector<std::pair<const Decl *, SourceLocation>, 4> Stack;
};

SourceLocation defaultArgumentUseLocation(const CompilerInstance &Compiler);

class TemplateInstantiationTracker {
public:
  using Handler = void (*)(void *, const TemplateInstantiation &);

  TemplateInstantiationTracker(CompilerInstance &Compiler, void *HandlerContext,
                               Handler OnInstantiation);
  ~TemplateInstantiationTracker();

  ASTMutationListener *listener();
  void beginEvaluation(unsigned ID, SourceLocation RequiredAt,
                       SourceRange Root);
  void endEvaluation(unsigned ID);
  /// Return the active instantiation when Source spells an expression that
  /// was instantiation-dependent in the original template pattern.
  std::optional<TemplateInstantiation>
  dependentContext(interp::DebugSource Source) const;
  /// Return the active Sema instantiation chain. Unlike dependentContext(),
  /// this also covers evaluations reached through already-substituted library
  /// code whose source no longer appears dependent.
  std::optional<TemplateInstantiation>
  activeContext(interp::DebugSource Source) const;
  /// Whether Source spells a non-type template parameter reference in the
  /// original pattern rather than an independently useful folded expression.
  bool isTemplateParameterReference(interp::DebugSource Source) const;
  /// Whether evaluating Source is part of, or spelled inside, a template
  /// instantiation observed by this tracker.
  bool belongsToTemplateInstantiation(interp::DebugSource Source) const;

private:
  struct Impl;
  std::unique_ptr<Impl> State;
};

} // namespace constexpr_tools
} // namespace clang

#endif
