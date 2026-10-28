//===--- Disassembly.cpp - Constexpr tooling disassembly ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Disassembly.h"
#include "Context.h"
#include "FixedPoint.h"
#include "Floating.h"
#include "Function.h"
#include "IntegralAP.h"
#include "InterpState.h"
#include "Opcode.h"
#include "Program.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/raw_ostream.h"
#include <cassert>
#include <cstddef>
#include <memory>
#include <type_traits>

using namespace clang;
using namespace clang::interp;

namespace {
thread_local llvm::SmallVectorImpl<bool> *CurrentPadding = nullptr;

static void recordBytes(llvm::SmallVectorImpl<bool> &Padding, size_t Size) {
  Padding.append(Size, false);
  Padding.append(align(Size) - Size, true);
}

template <typename T> static std::string printArg(Program &P, CodePtr &PC) {
  assert(CurrentPadding);
  llvm::SmallVectorImpl<bool> &Padding = *CurrentPadding;
  if constexpr (std::is_pointer_v<T>) {
    recordBytes(Padding, sizeof(uint32_t));
    uint32_t ID = PC.read<uint32_t>();
    std::string Result;
    llvm::raw_string_ostream OS(Result);
    OS << reinterpret_cast<T>(P.getNativePointer(ID));
    return Result;
  } else {
    recordBytes(Padding, sizeof(T));
    auto Arg = PC.read<T>();
    std::string Result;
    llvm::raw_string_ostream OS(Result);
    if constexpr (std::is_integral_v<T> && sizeof(T) == 1) {
      if constexpr (std::is_signed_v<T>)
        OS << static_cast<int32_t>(Arg);
      else
        OS << static_cast<uint32_t>(Arg);
    } else {
      OS << Arg;
    }
    return Result;
  }
}

template <> std::string printArg<Floating>(Program &, CodePtr &PC) {
  assert(CurrentPadding);
  llvm::SmallVectorImpl<bool> &Padding = *CurrentPadding;
  auto Sem = Floating::deserializeSemantics(*PC);
  unsigned Width = llvm::APFloatBase::semanticsSizeInBits(
      llvm::APFloatBase::EnumToSemantics(Sem));
  auto Memory = std::make_unique<uint64_t[]>(llvm::APInt::getNumWords(Width));
  Floating Result(Memory.get(), Sem);
  Floating::deserialize(*PC, &Result);
  recordBytes(Padding, Result.bytesToSerialize());
  PC += align(Result.bytesToSerialize());
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  OS << std::move(Result);
  return Text;
}

template <bool Signed>
static std::string printIntegralAP(CodePtr &PC,
                                   llvm::SmallVectorImpl<bool> &Padding) {
  using T = IntegralAP<Signed>;
  uint32_t Width = T::deserializeSize(*PC);
  auto Memory = std::make_unique<uint64_t[]>(llvm::APInt::getNumWords(Width));
  T Result(Memory.get(), Width);
  T::deserialize(*PC, &Result);
  recordBytes(Padding, Result.bytesToSerialize());
  PC += align(Result.bytesToSerialize());
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  OS << std::move(Result);
  return Text;
}

template <> std::string printArg<IntegralAP<false>>(Program &, CodePtr &PC) {
  assert(CurrentPadding);
  return printIntegralAP<false>(PC, *CurrentPadding);
}

template <> std::string printArg<IntegralAP<true>>(Program &, CodePtr &PC) {
  assert(CurrentPadding);
  return printIntegralAP<true>(PC, *CurrentPadding);
}

template <> std::string printArg<FixedPoint>(Program &, CodePtr &PC) {
  assert(CurrentPadding);
  llvm::SmallVectorImpl<bool> &Padding = *CurrentPadding;
  auto Result = FixedPoint::deserialize(*PC);
  recordBytes(Padding, Result.bytesToSerialize());
  PC += align(Result.bytesToSerialize());
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  OS << std::move(Result);
  return Text;
}

template <typename T>
static std::string printArg(Program &P, CodePtr &PC,
                            llvm::SmallVectorImpl<bool> &Padding) {
  llvm::SmallVectorImpl<bool> *PreviousPadding = CurrentPadding;
  CurrentPadding = &Padding;
  std::string Result = printArg<T>(P, PC);
  CurrentPadding = PreviousPadding;
  return Result;
}
} // namespace

std::string
constexpr_tools::disassembleInstruction(InterpState &State,
                                        const Function &BytecodeFunction,
                                        CodePtr PC, std::string &Bytes) {
  if (!PC || !(PC >= BytecodeFunction.getCodeBegin()) ||
      PC == BytecodeFunction.getCodeEnd() ||
      !(BytecodeFunction.getCodeEnd() >= PC))
    return {};
  struct {
    std::string Op;
    llvm::SmallVector<std::string> Args;
    llvm::SmallVector<bool> ByteIsPadding;
  } Text;
  auto PrintName = [](const char *Name) { return std::string(Name); };
  CodePtr Start = PC;
  recordBytes(Text.ByteIsPadding, sizeof(Opcode));
  Opcode Op = PC.read<Opcode>();
  Program &P = State.getContext().getProgram();
  llvm::SmallVectorImpl<bool> *PreviousPadding = CurrentPadding;
  CurrentPadding = &Text.ByteIsPadding;
  switch (Op) {
#define GET_DISASM
#include "Opcodes.inc"
#undef GET_DISASM
  }
  CurrentPadding = PreviousPadding;

  std::string Result = Text.Op;
  for (const std::string &Arg : Text.Args)
    Result += " " + Arg;

  static constexpr char Hex[] = "0123456789abcdef";
  size_t Index = 0;
  for (const std::byte *Current = *Start; Current != *PC; ++Current, ++Index) {
    if (Index < Text.ByteIsPadding.size() && Text.ByteIsPadding[Index])
      continue;
    if (!Bytes.empty())
      Bytes.push_back(' ');
    unsigned Value = std::to_integer<unsigned>(*Current);
    Bytes.push_back(Hex[Value >> 4]);
    Bytes.push_back(Hex[Value & 0xf]);
  }
  return Result;
}
