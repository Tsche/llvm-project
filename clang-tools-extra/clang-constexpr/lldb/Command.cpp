//===--- Command.cpp - In-process LLDB constexpr commands ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "lldb/API/SBCommandInterpreter.h"
#include "lldb/API/SBCommandReturnObject.h"
#include "lldb/API/SBDebugger.h"
#include "clang/AST/APValue.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/Basic/SourceManager.h"
#include "clang/ConstexprTooling/DebugSession.h"
#include "clang/ConstexprTooling/Expression.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/JSON.h"
#include "llvm/Support/raw_ostream.h"
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>

using namespace clang;
using namespace clang::constexpr_tools;

namespace {
using Lines = std::set<unsigned>;
using Args = llvm::ArrayRef<llvm::StringRef>;

struct Reply {
  std::string Text;
  std::string Error;
};

static std::string singleLine(std::string Text) {
  for (char &C : Text)
    if (static_cast<unsigned char>(C) < 32 || C == 127)
      C = ' ';
  return Text;
}

static std::string sourceView(const ASTContext &AST,
                              interp::DebugSource Source) {
  std::string Text;
  llvm::raw_string_ostream OS(Text);
  const auto &SM = AST.getSourceManager();
  SourceLocation Loc = SM.getExpansionLoc(Source.getLoc());
  if (Loc.isValid()) {
    FileID File = SM.getFileID(Loc);
    unsigned Line = SM.getSpellingLineNumber(Loc);
    unsigned First = Line > 2 ? Line - 2 : 1;
    SourceLocation Start = SM.translateLineCol(File, First, 1);
    if (auto Buffer = SM.getBufferDataOrNone(File); Start.isValid() && Buffer) {
      auto Rest = Buffer->drop_front(SM.getFileOffset(Start));
      for (unsigned I = First; I <= Line + 2 && !Rest.empty(); ++I) {
        auto [Code, Tail] = Rest.split('\n');
        OS << (I == Line ? "-> " : "   ") << I << " | "
           << singleLine(Code.rtrim('\r').str()) << "\n";
        Rest = Tail;
      }
    }
  }
  std::string Expr = singleLine(printExpression(AST, sourceExpression(Source)));
  if (!Expr.empty())
    OS << "Expression: " << Expr << "\n";
  return Text.empty() ? "Source unavailable\n" : Text;
}

// LLDB returns to its command loop while the synchronous Clang callback is
// suspended. Only the compiler thread touches AST and interpreter storage.
// The condition variable is used once per user command, never per opcode.
class LiveSession final : public DebugSession {
  DebugLaunch Launch;
  std::mutex Mutex;
  std::condition_variable Changed;
  enum class State { Running, Paused, Inspect, Resume, Quit, Done };
  State Phase = State::Running;
  std::string Expression;
  Reply Response;
  std::string Backtrace;
  std::string Locals;
  enum class View { Source, IR, Both, Off };
  View Display = View::Source;
  bool ByOpcode = false;
  std::string Source;
  std::string Pending;
  std::deque<std::string> History;
  std::thread Compiler;
  static constexpr unsigned HistoryLimit = 16;

  // OnPoint precedes the stop. Only promote an instruction once the VM
  // counter advances, including when a call enters another frame.
  uint64_t PendingIndex = 0;
  void commitDispatched() {
    if (!Pending.empty() && PendingIndex < Debug->instructionCount()) {
      if (History.size() == HistoryLimit)
        History.pop_front();
      History.push_back(std::exchange(Pending, {}));
    }
  }

  void detached() override { commitDispatched(); }

  void attached(CompilerInstance &, interp::DebugState &Debugger) override {
    Debugger.WantsDisassembly = true;
    Debugger.PointContext = this;
    Debugger.OnPoint = [](void *Context, const interp::DebugPoint &P) {
      auto &Self = *static_cast<LiveSession *>(Context);
      Self.commitDispatched();
      Self.Pending.clear();
      Self.PendingIndex = P.Instruction;
      llvm::raw_string_ostream OS(Self.Pending);
      OS << "#" << P.Instruction << " eval " << P.EvaluationID << " ";
      if (P.Function)
        OS << P.Function->getQualifiedNameAsString() << " ";
      OS << singleLine(P.OperationText);
      auto Expr =
          singleLine(printExpression(*P.Context, sourceExpression(P.Source)));
      if (!Expr.empty())
        OS << " | " << Expr;
      OS << "\n";
    };
  }

  std::string history(unsigned Limit) const {
    if (History.empty())
      return "No instructions dispatched yet\n";
    std::string Text = "Dispatched bytecode:\n";
    for (size_t I = History.size() > Limit ? History.size() - Limit : 0;
         I < History.size(); ++I)
      Text += "   " + History[I];
    return Text;
  }

