//===--- DAPTransport.h - DAP message framing -------------------*- C++ -*-===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DAPTRANSPORT_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DAPTRANSPORT_H

#include "llvm/Support/JSON.h"
#include <optional>

namespace clang::constexpr_tools {

class DAPTransport {
public:
  std::optional<llvm::json::Object> read();
  void response(const llvm::json::Object &Request, llvm::json::Value Body,
                bool Success = true, llvm::StringRef Message = {});
  void event(llvm::StringRef Name, llvm::json::Value Body = nullptr);

private:
  void send(llvm::json::Object Message);
  int Sequence = 1;
};

} // namespace clang::constexpr_tools

#endif
