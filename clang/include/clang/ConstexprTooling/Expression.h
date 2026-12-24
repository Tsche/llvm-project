//===--- Expression.h - Debug expression evaluation ------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_CONSTEXPRTOOLING_EXPRESSION_H
#define LLVM_CLANG_CONSTEXPRTOOLING_EXPRESSION_H

#include "clang/ConstexprTooling/Debug.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include <string>

namespace clang {
class APValue;
class ASTContext;

namespace constexpr_tools {

const Expr *sourceExpression(interp::DebugSource Source);
std::string printExpression(const ASTContext &AST, const Expr *Expression);

std::string printVariable(ASTContext &AST,
                          const interp::DebugVariable &Variable);

/// Export only scalar APValues independent of the temporary compiler AST.
/// Pointer, reference and aggregate results are rejected before AST teardown.
bool evaluateExpression(ASTContext &AST,
                        llvm::ArrayRef<interp::DebugVariable> Variables,
                        llvm::StringRef Expression,
                        llvm::ArrayRef<std::string> Arguments,
                        llvm::StringRef ResourceDirectory,
                        interp::DebugState *Debugger, APValue &Result,
                        std::string &PrintedResult, std::string &Error);

} // namespace constexpr_tools
} // namespace clang

#endif
