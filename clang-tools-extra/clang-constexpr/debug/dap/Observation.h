//===--- Observation.h - Source-oriented observations ---------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_OBSERVATION_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_OBSERVATION_H

#include "ObservationStore.h"
#include "Replay.h"
#include "llvm/Support/JSON.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

namespace clang {
class ASTContext;
class SourceRange;
namespace interp {
struct DebugEvaluation;
struct DebugPoint;
} // namespace interp
namespace constexpr_tools {
struct TemplateInstantiation;

constexpr unsigned InspectionProtocolVersion = 1;

/// Source observations, independent of any editor and of coverage counters.
/// The caller drains batches before stopping and before destroying the AST.
class ObservationCatalog {
public:
  ObservationCatalog(ASTContext &AST, size_t Limit) : AST(AST), Store(Limit) {}
  ReplayPoint evaluation(const interp::DebugEvaluation &Event,
                         const TemplateInstantiation *Context = nullptr);
  ReplayPoint point(const interp::DebugPoint &Point);
  void result(unsigned Evaluation, uint64_t Instruction, llvm::StringRef Value);
  void instantiation(SourceRange Range, SourceRange RequiredAt,
                     llvm::StringRef Name, unsigned Parent);
  llvm::json::Object location(SourceRange Range);
  llvm::json::Array takeBatch() { return Store.takeBatch(); }
  llvm::json::Array sources() const;
  llvm::json::Object limits() const { return Store.limits(); }
  llvm::json::Object truncation() const { return Store.truncation(); }
  bool truncated() const { return Store.truncated(); }
  bool hasPending() const { return Store.hasPending(); }

private:
  ASTContext &AST;
  ObservationStore Store;
  unsigned NextInstantiation = 0;
  std::map<std::string, std::string> Digests;
};

} // namespace constexpr_tools
} // namespace clang

#endif
