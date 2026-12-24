//===--- SourceLocation.h - Physical source positions ---------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_SOURCELOCATION_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_SOURCELOCATION_H

#include "llvm/ADT/StringRef.h"
#include <cstddef>
#include <optional>

namespace clang::constexpr_tools {

/// One-based UTF-16 column at a byte offset in a physical source buffer.
/// Reject an offset outside the buffer or a malformed UTF-8 line prefix.
std::optional<unsigned> sourceColumn(llvm::StringRef Buffer, size_t Offset);

} // namespace clang::constexpr_tools

#endif
