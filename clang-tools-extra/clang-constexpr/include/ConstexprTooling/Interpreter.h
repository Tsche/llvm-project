//===--- Interpreter.h - Install the constexpr tool interpreter -*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_INTERPRETER_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_INTERPRETER_H

namespace clang {
namespace interp {
class DebugState;
}

namespace constexpr_tools {

void installDebugInterpreter(interp::DebugState &Debug);

} // namespace constexpr_tools
} // namespace clang

#endif
