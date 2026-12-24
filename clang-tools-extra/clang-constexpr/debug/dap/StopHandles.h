//===--- StopHandles.h - Stop-scoped DAP handles --------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_STOPHANDLES_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_STOPHANDLES_H

#include "llvm/ADT/ArrayRef.h"
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <vector>

namespace clang::constexpr_tools {

/// DAP handles are valid for one stop and never reused within a session.
class StopHandles {
public:
  enum class Kind { Frame, Locals, Arguments, EvaluationFrame, Evaluation };
  struct Entry {
    Kind Type;
    unsigned Frame;
  };
  explicit StopHandles(int64_t Limit = std::numeric_limits<int32_t>::max())
      : Limit(Limit) {}
  bool begin(unsigned FrameCount, bool HasEvaluation);
  void expire();
  std::optional<Entry> lookup(int64_t Handle) const;
  llvm::ArrayRef<int64_t> frames() const { return Frames; }
  int64_t evaluationFrame() const { return EvaluationFrame; }
  int64_t scope(unsigned Frame, Kind Type) const;

private:
  int64_t add(Kind Type, unsigned Frame = 0);
  int64_t Limit;
  int64_t Next = 0;
  int64_t EvaluationFrame = 0;
  std::vector<int64_t> Frames;
  std::map<int64_t, Entry> Entries;
};

} // namespace clang::constexpr_tools

#endif
