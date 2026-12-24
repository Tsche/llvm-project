//===-- ProcessConstexpr.cpp ----------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "ThreadConstexpr.h"
#include "lldb/Breakpoint/Breakpoint.h"
#include "lldb/Breakpoint/BreakpointList.h"
#include "lldb/Breakpoint/BreakpointLocation.h"
#include "lldb/Breakpoint/BreakpointResolverFileLine.h"
#include "lldb/Breakpoint/BreakpointSite.h"
#include "lldb/Breakpoint/StopCondition.h"
#include "lldb/Core/PluginManager.h"
#include "lldb/Host/HostInfo.h"
#include "lldb/Target/Process.h"
#include "lldb/Target/Target.h"
#include "lldb/Target/ThreadList.h"
#include "lldb/Utility/Args.h"
#include "clang/AST/APValue.h"
#include "clang/AST/Type.h"
#include "clang/ConstexprTooling/DebugSession.h"
#include "clang/ConstexprTooling/Expression.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include <atomic>
#include <condition_variable>
#include <thread>

using namespace lldb;
using namespace lldb_private;
using namespace clang::constexpr_tools;
namespace vm = clang::interp;

namespace {
static BasicType integerType(clang::QualType type) {
  auto *builtin = type.isNull() ? nullptr : type->getAs<clang::BuiltinType>();
  if (!builtin)
    return eBasicTypeInvalid;
  using B = clang::BuiltinType;
  switch (builtin->getKind()) {
  case B::Bool:
    return eBasicTypeBool;
  case B::Char_S:
  case B::Char_U:
    return eBasicTypeChar;
  case B::SChar:
    return eBasicTypeSignedChar;
  case B::UChar:
    return eBasicTypeUnsignedChar;
  case B::Short:
    return eBasicTypeShort;
  case B::UShort:
    return eBasicTypeUnsignedShort;
  case B::Int:
    return eBasicTypeInt;
  case B::UInt:
    return eBasicTypeUnsignedInt;
  case B::Long:
    return eBasicTypeLong;
  case B::ULong:
    return eBasicTypeUnsignedLong;
  case B::LongLong:
    return eBasicTypeLongLong;
  case B::ULongLong:
    return eBasicTypeUnsignedLongLong;
  default:
    return eBasicTypeInvalid;
  }
}

// Keep LLDB's file/line resolver identity for listing, deletion and the GUI.
// A logical site can be armed before Clang has emitted the function.
class VMLineResolver final : public BreakpointResolverFileLine {
public:
  VMLineResolver(const SourceLocationSpec &spec, addr_t address,
                 ProcessWP owner)
      : BreakpointResolverFileLine(nullptr, 0, false, spec), m_address(address),
        m_owner(owner) {}

