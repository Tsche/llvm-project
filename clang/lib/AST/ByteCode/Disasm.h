//===--- Disasm.h - Bytecode instruction formatting ------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_AST_INTERP_DISASM_H
#define LLVM_CLANG_AST_INTERP_DISASM_H

#include "DeclOrExpr.h"
#include "FixedPoint.h"
#include "Floating.h"
#include "Function.h"
#include "IntegralAP.h"
#include "Opcode.h"
#include "Record.h"
#include "Source.h"
#include "clang/AST/Reflection.h"
#include "llvm/Support/raw_ostream.h"
#include <memory>
#include <string>
#include <type_traits>
#include <utility>

namespace clang::interp {

/// Share operand decoding between Function::dump and the optional debugger.
/// Report the serialized payload before alignment, so clients never display
/// padding. The ordinary dump instantiates this with a no-op visitor.
template <typename ByteVisitor> class InstructionPrinter {
  ByteVisitor Visit;

  template <typename T> std::string printArg(CodePtr &PC) {
    std::string Text;
    llvm::raw_string_ostream OS(Text);
    if constexpr (std::is_pointer_v<T>) {
      Visit(*PC, sizeof(uintptr_t));
      OS << reinterpret_cast<const void *>(PC.read<uintptr_t>());
    } else if constexpr (std::is_same_v<T, Floating>) {
      auto Sem = Floating::deserializeSemantics(*PC);
      unsigned Width = llvm::APFloatBase::semanticsSizeInBits(
          llvm::APFloatBase::EnumToSemantics(Sem));
      auto Memory =
          std::make_unique<uint64_t[]>(llvm::APInt::getNumWords(Width));
      Floating Value(Memory.get(), Sem);
      Floating::deserialize(*PC, &Value);
      printSerialized(PC, OS, Value);
    } else if constexpr (std::is_same_v<T, IntegralAP<false>> ||
                         std::is_same_v<T, IntegralAP<true>>) {
      uint32_t Width = T::deserializeSize(*PC);
      auto Memory =
          std::make_unique<uint64_t[]>(llvm::APInt::getNumWords(Width));
      T Value(Memory.get(), Width);
      T::deserialize(*PC, &Value);
      printSerialized(PC, OS, Value);
    } else if constexpr (std::is_same_v<T, FixedPoint>) {
      auto Value = FixedPoint::deserialize(*PC);
      printSerialized(PC, OS, Value);
    } else {
      Visit(*PC, sizeof(T));
      auto Value = PC.read<T>();
      // Print byte-sized integers numerically, including signed characters.
      if constexpr (std::is_integral_v<T> && sizeof(T) == 1)
        OS << static_cast<int>(Value);
      else
        OS << Value;
    }
    return Text;
  }

  template <typename T>
  void printSerialized(CodePtr &PC, llvm::raw_ostream &OS, T &Value) {
    size_t Size = Value.bytesToSerialize();
    Visit(*PC, Size);
    PC += align(Size);
    OS << std::move(Value);
  }

public:
  explicit InstructionPrinter(ByteVisitor Visit) : Visit(Visit) {}

  /// PC points just past Op on entry and to the next opcode on return.
  template <typename Instruction>
  void print(Opcode Op, CodePtr &PC, Instruction &Text) {
    auto PrintName = [](const char *Name) { return std::string(Name); };
    switch (Op) {
#define GET_DISASM
#include "Opcodes.inc"
#undef GET_DISASM
    }
  }
};

template <typename ByteVisitor>
InstructionPrinter(ByteVisitor) -> InstructionPrinter<ByteVisitor>;

} // namespace clang::interp

#endif
