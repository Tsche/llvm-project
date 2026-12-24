//===--- Replay.h - Constexpr replay checkpoints --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_REPLAY_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_REPLAY_H

#include <cstdint>
#include <string>

namespace clang::constexpr_tools {

/// A position before an instruction (or before a root when Instruction=-1).
/// IDs are run-local; Location includes the source digest to detect divergence.
struct ReplayPoint {
  unsigned Evaluation = 0;
  int64_t Instruction = -1;
  std::string Location;
  std::string Group;

  bool samePosition(const ReplayPoint &Other) const {
    return Evaluation == Other.Evaluation && Instruction == Other.Instruction &&
           Location == Other.Location && Group == Other.Group;
  }
};

} // namespace clang::constexpr_tools

#endif
