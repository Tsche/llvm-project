//===--- DAPTransport.h - DAP message framing -------------------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DAPTRANSPORT_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DAPTRANSPORT_H

#include "llvm/Support/JSON.h"
#include <iosfwd>
#include <optional>

namespace clang::constexpr_tools {

class DAPTransport {
public:
  DAPTransport();
  DAPTransport(std::istream &Input, llvm::raw_ostream &Output)
      : Input(Input), Output(Output) {}
  std::optional<llvm::json::Object> read();
  void response(const llvm::json::Object &Request, llvm::json::Value Body,
                bool Success = true, llvm::StringRef Message = {});
  void event(llvm::StringRef Name, llvm::json::Value Body = nullptr);

private:
  void send(llvm::json::Object Message);
  std::istream &Input;
  llvm::raw_ostream &Output;
  int Sequence = 1;
};

} // namespace clang::constexpr_tools

#endif
