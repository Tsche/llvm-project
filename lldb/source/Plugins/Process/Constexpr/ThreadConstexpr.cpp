//===-- ThreadConstexpr.cpp -----------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ThreadConstexpr.h"
#include "lldb/Expression/DWARFExpressionList.h"
#include "lldb/Symbol/CompilerType.h"
#include "lldb/Symbol/TypeSystem.h"
#include "lldb/Symbol/Variable.h"
#include "lldb/Symbol/VariableList.h"
#include "lldb/Target/Process.h"
#include "lldb/Target/RegisterContext.h"
#include "lldb/Target/StackFrame.h"
#include "lldb/Target/StackFrameList.h"
#include "lldb/Target/StopInfo.h"
#include "lldb/Target/Target.h"
#include "lldb/Target/ThreadPlan.h"
#include "lldb/Utility/RegisterInfo.h"
#include "lldb/Utility/RegisterValue.h"
#include "lldb/Utility/Scalar.h"
#include "lldb/Utility/Stream.h"
#include "lldb/ValueObject/ValueObjectConstResult.h"

using namespace lldb;
using namespace lldb_private;

namespace {
// The compiler implements a whole semantic step, including nested evaluations.
// Never ask LLDB to walk machine instructions or plant temporary trap opcodes.
class ConstexprPlan final : public ThreadPlan {
public:
  ConstexprPlan(Thread &thread, StepType type)
      : ThreadPlan(eKindGeneric, "constexpr step", thread, eVoteYes,
                   eVoteNoOpinion),
        m_type(type) {}
  void GetDescription(Stream *s, DescriptionLevel) override {
    s->PutCString(m_description.empty() ? GetName() : m_description.c_str());
  }
  bool ValidatePlan(Stream *) override { return true; }
  bool WillStop() override { return true; }
  StateType GetPlanRunState() override { return eStateStepping; }
  bool DoWillResume(StateType, bool current) override {
    if (current)
      static_cast<ThreadConstexpr &>(GetThread()).next_step = m_type;
    return true;
  }
  bool DoPlanExplainsStop(Event *) override { return true; }
  bool ShouldStop(Event *) override {
    auto info = GetPrivateStopInfo();
    bool stepped = info && info->GetStopReason() == eStopReasonTrace;
    if (stepped)
      m_description = info->GetDescription();
    SetPlanComplete(stepped);
    return true;
  }

private:
  StepType m_type;
  std::string m_description;
};

class VMRegisters final : public RegisterContext {
public:
  VMRegisters(Thread &thread, uint32_t index, addr_t pc)
      : RegisterContext(thread, index), m_pc(pc) {}
  void InvalidateAllRegisters() override {}
  size_t GetRegisterCount() override { return 1; }
  const RegisterInfo *GetRegisterInfoAtIndex(size_t i) override {
    static const RegisterInfo pc = [] {
      RegisterInfo info{};
      info.name = "pc";
      info.encoding = eEncodingUint;
      info.format = eFormatHex;
      info.byte_size = 8;
      for (auto &kind : info.kinds)
        kind = LLDB_INVALID_REGNUM;
      info.kinds[eRegisterKindGeneric] = LLDB_REGNUM_GENERIC_PC;
      info.kinds[eRegisterKindLLDB] = 0;
      return info;
    }();
    return i == 0 ? &pc : nullptr;
  }
  size_t GetRegisterSetCount() override { return 1; }
  const RegisterSet *GetRegisterSet(size_t i) override {
    static const uint32_t indices[] = {0};
    static const RegisterSet regs{"Constexpr VM", "vm", 1, indices};
    return i == 0 ? &regs : nullptr;
  }
  bool ReadRegister(const RegisterInfo *info, RegisterValue &value) override {
    if (!info || info->kinds[eRegisterKindLLDB] != 0)
      return false;
    value.SetUInt64(m_pc);
    return true;
  }
  bool WriteRegister(const RegisterInfo *, const RegisterValue &) override {
    return false;
  }

private:
  addr_t m_pc;
};

class VMFrame final : public StackFrame {
public:
  VMFrame(const ThreadSP &thread, uint32_t index, const ConstexprFrame &data,
          addr_t pc, addr_t cfa)
      : StackFrame(thread, index, index,
                   std::make_shared<VMRegisters>(*thread, index, pc), cfa, pc,
                   true, nullptr),
        m_name(data.name), m_integers(data.integers) {
    m_stack_frame_kind = Kind::Synthetic;
    m_disassembly.PutCString(data.disassembly);
    // There is no object file from which LLDB could resolve further symbols.
    m_flags.Set(eSymbolContextEverything);
    if (data.line && !data.file.empty()) {
      auto &line = m_sc.line_entry;
      line.synthetic = true;
      line.file_sp = std::make_shared<SupportFile>(FileSpec(data.file));
      line.original_file_sp = line.file_sp;
      line.line = data.line;
      line.range = AddressRange(Address(pc), 1);
    }
    for (const auto &v : m_integers) {
      auto scope =
          v.argument ? eValueTypeVariableArgument : eValueTypeVariableLocal;
      m_variables->AddVariable(std::make_shared<Variable>(
          m_variables->GetSize() + 1, v.name, v.name, nullptr, scope, nullptr,
          Variable::RangeList{}, nullptr, DWARFExpressionList{}, false, false,
          false));
    }
  }
  const char *GetFunctionName() override { return m_name.AsCString(nullptr); }
  const char *GetDisplayFunctionName() override { return GetFunctionName(); }
  bool HasDebugInformation() override { return m_sc.line_entry.IsValid(); }
  llvm::Expected<ThreadPlanSP>
  GetThreadPlanForStepType(StepType type) override {
    if (type == eStepTypeNone || type == eStepTypeScripted)
      return llvm::createStringError("unsupported constexpr step");
    return ThreadPlanSP(std::make_shared<ConstexprPlan>(*GetThread(), type));
  }
  VariableList *GetVariableList(bool, bool, Status *) override {
    return m_variables.get();
  }
  VariableListSP GetInScopeVariableList(bool, bool, bool) override {
    return m_variables;
  }
  ValueObjectSP FindVariable(ConstString name) override {
    for (const auto &v : m_integers)
      if (v.name == name.GetStringRef())
        return MakeValue(v);
    return {};
  }
  ValueObjectSP GetValueObjectForFrameVariable(const VariableSP &var,
                                               DynamicValueType) override {
    // Use the stop-local ID. Different scopes can have the same spelling.
    auto index = var->GetID() - 1;
    return index < m_integers.size() ? MakeValue(m_integers[index]) : nullptr;
  }

private:
  ValueObjectSP MakeValue(const ConstexprFrame::Integer &v) {
    auto ts = CalculateTarget()->GetScratchTypeSystemForLanguage(
        eLanguageTypeC_plus_plus);
    if (!ts) {
      llvm::consumeError(ts.takeError());
      return {};
    }
    auto type = (*ts)->GetBasicTypeFromAST(v.type);
    Scalar value(v.value);
    return ValueObjectConstResult::Create(this, type, value, v.name);
  }

