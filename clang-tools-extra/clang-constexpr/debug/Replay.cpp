//===--- Replay.cpp - Constexpr replay checkpoints ------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Replay.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/SHA256.h"
#include <algorithm>
#include <utility>

using namespace clang::constexpr_tools;

ReplayHistory::Visit ReplayHistory::visit(ReplayPoint Point) {
  if (Target) {
    if (!External) {
      if (ReplayCursor >= Points.size() ||
          !Points[ReplayCursor].samePosition(Point) ||
          Points[ReplayCursor].InputDigest != Point.InputDigest ||
          Points[ReplayCursor].RecalledDigest != Point.RecalledDigest)
        return Visit::Diverged;
      ++ReplayCursor;
    }
    if (Target->Evaluation == Point.Evaluation &&
        Target->Instruction == Point.Instruction) {
      if (!Target->samePosition(Point))
        return Visit::Diverged;
      if (External) {
        if (Points.size() < Limit)
          Points.push_back(std::move(Point));
        else
          Truncated = true;
      } else {
        Points.resize(ReplayCursor);
        // Results observed at or after the target are future data. A suspended
        // parent's root/checkpoint can precede the target even though its
        // result was not produced until much later.
        for (auto It = Results.begin(); It != Results.end();) {
          if (It->second.AfterPoint >= ReplayCursor)
            It = Results.erase(It);
          else
            ++It;
        }
      }
      Target.reset();
      External = false;
      return Visit::Reached;
    }
    if (External) {
      if (Points.size() < Limit)
        Points.push_back(std::move(Point));
      else
        Truncated = true;
    }
    return Visit::Seeking;
  }
  if (Points.size() == Limit) {
    Truncated = true;
    return Visit::Forward;
  }
  Points.push_back(std::move(Point));
  return Visit::Forward;
}

bool ReplayHistory::result(unsigned Evaluation, int64_t Instruction,
                           llvm::StringRef Value) {
  auto Key = std::make_pair(Evaluation, Instruction);
  auto Digest = llvm::SHA256::hash(llvm::arrayRefFromStringRef(Value));
  if (Target && !External) {
    auto It = Results.find(Key);
    return It == Results.end() || (It->second.Digest == Digest &&
                                   It->second.AfterPoint == ReplayCursor);
  }
  if (Results.count(Key) || Results.size() < Limit)
    Results[Key] = {Digest, Points.size()};
  return true;
}

const ReplayPoint *ReplayHistory::current() const {
  return Points.empty() || Truncated ? nullptr : &Points.back();
}

void ReplayHistory::markBreakpoint() {
  if (current())
    Points.back().Breakpoint = true;
}

std::optional<ReplayPoint> ReplayHistory::previous(bool ByOpcode,
                                                   bool ToBreakpoint) const {
  if (!current() || Points.size() < 2)
    return std::nullopt;
  size_t I = Points.size() - 1;
  if (ToBreakpoint) {
    while (I && !Points[--I].Breakpoint) {
    }
    return Points[I].Breakpoint ? std::optional(Points[I]) : std::nullopt;
  }
  if (ByOpcode)
    return Points[I - 1];
  while (I && Points[I - 1].Group == Points.back().Group)
    --I;
  if (!I)
    return std::nullopt;
  --I;
  while (I && Points[I - 1].Group == Points[I].Group)
    --I;
  return Points[I];
}

bool ReplayHistory::seek(const ReplayPoint &Point) {
  if (Truncated ||
      std::none_of(Points.begin(), Points.end(),
                   [&](const auto &P) { return P.samePosition(Point); }))
    return false;
  Target = Point;
  ReplayCursor = 0;
  External = false;
  return true;
}

void ReplayHistory::seekExternal(ReplayPoint Point) {
  Points.clear();
  Results.clear();
  Truncated = false;
  ReplayCursor = 0;
  Target = std::move(Point);
  External = true;
}
