//===--- Frontend.cpp - Observed constexpr compilation --------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "clang/ConstexprTooling/Frontend.h"
#include "clang/ConstexprTooling/Interpreter.h"
#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendAction.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/Support/VirtualFileSystem.h"

using namespace clang;
using namespace clang::constexpr_tools;
using namespace clang::tooling;

namespace {
class Consumer final : public ASTConsumer {
  Observer &Client;

public:
  explicit Consumer(Observer &Client) : Client(Client) {}
  ASTMutationListener *GetASTMutationListener() override {
    return Client.mutationListener();
  }
  void HandleTranslationUnit(ASTContext &) override { Client.finish(); }
};

class Action final : public ASTFrontendAction {
  CreateObserver Create;
  std::unique_ptr<Observer> Client;
  interp::Context *ByteCode = nullptr;

public:
  explicit Action(CreateObserver Create) : Create(Create) {}
  std::unique_ptr<ASTConsumer> CreateASTConsumer(CompilerInstance &CI,
                                                 llvm::StringRef) override {
    Client = Create(CI);
    ByteCode = &CI.getASTContext().getInterpContext();
    installDebugInterpreter(Client->debugger());
    Client->debugger().attach(*ByteCode);
    return std::make_unique<Consumer>(*Client);
  }
  void EndSourceFileAction() override {
    if (ByteCode)
      Client->debugger().detach(*ByteCode);
  }
};

class Factory final : public FrontendActionFactory {
  CreateObserver Create;

public:
  explicit Factory(CreateObserver Create) : Create(Create) {}
  std::unique_ptr<FrontendAction> create() override {
    return std::make_unique<Action>(Create);
  }
};
} // namespace

int clang::constexpr_tools::runObserved(const CompilationDatabase &Database,
                                        llvm::ArrayRef<std::string> Sources,
                                        CreateObserver Create,
                                        DiagnosticConsumer *Diagnostics) {
  // An embedded compiler must not change its host debugger's working directory.
  ClangTool Tool(Database, Sources, std::make_shared<PCHContainerOperations>(),
                 llvm::vfs::createPhysicalFileSystem());
  Tool.appendArgumentsAdjuster(
      getInsertArgumentAdjuster("-fexperimental-new-constant-interpreter",
                                ArgumentInsertPosition::BEGIN));
  if (Diagnostics) {
    Tool.setDiagnosticConsumer(Diagnostics);
    Tool.setPrintErrorMessage(false);
  }
  Factory Actions(Create);
  return Tool.run(&Actions);
}