  std::string ir() const {
    return history(4) + (Pending.empty() ? "No pending bytecode at this stop\n"
                                         : "-> pending " + Pending);
  }

  std::string render() const {
    std::string Text = Backtrace.substr(0, Backtrace.find('\n') + 1);
    if (Display == View::Source || Display == View::Both)
      Text += Source;
    if (Display == View::IR || Display == View::Both)
      Text += ir();
    return Text;
  }

  bool cancelled() const override { return Phase == State::Quit; }

  interp::DebugAction stopped(const interp::DebugStop &Stop,
                              interp::DebugSource Presented, bool,
                              bool) override {
    commitDispatched();
    Source = sourceView(*AST, Presented);
    Backtrace.clear();
    Locals.clear();
    llvm::raw_string_ostream Stack(Backtrace);
    unsigned I = 0;
    for (const auto &Frame : frames(Stop)) {
      auto P = sourcePosition(*AST, Frame.Range.getBegin());
      Stack << "#" << I++ << " " << Frame.Name;
      if (!P.File.empty())
        Stack << " at " << P.File << ":" << P.Line;
      Stack << "\n";
    }
    auto Variables = variables(Stop, 0);
    for (const auto &V : Variables)
      if (!V.getName().empty() && V.isAlive())
        Locals +=
            V.getName().str() + " = " +
            (V.isInitialized() ? printVariable(*AST, V) : "<uninitialized>") +
            "\n";

    std::unique_lock<std::mutex> Lock(Mutex);
    Response.Text = render();
    for (;;) {
      Phase = State::Paused;
      Changed.notify_one();
      Changed.wait(Lock, [&] { return Phase != State::Paused; });
      if (Phase == State::Quit)
        return interp::DebugAction::AbortEvaluation;
      if (Phase == State::Resume) {
        if (Launch.StepByOpcode != ByOpcode)
          setStepByOpcode(Stop, ByOpcode);
        Phase = State::Running;
        return interp::DebugAction::ContinueEvaluation;
      }
      APValue Result;
      if (evaluateInFrame(Stop, 0, Expression, Result, Response.Text,
                          Response.Error))
        Response.Text += "\n";
      else if (Response.Error.empty())
        Response.Error = "expression could not be evaluated";
    }
  }

public:
  LiveSession(DebugLaunch Options, Lines Breaks) : Launch(std::move(Options)) {
    Control.Breakpoints[Launch.Program] = std::move(Breaks);
    Compiler = std::thread([this] {
      std::string Diagnostics;
      int Result = runDebug(Launch, Diagnostics);
      std::lock_guard<std::mutex> Lock(Mutex);
      if (Result)
        Response.Error =
            Diagnostics.empty() ? "constexpr compilation failed" : Diagnostics;
      else
        Response.Text = Diagnostics + "constexpr session ended\n";
      Phase = State::Done;
      Changed.notify_one();
    });
  }

  ~LiveSession() override {
    {
      std::lock_guard<std::mutex> Lock(Mutex);
      if (Phase == State::Paused) {
        Phase = State::Quit;
        Changed.notify_one();
      }
    }
    Compiler.join();
  }

