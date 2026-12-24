//===--- ObservationStore.cpp - Bounded observation retention -------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ObservationStore.h"
#include "llvm/Support/raw_ostream.h"
#include <utility>

using namespace clang::constexpr_tools;

const llvm::json::Object *ObservationStore::find(llvm::StringRef ID) const {
  auto It = Records.find(ID.str());
  return It == Records.end() ? nullptr : &It->second.Value;
}

namespace {
// Measure compact JSON without allocating an encoded copy of a possibly large
// display value. The admitted records still own the ordinary JSON objects.
class RecordSizeStream final : public llvm::raw_ostream {
public:
  RecordSizeStream() : llvm::raw_ostream(/*Unbuffered=*/true) {}

private:
  void write_impl(const char *, size_t Size) override { Bytes += Size; }
  uint64_t current_pos() const override { return Bytes; }
  uint64_t Bytes = 0;
};
} // namespace

void ObservationStore::markTruncated(bool &Reason) {
  MetadataDirty |= !Reason;
  Reason = true;
}

bool ObservationStore::publish(llvm::StringRef ID, llvm::json::Object Record) {
  std::string Key = ID.str();
  auto Existing = Records.find(Key);
  if (Existing == Records.end() && Records.size() >= Limit) {
    markTruncated(RecordsTruncated);
    return false;
  }
  if (Updates >= Limit * 8) {
    markTruncated(UpdatesTruncated);
    return false;
  }
  Record["id"] = Key;
  llvm::json::Value Serialized(std::move(Record));
  RecordSizeStream Size;
  Size << Serialized;
  uint64_t Bytes = Size.tell();
  uint64_t PreviousBytes =
      Existing == Records.end() ? 0 : Existing->second.Bytes;
  bool RetainedOverflow =
      Bytes > RetainedByteLimit - (RetainedBytes - PreviousBytes);
  bool PendingOverflow = Bytes > BatchByteLimit - PendingBytes;
  if (RetainedOverflow)
    markTruncated(RetainedBytesTruncated);
  if (PendingOverflow)
    markTruncated(BatchBytesTruncated);
  if (RetainedOverflow || PendingOverflow)
    return false;
  ++Updates;
  RetainedBytes = RetainedBytes - PreviousBytes + Bytes;
  PendingBytes += Bytes;
  Records[Key] = {*Serialized.getAsObject(), Bytes};
  Pending.emplace_back(std::move(Serialized));
  return true;
}

ObservationStore::Root *ObservationStore::root(unsigned Evaluation) {
  auto It = Roots.find(Evaluation);
  if (It != Roots.end())
    return &It->second;
  if (Roots.size() >= Limit) {
    markTruncated(RootsTruncated);
    return nullptr;
  }
  return &Roots.try_emplace(Evaluation).first->second;
}

void ObservationStore::associate(unsigned Evaluation, uint64_t Instruction,
                                 llvm::StringRef ID) {
  if (!find(ID))
    return;
  auto Key = std::make_pair(Evaluation, Instruction);
  if (!InstructionRecords.count(Key) && InstructionRecords.size() >= Limit) {
    markTruncated(AssociationsTruncated);
    return;
  }
  InstructionRecords[Key] = ID.str();
}

void ObservationStore::result(unsigned Evaluation, uint64_t Instruction,
                              llvm::StringRef Value) {
  auto It = InstructionRecords.find({Evaluation, Instruction});
  if (It == InstructionRecords.end())
    return;
  std::string ID = std::move(It->second);
  InstructionRecords.erase(It);
  if (const auto *Record = find(ID)) {
    // A computed result must not overwrite a value attributed to a cache
    // read or a returning callee at the same presentation point.
    if (Record->getString("valueRole"))
      return;
    llvm::json::Object Updated = *Record;
    Updated["value"] = Value.str();
    publish(ID, std::move(Updated));
  }
}

void ObservationStore::end(unsigned Evaluation) {
  Roots.erase(Evaluation);
  auto It = InstructionRecords.lower_bound({Evaluation, 0});
  while (It != InstructionRecords.end() && It->first.first == Evaluation)
    It = InstructionRecords.erase(It);
}

llvm::json::Array ObservationStore::takeBatch() {
  llvm::json::Array Result;
  std::swap(Result, Pending);
  PendingBytes = 0;
  MetadataDirty = false;
  return Result;
}

llvm::json::Object ObservationStore::limits() const {
  return llvm::json::Object{
      {"records", static_cast<int64_t>(Limit)},
      {"updates", static_cast<int64_t>(Limit * 8)},
      {"instructionAssociations", static_cast<int64_t>(Limit)},
      {"roots", static_cast<int64_t>(Limit)},
      {"retainedBytes", static_cast<int64_t>(RetainedByteLimit)},
      {"batchBytes", static_cast<int64_t>(BatchByteLimit)}};
}

llvm::json::Object ObservationStore::truncation() const {
  return llvm::json::Object{{"records", RecordsTruncated},
                            {"updates", UpdatesTruncated},
                            {"instructionAssociations", AssociationsTruncated},
                            {"roots", RootsTruncated},
                            {"retainedBytes", RetainedBytesTruncated},
                            {"batchBytes", BatchBytesTruncated}};
}