  void ResolveBreakpoint(SearchFilter &filter) override {
    auto owner = m_owner.lock();
    auto bp = GetBreakpoint();
    if (owner && bp->GetTarget().GetProcessSP() == owner && owner->IsAlive())
      bp->AddLocation(Address(m_address));
    else
      BreakpointResolverFileLine::ResolveBreakpoint(filter);
  }

private:
  addr_t m_address;
  ProcessWP m_owner;
};

// Explicit selection only. This backend never attaches to an OS process and
// never participates in probing executables or core files.
class ProcessConstexpr final : public Process, private DebugSession {
public:
  static void Initialize() {
    PluginManager::RegisterPlugin("constexpr", "Clang constant evaluation",
                                  CreateInstance);
  }
  static void Terminate() { PluginManager::UnregisterPlugin(CreateInstance); }
  static ProcessSP CreateInstance(TargetSP target, ListenerSP listener,
                                  const FileSpec *, bool connect) {
    if (!target || !connect)
      return {};
    return std::make_shared<ProcessConstexpr>(target, listener);
  }
  ProcessConstexpr(TargetSP target, ListenerSP listener)
      : Process(target, listener) {}
  ~ProcessConstexpr() override {
    Shutdown();
    Finalize(true);
  }
  llvm::StringRef GetPluginName() override { return "constexpr"; }
  bool CanDebug(TargetSP, bool explicit_plugin) override {
    return explicit_plugin;
  }
  DynamicLoader *GetDynamicLoader() override { return nullptr; }
  SystemRuntime *GetSystemRuntime() override { return nullptr; }
  void DidAttach(ArchSpec &arch) override {
    arch = HostInfo::GetArchitecture();
  }
  bool GetProcessInfo(ProcessInstanceInfo &) override { return false; }
  Status DoConnectRemote(llvm::StringRef source) override;
  Status DoResume(RunDirection direction) override;
  Status DoHalt(bool &caused_stop) override {
    m_interrupt = true;
    caused_stop = true;
    return {};
  }
  Status DoDestroy() override {
    Shutdown();
    SetExitStatus(0, "constexpr session ended");
    return {};
  }
  Status DoDetach(bool) override {
    Shutdown();
    SetPrivateState(eStateDetached);
    return {};
  }
  size_t DoReadMemory(const ProcessAddress &, void *, size_t,
                      Status &error) override {
    error = Status::FromErrorString("constexpr addresses are virtual");
    return 0;
  }
  Status EnableBreakpointSite(BreakpointSite *site) override {
    site->SetType(BreakpointSite::eExternal);
    SetBreakpointSiteEnabled(*site);
    return {};
  }
  Status DisableBreakpointSite(BreakpointSite *site) override {
    SetBreakpointSiteEnabled(*site, false);
    return {};
  }
  bool DoUpdateThreadList(ThreadList &old_list, ThreadList &new_list) override {
    auto stop = std::atomic_load(&m_stop);
    if (!stop)
      return false;
    auto thread = std::static_pointer_cast<ThreadConstexpr>(
        old_list.FindThreadByID(1, false));
    if (!thread)
      thread = std::make_shared<ThreadConstexpr>(*this, stop);
    else
      thread->SetSnapshot(stop);
    new_list.AddThread(thread);
    return true;
  }
  void RefreshStateAfterStop() override {
    m_thread_list.RefreshStateAfterStop();
  }

private:
  using Location = std::pair<std::string, unsigned>;
  class LineOverride final : public Target::BreakpointResolverOverride {
  public:
    LineOverride(Target &target, std::weak_ptr<ProcessConstexpr> process)
        : BreakpointResolverOverride(target, "constexpr source lines",
                                     eResolverFileAndLine),
          m_process(process) {}
    Target::BreakpointResolverOverrideUP
    CopyIntoNewTarget(Target &target) override {
      return std::make_unique<LineOverride>(target, m_process);
    }
    llvm::Error HasErrors() override { return llvm::Error::success(); }
    BreakpointResolverSP
    CheckForOverride(Target &target, BreakpointResolverSP initial) override {
      auto process = m_process.lock();
      auto *line = llvm::dyn_cast<BreakpointResolverFileLine>(initial.get());
      if (!process || target.GetProcessSP() != process || !process->IsAlive() ||
          !line || line->GetOffset())
        return {};
      auto site = process->LookupLine(line->GetLocationSpec());
      if (!site) {
        llvm::consumeError(site.takeError());
        return {};
      }
      const auto &[file, number] = site->first;
      return std::make_shared<VMLineResolver>(
          SourceLocationSpec(FileSpec(file), number), site->second, process);
    }

  private:
    std::weak_ptr<ProcessConstexpr> m_process;
  };

  llvm::Expected<std::pair<Location, addr_t>>
  LookupLine(const SourceLocationSpec &spec);
  std::optional<lldb::user_id_t> m_override;
  std::mutex m_address_mutex;
  std::map<Location, addr_t> m_addresses;
  std::map<Location, break_id_t> m_sites;
  Status WillResume() override;
  void Shutdown();
  bool cancelled() const override { return m_cancel; }
  bool interruptRequested() const override { return m_interrupt; }
  vm::DebugAction stopped(const vm::DebugStop &, vm::DebugSource, bool,
                          bool) override;

