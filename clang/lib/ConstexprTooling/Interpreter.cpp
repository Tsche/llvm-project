//===--- Interpreter.cpp - Tool-owned constexpr debug interpreter --------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Interpreter.h"
#include "clang/ConstexprTooling/Debug.h"
#include "Disassembly.h"
#include "InterpControlFlow.h"
#include "InterpFrame.h"
#include "InterpState.h"
#include "Opcode.h"
#include "clang/AST/ASTContext.h"

using namespace clang;
using namespace clang::interp;

namespace {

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

static bool interpretDebug(DebugState &Debug, InterpState &S) {
  while (true) {
    CodePtr OpPC = S.PC;
    Opcode Op = S.PC.read<Opcode>();
    SourceInfo CurrentSource = S.Current->getSource(S.PC);
    const Function *Function = S.Current->getFunction();
    std::string Bytes;
    std::string Text;
    if (Debug.WantsDisassembly && Function)
      Text = constexpr_tools::disassembleInstruction(*Function, OpPC, Bytes);
    else if (Debug.WantsDisassembly)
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
    if (Debug.OnPointResult)
      Debug.completedStep(S, CurrentSource, Op, Instruction);
    if (OpReturns(Op))
      return true;
  }
}

} // namespace

void constexpr_tools::installDebugInterpreter(interp::DebugState &Debug) {
  Debug.Interpreter = interpretDebug;
}