  Reply command(llvm::StringRef Op, Args Arguments, Lines Breaks) {
    std::unique_lock<std::mutex> Lock(Mutex);
    if (Op != "launch") {
      if (Op == "history" && (Phase == State::Paused || Phase == State::Done))
        return {history(HistoryLimit), {}};
      if (Phase != State::Paused)
        return {{}, "use 'constexpr launch' first"};
      if (Op == "view") {
        if (Arguments.size() != 1)
          return {{}, "expected view source|ir|both|off"};
        if (Arguments.front() == "both")
          Display = View::Both;
        else if (Arguments.front() == "source")
          Display = View::Source;
        else if (Arguments.front() == "ir")
          Display = View::IR;
        else if (Arguments.front() == "off")
          Display = View::Off;
        else
          return {{}, "expected view source|ir|both|off"};
        return {render(), {}};
      }
      if (Op == "source")
        return {Source, {}};
      if (Op == "ir")
        return {ir(), {}};
      if (Op == "bt")
        return {Backtrace, {}};
      if (Op == "locals")
        return {Locals, {}};
      if (Op == "break") {
        Control.Breakpoints[Launch.Program] = std::move(Breaks);
        return {};
      }
      if (Op == "print") {
        Expression = llvm::join(Arguments, " ");
        Phase = State::Inspect;
      } else {
        ByOpcode = Op == "stepi" || Op == "nexti";
        if (Op == "next" || Op == "nexti")
          Control.Run = RunKind::Over;
        else if (Op == "step" || Op == "stepi")
          Control.Run = RunKind::Into;
        else if (Op == "out")
          Control.Run = RunKind::Out;
        else if (Op == "continue")
          Control.Run = RunKind::Continue;
        else
          return {{}, "see 'help constexpr' for commands"};
        Phase = State::Resume;
      }
      Changed.notify_one();
    }
    Changed.wait(
        Lock, [&] { return Phase == State::Paused || Phase == State::Done; });
    return std::exchange(Response, {});
  }
};

class Command final : public lldb::SBCommandPluginInterface {
  std::unique_ptr<LiveSession> Session;
  bool execute(Args A, lldb::SBCommandReturnObject &Result) {
    auto Fail = [&](const char *Message) {
      Result.SetError(Message);
      return false;
    };
    if (A.empty())
      return Fail("see 'help constexpr' for commands");
    auto Op = A.front();
    A = A.drop_front();
    if (Op == "quit") {
      Session.reset();
      return true;
    }
    Lines Breaks;
    while (!A.empty() &&
           (Op == "break" || (Op == "launch" && A.front() == "--break"))) {
      if (Op == "launch")
        A = A.drop_front();
      unsigned Line;
      if (A.empty() || A.front().getAsInteger(10, Line) || !Line)
        return Fail("expected a positive breakpoint line");
      Breaks.insert(Line);
      A = A.drop_front();
    }
    if (Op == "launch") {
      if (A.empty() || (A.size() > 1 && A[1] != "--"))
        return Fail("expected [--break LINE] FILE [-- CLANG_ARGS...]");
      DebugLaunch Launch;
      llvm::SmallString<256> Path;
      if (auto EC = llvm::sys::fs::real_path(A.front(), Path, true))
        return Fail(EC.message().c_str());
      Launch.Program = Path.str().str();
      if (auto EC = llvm::sys::fs::current_path(Path))
        return Fail(EC.message().c_str());
      Launch.WorkingDirectory = Path.str().str();
      if (A.size() == 1)
        Launch.Arguments.emplace_back("-std=c++20");
      else
        for (auto Arg : A.drop_front(2))
          Launch.Arguments.push_back(Arg.str());
      Session.reset();
      Session =
          std::make_unique<LiveSession>(std::move(Launch), std::move(Breaks));
    }
    if (!Session)
      return Fail("use 'constexpr launch' first");
    auto R = Session->command(Op, A, std::move(Breaks));
    if (!R.Error.empty())
      return Fail(R.Error.c_str());
    Result.Printf("%s", R.Text.c_str());
    return true;
  }

public:
  bool DoExecute(lldb::SBDebugger, char **Argv,
                 lldb::SBCommandReturnObject &Result) override {
    llvm::SmallVector<llvm::StringRef> Arguments;
    for (; Argv && *Argv; ++Argv)
      Arguments.emplace_back(*Argv);
    // Keep source names and compiler flags out of LLDB's command parser.
    if (Arguments.size() == 2 && Arguments[0] == "launch" &&
        Arguments[1] == "--from-editor") {
      const char *Input = std::getenv("CLANG_CONSTEXPR_LAUNCH");
      auto Data = llvm::json::parse(Input ? Input : "");
      if (!Data || !Data->getAsArray()) {
        if (!Data)
          llvm::consumeError(Data.takeError());
        Result.SetError("invalid CLANG_CONSTEXPR_LAUNCH");
        return false;
      }
      Arguments.pop_back();
      for (const auto &Item : *Data->getAsArray()) {
        auto Arg = Item.getAsString();
        if (!Arg || Arg->contains('\0')) {
          Result.SetError("invalid editor launch argument");
          return false;
        }
        Arguments.push_back(*Arg);
      }
      return execute(Arguments, Result);
    }
    return execute(Arguments, Result);
  }
};
} // namespace

namespace lldb {
LLVM_ATTRIBUTE_VISIBILITY_DEFAULT bool PluginInitialize(SBDebugger Debugger) {
  return Debugger.GetCommandInterpreter()
      .AddCommand(
          "constexpr", new Command(),
          "constexpr launch [--break LINE] FILE [-- CLANG_ARGS...]\n"
          "constexpr break [LINE ...] | step | next | out | continue | "
          "stepi | nexti\n"
          "constexpr view source|ir|both|off\n"
          "constexpr source | ir | history | bt | locals | print EXPR | quit")
      .IsValid();
}
} // namespace lldb