  ConstString m_name;
  std::vector<ConstexprFrame::Integer> m_integers;
  VariableListSP m_variables = std::make_shared<VariableList>();
};
} // namespace

void ThreadConstexpr::RefreshStateAfterStop() {
  m_reg_context_sp.reset();
  std::vector<StackFrameSP> frames;
  uint32_t i = 0;
  for (const auto &data : m_stop->frames) {
    // Caller frames have no independent running PC. Give them a disjoint
    // virtual address and identify stack depth relative to the root.
    StackFrameSP frame = std::make_shared<VMFrame>(
        shared_from_this(), i, data, i ? (1ULL << 61) + i : m_stop->pc,
        (1ULL << 32) - m_stop->frames.size() + i);
    frames.push_back(std::move(frame));
    ++i;
  }
  SetSyntheticStackFrames(frames);
}

RegisterContextSP ThreadConstexpr::GetRegisterContext() {
  if (!m_reg_context_sp)
    m_reg_context_sp = CreateRegisterContextForFrame(nullptr);
  return m_reg_context_sp;
}

RegisterContextSP
ThreadConstexpr::CreateRegisterContextForFrame(StackFrame *frame) {
  uint32_t i = frame ? frame->GetFrameIndex() : 0;
  return std::make_shared<VMRegisters>(*this, i,
                                       i ? (1ULL << 61) + i : m_stop->pc);
}

bool ThreadConstexpr::CalculateStopInfo() {
  if (m_stop->site != LLDB_INVALID_BREAK_ID)
    SetStopInfo(
        StopInfo::CreateStopReasonWithBreakpointSiteID(*this, m_stop->site));
  else {
    auto info = StopInfo::CreateStopReasonToTrace(*this);
    info->SetDescription(m_stop->description.c_str());
    SetStopInfo(info);
  }
  return true;
}

// The curses GUI calls Thread directly. The CLI and SB API ask the frame
// for its plan instead.
Status ThreadConstexpr::Step(StepType type) {
  ThreadPlanSP plan = std::make_shared<ConstexprPlan>(*this, type);
  plan->SetIsControllingPlan(true);
  plan->SetOkayToDiscard(false);
  if (Status error = QueueThreadPlan(plan, false); error.Fail())
    return error;
  return GetProcess()->Resume();
}
Status ThreadConstexpr::StepIn(bool source, LazyBool, LazyBool) {
  return Step(source ? eStepTypeInto : eStepTypeTrace);
}
Status ThreadConstexpr::StepOver(bool source, LazyBool) {
  return Step(source ? eStepTypeOver : eStepTypeTraceOver);
}
Status ThreadConstexpr::StepOut(uint32_t index) {
  if (index)
    return Status::FromErrorString("select frame zero to step out");
  return Step(eStepTypeOut);
}
