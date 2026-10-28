//===--- Interpreter.cpp - Tool-owned constexpr debug interpreter --------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ConstexprTooling/Interpreter.h"
#include "ConstexprTooling/Debug.h"
#include "Disassembly.h"
#include "Interp.h"
#include "InterpFrame.h"
#include "InterpState.h"
#include "Opcode.h"
#include "clang/AST/ASTContext.h"
#include "llvm/Support/ErrorHandling.h"

using namespace clang;
using namespace clang::interp;

namespace {

PRESERVE_NONE static bool RetValue(InterpState &) {
  llvm::report_fatal_error("Interpreter cannot return values");
}

static bool Jmp(InterpState &S, CodePtr OpPC, int32_t Offset) {
  S.PC += Offset;
  return S.noteStep(OpPC);
}

static bool Jt(InterpState &S, CodePtr OpPC, int32_t Offset) {
  if (S.Stk.pop<bool>()) {
    S.PC += Offset;
    return S.noteStep(OpPC);
  }
  return true;
}

static bool Jf(InterpState &S, CodePtr OpPC, int32_t Offset) {
  if (!S.Stk.pop<bool>()) {
    S.PC += Offset;
    return S.noteStep(OpPC);
  }
  return true;
}

// Instantiate Clang's ordinary generated dispatchers in their conventional
// loop form. The production clangAST copy remains tail-call threaded.
#define MUSTTAIL
#define USE_TAILCALLS 0
#define GET_INTERPFN_DISPATCHERS
#include "Opcodes.inc"
#undef GET_INTERPFN_DISPATCHERS
static_assert(!USE_TAILCALLS,
              "the debugger-owned interpreter requires loop dispatch");
#undef USE_TAILCALLS
#undef MUSTTAIL

using InterpFn = bool (*)(InterpState &) PRESERVE_NONE;
const InterpFn InterpFunctions[] = {
#define GET_INTERPFN_LIST
#include "Opcodes.inc"
#undef GET_INTERPFN_LIST
};

static bool opReturns(Opcode Op) {
  return Op == OP_RetVoid || Op == OP_RetValue || Op == OP_NoRet ||
         Op == OP_RetSint8 || Op == OP_RetUint8 || Op == OP_RetSint16 ||
         Op == OP_RetUint16 || Op == OP_RetSint32 || Op == OP_RetUint32 ||
         Op == OP_RetSint64 || Op == OP_RetUint64 || Op == OP_RetIntAP ||
         Op == OP_RetIntAPS || Op == OP_RetBool || Op == OP_RetFixedPoint ||
         Op == OP_RetPtr || Op == OP_RetMemberPtr || Op == OP_RetFloat ||
         Op == OP_EndSpeculation;
}

static bool interpretDebug(DebugState &Debug, InterpState &S) {
  while (true) {
    CodePtr OpPC = S.PC;
    Opcode Op = S.PC.read<Opcode>();
    SourceInfo CurrentSource = S.Current->getSource(S.PC);
    const Function *Function = S.Current->getFunction();
    std::string Bytes;
    std::string Text;
    if (Debug.WantsDisassembly && Function)
      Text = constexpr_tools::disassembleInstruction(S, *Function, OpPC, Bytes);
    else
      Text = debugOperationName(Op).str();
    if (!Debug.atStepPoint(S, CurrentSource, Op, std::move(Text),
                           std::move(Bytes)))
      return false;

    // Commit the instruction before dispatch. A handler may recursively enter
    // interpretDebug(), and its first instruction must follow the call in the
    // trace rather than sharing the call's timestamp.
    const uint64_t Instruction = Debug.instructionCount();
    Debug.countInstructions(1);
    if (!InterpFunctions[Op](S))
      return false;
    Debug.completedStep(S, CurrentSource, Op, Instruction);
    if (opReturns(Op))
      return true;
  }
}

} // namespace

void constexpr_tools::installDebugInterpreter(interp::DebugState &Debug) {
  Debug.Interpreter = interpretDebug;
}
