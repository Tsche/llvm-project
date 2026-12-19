//===--- Disassembly.h - Constexpr tooling disassembly ---------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DISASSEMBLY_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DISASSEMBLY_H

#include <string>

namespace clang::interp {
class Function;
class InterpState;
class CodePtr;
} // namespace clang::interp

namespace clang::constexpr_tools {

std::string disassembleInstruction(const interp::Function &BytecodeFunction,
                                   interp::CodePtr PC, std::string &Bytes,
                                   interp::CodePtr *Next = nullptr);

} // namespace clang::constexpr_tools

#endif
