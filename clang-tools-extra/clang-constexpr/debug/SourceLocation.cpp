//===--- SourceLocation.cpp - Physical source positions -------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "SourceLocation.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/ConvertUTF.h"

using namespace clang::constexpr_tools;

std::optional<unsigned>
clang::constexpr_tools::sourceColumn(llvm::StringRef Buffer, size_t Offset) {
  if (Offset > Buffer.size())
    return std::nullopt;
  llvm::StringRef Prefix = Buffer.take_front(Offset);
  size_t Newline = Prefix.rfind('\n');
  if (Newline != llvm::StringRef::npos)
    Prefix = Prefix.drop_front(Newline + 1);
  llvm::SmallVector<llvm::UTF16, 64> Units;
  if (!llvm::convertUTF8ToUTF16String(Prefix, Units))
    return std::nullopt;
  return static_cast<unsigned>(Units.size() + 1);
}
