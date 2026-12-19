//===--- ObservationStore.h - Bounded observation retention ---------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_OBSERVATIONSTORE_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_OBSERVATIONSTORE_H

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/JSON.h"
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>

namespace clang::constexpr_tools {

/// Bounded, AST-independent storage for a pass's source observations.
class ObservationStore {
public:
  explicit ObservationStore(size_t Limit,
                            size_t RetainedByteLimit = 16 * 1024 * 1024,
                            size_t BatchByteLimit = 4 * 1024 * 1024)
      : Limit(Limit), RetainedByteLimit(RetainedByteLimit),
        BatchByteLimit(BatchByteLimit) {}
  struct Root {
    std::string Group;
    std::string Record;
  };

  const llvm::json::Object *find(llvm::StringRef ID) const;
  bool publish(llvm::StringRef ID, llvm::json::Object Record);
  Root *root(unsigned Evaluation);
  void associate(unsigned Evaluation, uint64_t Instruction, llvm::StringRef ID);
  void result(unsigned Evaluation, uint64_t Instruction, llvm::StringRef Value);
  void end(unsigned Evaluation);
  llvm::json::Array takeBatch();
  llvm::json::Object limits() const;
  llvm::json::Object truncation() const;
  bool truncated() const {
    return RecordsTruncated || UpdatesTruncated || AssociationsTruncated ||
           RootsTruncated || RetainedBytesTruncated || BatchBytesTruncated;
  }
  bool hasPending() const { return MetadataDirty || !Pending.empty(); }

private:
  void markTruncated(bool &Reason);

  size_t Limit;
  size_t RetainedByteLimit;
  size_t BatchByteLimit;
  uint64_t RetainedBytes = 0;
  uint64_t PendingBytes = 0;
  size_t Updates = 0;
  bool RecordsTruncated = false;
  bool UpdatesTruncated = false;
  bool AssociationsTruncated = false;
  bool RootsTruncated = false;
  bool RetainedBytesTruncated = false;
  bool BatchBytesTruncated = false;
  bool MetadataDirty = false;
  struct Record {
    llvm::json::Object Value;
    uint64_t Bytes = 0;
  };
  std::map<std::string, Record> Records;
  std::map<unsigned, Root> Roots;
  std::map<std::pair<unsigned, uint64_t>, std::string> InstructionRecords;
  llvm::json::Array Pending;
};

} // namespace clang::constexpr_tools

#endif
