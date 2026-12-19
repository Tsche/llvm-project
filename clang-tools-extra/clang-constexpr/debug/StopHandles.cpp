//===--- StopHandles.cpp - Stop-scoped DAP handles ------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "StopHandles.h"

using namespace clang::constexpr_tools;

int64_t StopHandles::add(Kind Type, unsigned Frame) {
  Entries.emplace(++Next, Entry{Type, Frame});
  return Next;
}

bool StopHandles::begin(unsigned FrameCount, bool HasEvaluation) {
  expire();
  uint64_t Needed = uint64_t(FrameCount) * 3 + (HasEvaluation ? 2 : 0);
  if (Limit < Next || Needed > static_cast<uint64_t>(Limit - Next))
    return false;
  for (unsigned I = 0; I != FrameCount; ++I) {
    Frames.push_back(add(Kind::Frame, I));
    add(Kind::Locals, I);
    add(Kind::Arguments, I);
  }
  if (HasEvaluation) {
    EvaluationFrame = add(Kind::EvaluationFrame);
    add(Kind::Evaluation);
  }
  return true;
}

void StopHandles::expire() {
  Entries.clear();
  Frames.clear();
  EvaluationFrame = 0;
}

std::optional<StopHandles::Entry> StopHandles::lookup(int64_t Handle) const {
  auto It = Entries.find(Handle);
  return It == Entries.end() ? std::nullopt : std::optional(It->second);
}

int64_t StopHandles::scope(unsigned Frame, Kind Type) const {
  for (const auto &[ID, Entry] : Entries)
    if (Entry.Type == Type && Entry.Frame == Frame)
      return ID;
  return 0;
}
