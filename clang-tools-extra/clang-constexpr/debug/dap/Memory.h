//===--- Memory.h - Stopped interpreter memory snapshots --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_MEMORY_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_MEMORY_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/JSON.h"
namespace clang {
class ASTContext;
namespace interp {
struct DebugStop;
}
namespace constexpr_tools {
class ObservationCatalog;
llvm::json::Object memorySnapshot(ASTContext &AST,
                                  const interp::DebugStop &Stop,
                                  ObservationCatalog &Catalog,
                                  llvm::StringRef RunID, uint64_t StopID,
                                  unsigned Evaluation, bool IncludeBytes,
                                  llvm::ArrayRef<int64_t> FrameIDs);
} // namespace constexpr_tools
} // namespace clang
#endif
