//===-- ThreadConstexpr.h ---------------------------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLDB_SOURCE_PLUGINS_PROCESS_CONSTEXPR_THREADCONSTEXPR_H
#define LLDB_SOURCE_PLUGINS_PROCESS_CONSTEXPR_THREADCONSTEXPR_H

#include "lldb/Target/Thread.h"
#include "llvm/ADT/APSInt.h"

namespace lldb_private {

// Owned by LLDB. Nothing here borrows the compiler's AST or VM storage.
struct ConstexprFrame {
  struct Integer {
    std::string name;
    lldb::BasicType type;
    llvm::APSInt value;
    bool argument;
  };
  std::string name;
  std::string file;
  unsigned line = 0;
  std::vector<Integer> integers;
  std::string disassembly;
};

struct ConstexprStop {
  std::vector<ConstexprFrame> frames;
  std::string description;
  lldb::addr_t pc = 0;
  lldb::break_id_t site = LLDB_INVALID_BREAK_ID;
};

class ThreadConstexpr final : public Thread {
public:
  ThreadConstexpr(Process &process, std::shared_ptr<const ConstexprStop> stop)
      : Thread(process, 1), m_stop(stop) {}
  ~ThreadConstexpr() override { DestroyThread(); }
  const char *GetName() override { return "constexpr"; }
  void RefreshStateAfterStop() override;
  bool CalculateStopInfo() override;
  lldb::RegisterContextSP GetRegisterContext() override;
  lldb::RegisterContextSP
  CreateRegisterContextForFrame(StackFrame *frame) override;
  Status StepIn(bool source, LazyBool, LazyBool) override;
  Status StepOver(bool source, LazyBool) override;
  Status StepOut(uint32_t frame_idx) override;

  void SetSnapshot(std::shared_ptr<const ConstexprStop> stop) {
    m_stop = std::move(stop);
  }
  lldb::StepType next_step = lldb::eStepTypeNone;

private:
  Status Step(lldb::StepType type);
  std::shared_ptr<const ConstexprStop> m_stop;
};
} // namespace lldb_private
#endif
