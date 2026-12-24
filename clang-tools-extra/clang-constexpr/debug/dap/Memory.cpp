//===--- Memory.cpp - Stopped interpreter memory snapshots ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "Memory.h"
#include "clang/ConstexprTooling/Debug.h"
#include "clang/ConstexprTooling/Expression.h"
#include "Observation.h"
#include "clang/AST/Type.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Base64.h"
#include <map>

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
struct Snapshot {
  ASTContext &AST;
  ObservationCatalog &Catalog;
  bool IncludeBytes;
  unsigned NextID = 0;
  int64_t Frame = 0;
  unsigned Total = 0;
  std::map<uintptr_t, std::string> Addresses{};
  llvm::json::Array Objects{};

  llvm::json::Object object(llvm::StringRef Kind, llvm::StringRef Name,
                            llvm::StringRef Type, llvm::StringRef Value,
                            uintptr_t Address, size_t Size) {
    std::string ID = "object:" + std::to_string(++NextID);
    Addresses.try_emplace(Address, ID);
    return llvm::json::Object{{"id", ID},
                              {"kind", Kind.str()},
                              {"name", Name.str()},
                              {"type", Type.str()},
                              {"value", Value.str()},
                              {"storageBytes", static_cast<int64_t>(Size)},
                              {"address", "0x" + llvm::utohexstr(Address)}};
  }
  void pointer(llvm::json::Object &Object,
               std::optional<interp::DebugPointerTarget> Target) {
    if (!Target)
      return;
    Object["pointer"] =
        llvm::json::Object{{"kind", Target->Null      ? "null"
                                    : Target->Address ? "object"
                                                      : "external"},
                           {"address", "0x" + llvm::utohexstr(Target->Address)},
                           {"offset", Target->Offset},
                           {"alive", Target->Alive}};
  }
  void bytes(llvm::json::Object &Object, llvm::ArrayRef<uint8_t> Bytes) {
    if (!IncludeBytes || Bytes.empty())
      return;
    Object["data"] = llvm::encodeBase64(Bytes);
    Object["bytesTruncated"] = static_cast<int64_t>(Bytes.size()) <
                               Object.getInteger("storageBytes").value_or(0);
  }
};
} // namespace

llvm::json::Object constexpr_tools::memorySnapshot(
    ASTContext &AST, const interp::DebugStop &Stop, ObservationCatalog &Catalog,
    llvm::StringRef RunID, uint64_t StopID, unsigned Evaluation,
    bool IncludeBytes, llvm::ArrayRef<int64_t> FrameIDs) {
  Snapshot State{AST, Catalog, IncludeBytes};
  llvm::json::Array Frames;
  for (unsigned I = 0; I != Stop.getFrameCount(); ++I) {
    State.Frame = I < FrameIDs.size() ? FrameIDs[I] : 0;
    if (State.Frame)
      Frames.emplace_back(llvm::json::Object{{"id", State.Frame},
                                             {"name", Stop.getFrameName(I)}});
    Stop.visitFrameVariables(
        I, &State, [](void *Opaque, const interp::DebugVariable &V) {
          auto &S = *static_cast<Snapshot *>(Opaque);
          ++S.Total;
          if (S.Objects.size() >= 2048)
            return;
          std::string Value = V.hasValue()
                                  ? printVariable(S.AST, V)
                                  : "<uninitialized or out of lifetime>";
          auto Object = S.object(
              V.getKind() == interp::DebugVariableKind::Argument ? "argument"
                                                                 : "local",
              V.getName(), V.getType().getAsString(),
              Value.empty() ? "<aggregate>" : Value, V.getMemoryAddress(),
              V.getStorageSize());
          if (S.Frame)
            Object["frameId"] = S.Frame;
          Object["source"] = S.Catalog.location(V.getSource().getRange());
          if (auto Initialized = V.getInitializationState())
            Object["initialized"] = *Initialized;
          Object["alive"] = V.isAlive();
          S.pointer(Object, V.getPointerTarget());
          if (S.IncludeBytes && V.hasValue()) {
            llvm::SmallVector<uint8_t, 64> Bytes;
            V.readValueBytes(Bytes, 128);
            S.bytes(Object, Bytes);
          }
          S.Objects.emplace_back(std::move(Object));
        });
  }
  Stop.visitStack(&State, [](void *Opaque, const interp::DebugStackValue &V) {
    auto &S = *static_cast<Snapshot *>(Opaque);
    ++S.Total;
    if (S.Objects.size() >= 2048)
      return;
    auto Object =
        S.object("operand", "#" + std::to_string(V.getIndex()), V.getTypeName(),
                 V.getValueText(), V.getMemoryAddress(), V.getStorageSize());
    Object["index"] = V.getIndex();
    Object["writable"] = V.isWritable();
    Object["alive"] = true;
    S.pointer(Object, V.getPointerTarget());
    if (S.IncludeBytes) {
      llvm::SmallVector<uint8_t, 64> Bytes;
      V.readBytes(Bytes, 128);
      S.bytes(Object, Bytes);
    }
    S.Objects.emplace_back(std::move(Object));
  });
  Stop.visitAllocations(&State, [](void *Opaque,
                                   const interp::DebugAllocation &A) {
    auto &S = *static_cast<Snapshot *>(Opaque);
    ++S.Total;
    if (S.Objects.size() >= 2048)
      return;
    auto Object =
        S.object("allocation", A.getFormName(), A.getTypeName(),
                 A.getValueText(), A.getMemoryAddress(), A.getStorageSize());
    Object["alive"] = A.isAlive();
    if (auto Initialized = A.getInitializationState())
      Object["initialized"] = *Initialized;
    Object["source"] = S.Catalog.location(A.getSource().getRange());
    if (S.IncludeBytes && A.isAlive()) {
      llvm::SmallVector<uint8_t, 64> Bytes;
      A.readBytes(Bytes, 128);
      S.bytes(Object, Bytes);
    }
    S.Objects.emplace_back(std::move(Object));
  });
  for (auto &Value : State.Objects) {
    auto &Object = *Value.getAsObject();
    if (auto *Pointer = Object.getObject("pointer")) {
      auto Address = Pointer->getString("address").value_or("");
      uint64_t Raw = 0;
      if (Address.consume_front("0x") && !Address.getAsInteger(16, Raw))
        if (auto It = State.Addresses.find(Raw); It != State.Addresses.end())
          (*Pointer)["targetId"] = It->second;
    }
  }
  return llvm::json::Object{
      {"version", 1},
      {"runId", RunID.str()},
      {"stopId", std::to_string(StopID)},
      {"evaluation", Evaluation},
      {"representation", "interpreter-host-storage"},
      {"frames", std::move(Frames)},
      {"objects", std::move(State.Objects)},
      {"truncated", State.Total > 2048},
      {"scope", "Dynamic allocations belong to this evaluation state. Globals "
                "and compiled functions are TU-owned. Deleted entries are "
                "retained only while interpreter pointers require them."}};
}