  DebugLaunch m_launch;
  std::string m_start_error;
  std::shared_ptr<ConstexprStop> m_stop;
  std::atomic<bool> m_cancel{false}, m_interrupt{false};
  std::mutex m_mutex;
  std::condition_variable m_changed;
  bool m_paused = false;
  bool m_done = false;
  StepType m_step = eStepTypeNone;
  std::thread m_compiler;
};

Status ProcessConstexpr::DoConnectRemote(llvm::StringRef source) {
  if (GetTarget().GetExecutableModule() || m_compiler.joinable())
    return Status::FromErrorString(
        "use an empty target for constant evaluation");
  llvm::SmallString<256> path;
  if (auto ec = llvm::sys::fs::real_path(source, path, true))
    return Status::FromErrorString(ec.message().c_str());
  m_launch.Program = path.str().str();
  if (auto ec = llvm::sys::fs::current_path(path))
    return Status::FromErrorString(ec.message().c_str());
  m_launch.WorkingDirectory = path.str().str();
  Args args;
  GetTarget().GetRunArguments(args);
  for (auto *arg : args.GetArgumentArrayRef())
    m_launch.Arguments.emplace_back(arg);
  if (m_launch.Arguments.empty() && llvm::sys::path::extension(source) != ".c")
    m_launch.Arguments.emplace_back("-std=c++20");

  // Wait for entry before reporting a connected process. A translation unit
  // with no visible evaluations has no thread to present to LLDB.
  SetID((1ULL << 32) + GetUniqueID());
  std::unique_lock<std::mutex> lock(m_mutex);
  m_compiler = std::thread([this] {
    std::string diagnostics;
    int result = runDebug(m_launch, diagnostics);
    bool entered;
    {
      std::lock_guard<std::mutex> guard(m_mutex);
      m_done = true;
      entered = bool(std::atomic_load(&m_stop));
      if (!entered)
        m_start_error = diagnostics.empty()
                            ? "no debuggable constant evaluation"
                            : diagnostics;
    }
    m_changed.notify_all();
    if (entered && !m_cancel)
      SetExitStatus(result, diagnostics);
  });
  m_changed.wait(lock, [&] { return m_paused || m_done; });
  if (m_done) {
    SetID(LLDB_INVALID_PROCESS_ID);
    return Status::FromErrorString(m_start_error.c_str());
  }
  lock.unlock();
  m_override =
      GetTarget().AddBreakpointResolverOverride(std::make_unique<LineOverride>(
          GetTarget(),
          std::static_pointer_cast<ProcessConstexpr>(shared_from_this())));
  SetPrivateState(eStateStopped);
  return {};
}

void ProcessConstexpr::Shutdown() {
  if (m_override) {
    if (auto target = m_target_wp.lock())
      target->RemoveBreakpointResolverOverride(*m_override);
    m_override.reset();
  }
  {
    std::lock_guard<std::mutex> guard(m_mutex);
    m_cancel = true;
  }
  m_changed.notify_all();
  if (m_compiler.joinable())
    m_compiler.join();
}

// The VM has no text section. Use a distinct address space for logical
// breakpoint sites so LLDB never tries to step over a machine trap at the PC.
llvm::Expected<std::pair<ProcessConstexpr::Location, addr_t>>
ProcessConstexpr::LookupLine(const SourceLocationSpec &spec) {
  if (!spec.GetLine() || spec.GetColumn())
    return llvm::createStringError(
        "expected a constexpr source line without a column");
  std::string file = spec.GetFileSpec().GetPath();
  if (file == llvm::sys::path::filename(m_launch.Program))
    file = m_launch.Program;
  llvm::SmallString<256> path;
  if (auto ec = llvm::sys::fs::real_path(file, path, true))
    return llvm::errorCodeToError(ec);
  Location key{path.str().str(), *spec.GetLine()};
  std::lock_guard<std::mutex> guard(m_address_mutex);
  auto addr = m_addresses.try_emplace(key, (1ULL << 60) + m_addresses.size())
                  .first->second;
  return std::make_pair(std::move(key), addr);
}

Status ProcessConstexpr::WillResume() {
  // Resolve before Process flushes delayed sites and prepares thread plans.
  std::lock_guard<std::mutex> guard(m_mutex);
  if (!m_paused || m_done)
    return Status::FromErrorString("no suspended constexpr evaluation");
  Control.Breakpoints.clear();
  m_sites.clear();
  for (auto &bp : GetTarget().GetBreakpointList().Breakpoints()) {
    if (!bp->IsEnabled())
      continue;
    auto resolver = bp->GetResolver();
    auto *line =
        llvm::dyn_cast_or_null<BreakpointResolverFileLine>(resolver.get());
    if (!line || line->GetOffset() || bp->GetCondition() || bp->IsHardware())
      return Status::FromErrorString(
          "constexpr supports unconditional source line breakpoints only");
    auto site_info = LookupLine(line->GetLocationSpec());
    if (!site_info)
      return Status::FromError(site_info.takeError());
    const auto &[key, addr] = *site_info;
    auto loc = bp->AddLocation(Address(addr));
    if (!loc)
      return Status::FromErrorString(
          "could not create constexpr breakpoint location");
    if (loc->GetCondition())
      return Status::FromErrorString(
          "conditional constexpr breakpoints are unsupported");
    if (!loc->IsEnabled())
      continue;
    if (auto err = loc->ResolveBreakpointSite())
      return Status::FromError(std::move(err));
    if (auto site = loc->GetBreakpointSite()) {
      m_sites[key] = site->GetID();
      Control.Breakpoints[key.first].insert(key.second);
    }
  }
  return {};
}

Status ProcessConstexpr::DoResume(RunDirection direction) {
  if (direction != RunDirection::eRunForward)
    return Status::FromErrorString("constexpr only supports forward execution");
  auto thread = std::static_pointer_cast<ThreadConstexpr>(
      m_thread_list.FindThreadByID(1, false));
  if (!thread)
    return Status::FromErrorString("no constexpr thread");
  std::unique_lock<std::mutex> lock(m_mutex);
  if (!m_paused || m_done)
    return Status::FromErrorString("no suspended constexpr evaluation");
  m_step = std::exchange(thread->next_step, eStepTypeNone);
  SetPrivateState(eStateRunning);
  m_paused = false;
  lock.unlock();
  m_changed.notify_all();
  return {};
}

vm::DebugAction ProcessConstexpr::stopped(const vm::DebugStop &stop,
                                          vm::DebugSource presented,
                                          bool breakpoint, bool) {
  auto snapshot = std::make_shared<ConstexprStop>();
  snapshot->pc = Debug->instructionCount();
  if (breakpoint) {
    auto &pos = Control.MatchedBreakpoint;
    auto site = m_sites.find({pos.File, pos.Line});
    if (site != m_sites.end())
      snapshot->site = site->second;
  }
  snapshot->description =
      m_interrupt.exchange(false) ? "interrupted" : "constexpr";
  if (stop.Operation != vm::DebugPoint::NoOperation)
    snapshot->description += " " + vm::debugOperationName(stop.Operation).str();
  if (auto *expr = sourceExpression(presented))
    snapshot->description += " " + printExpression(*AST, expr);

  for (const auto &frame : frames(stop)) {
    auto pos = sourcePosition(*AST, frame.Range.getBegin());
    ConstexprFrame data{frame.Name, pos.File, pos.Line, {}, {}};
    if (!frame.IsEvaluation) {
      for (const auto &var : variables(stop, snapshot->frames.size())) {
        if (var.getName().empty() || !var.isAlive() || !var.isInitialized())
          continue;
        auto type = integerType(var.getType());
        clang::APValue value;
        if (type != eBasicTypeInvalid && var.getValue(value) && value.isInt())
          data.integers.push_back(
              {var.getName().str(), type, value.getInt(),
               var.getKind() == vm::DebugVariableKind::Argument});
      }
    }
    snapshot->frames.push_back(std::move(data));
  }
  if (snapshot->frames.empty()) {
    auto pos = sourcePosition(*AST, presented.getLoc());
    snapshot->frames.push_back(
        {"constant evaluation", pos.File, pos.Line, {}, {}});
  }
  // Keep the AST and code pointers on this thread. Reading a short window
  // from the pending PC also bounds the cost of stepping in large functions.
  struct Listing {
    const clang::ASTContext &ast;
    std::string &text;
  } listing{*AST, snapshot->frames.front().disassembly};
  stop.visitUpcomingBytecode(
      8, &listing,
      [](void *opaque, uint64_t offset, vm::DebugSource source,
         llvm::StringRef op, llvm::StringRef) {
        auto &out = *static_cast<Listing *>(opaque);
        std::string row = out.text.empty() ? "-> +" : "   +";
        row += std::to_string(offset) + "  " + op.str();
        if (auto *expr = sourceExpression(source))
          row += "  | " + printExpression(out.ast, expr);
        for (char &c : row)
          if (static_cast<unsigned char>(c) < 32 || c == 127)
            c = ' ';
        out.text += row + "\n";
      });
  for (auto &frame : snapshot->frames)
    if (frame.disassembly.empty())
      frame.disassembly = "No pending bytecode in this frame.\n";

  std::unique_lock<std::mutex> lock(m_mutex);
  if (m_cancel)
    return vm::DebugAction::AbortEvaluation;
  bool first = !std::atomic_load(&m_stop);
  std::atomic_store(&m_stop, std::move(snapshot));
  m_paused = true;
  lock.unlock();
  if (first)
    m_changed.notify_all();
  else
    SetPrivateState(eStateStopped);
  lock.lock();
  m_changed.wait(lock, [&] { return !m_paused || m_cancel; });
  if (m_cancel)
    return vm::DebugAction::AbortEvaluation;

  bool opcode = m_step == eStepTypeTrace || m_step == eStepTypeTraceOver;
  if (opcode != m_launch.StepByOpcode)
    setStepByOpcode(stop, opcode);
  switch (m_step) {
  case eStepTypeInto:
  case eStepTypeTrace:
    Control.Run = RunKind::Into;
    break;
  case eStepTypeOver:
  case eStepTypeTraceOver:
    Control.Run = RunKind::Over;
    break;
  case eStepTypeOut:
    Control.Run = RunKind::Out;
    break;
  default:
    Control.Run = RunKind::Continue;
    break;
  }
  return vm::DebugAction::ContinueEvaluation;
}
} // namespace

LLDB_PLUGIN_DEFINE(ProcessConstexpr)
