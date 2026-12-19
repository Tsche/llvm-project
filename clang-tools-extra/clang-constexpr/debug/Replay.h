//===--- Replay.h - Constexpr replay checkpoints --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_REPLAY_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_REPLAY_H

#include "llvm/ADT/StringRef.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace clang::constexpr_tools {

/// A position before an instruction (or before a root when Instruction=-1).
/// IDs are run-local; Location includes the source digest to detect divergence.
struct ReplayPoint {
  unsigned Evaluation = 0;
  int64_t Instruction = -1;
  std::string Location;
  std::string Group;
  bool Breakpoint = false;
  // Internal prefix checks also cover values observed before dispatch. These
  // are not part of the externally serialized source/opcode replay token.
  std::optional<std::array<uint8_t, 32>> InputDigest = std::nullopt;
  std::optional<std::array<uint8_t, 32>> RecalledDigest = std::nullopt;

  bool samePosition(const ReplayPoint &Other) const {
    return Evaluation == Other.Evaluation && Instruction == Other.Instruction &&
           Location == Other.Location && Group == Other.Group;
  }
};

/// Experimental history retained for standalone tests only. The adapter runs
/// forward without collecting history. Only an identical recorded prefix may be
/// used for backward stepping. A bounded history never silently wraps.
class ReplayHistory {
public:
  enum class Visit { Forward, Seeking, Reached, Diverged };

  explicit ReplayHistory(size_t Limit = 200000) : Limit(Limit) {}
  Visit visit(ReplayPoint Point);
  void markBreakpoint();
  bool result(unsigned Evaluation, int64_t Instruction, llvm::StringRef Value);
  std::optional<ReplayPoint> previous(bool ByOpcode, bool ToBreakpoint) const;
  bool seek(const ReplayPoint &Point);
  void seekExternal(ReplayPoint Point);
  bool seeking() const { return Target.has_value(); }
  bool truncated() const { return Truncated; }
  const ReplayPoint *current() const;

private:
  size_t Limit;
  std::vector<ReplayPoint> Points;
  size_t ReplayCursor = 0;
  std::optional<ReplayPoint> Target;
  bool External = false;
  bool Truncated = false;
  struct Result {
    std::array<uint8_t, 32> Digest;
    size_t AfterPoint;
  };
  std::map<std::pair<unsigned, int64_t>, Result> Results;
};

} // namespace clang::constexpr_tools

#endif
