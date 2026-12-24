//===--- Disassembly.cpp - Constexpr tooling disassembly ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Disassembly.h"
#include "Disasm.h"
#include "Function.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"

using namespace clang;
using namespace clang::interp;

std::string
constexpr_tools::disassembleInstruction(const Function &BytecodeFunction,
                                        CodePtr PC, std::string &Bytes,
                                        CodePtr *Next) {
  if (!PC || !(PC >= BytecodeFunction.getCodeBegin()) ||
      PC == BytecodeFunction.getCodeEnd() ||
      !(BytecodeFunction.getCodeEnd() >= PC))
    return {};
  struct {
    std::string Op;
    llvm::SmallVector<std::string> Args;
  } Text;
  auto AppendBytes = [&](const std::byte *Data, size_t Size) {
    for (size_t I = 0; I < Size; ++I) {
      if (!Bytes.empty())
        Bytes.push_back(' ');
      unsigned Value = std::to_integer<unsigned>(Data[I]);
      Bytes.push_back(llvm::hexdigit(Value >> 4, true));
      Bytes.push_back(llvm::hexdigit(Value & 15, true));
    }
  };
  AppendBytes(*PC, sizeof(Opcode));
  Opcode Op = PC.read<Opcode>();
  InstructionPrinter Printer(AppendBytes);
  Printer.print(Op, PC, Text);

  if (Next)
    *Next = PC;

  std::string Result = Text.Op;
  for (const std::string &Arg : Text.Args)
    Result += " " + Arg;
  return Result;
}
