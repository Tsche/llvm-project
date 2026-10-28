//===--- DAP.h - Constexpr debug adapter protocol server --------*- C++ -*-===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DAP_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_DAP_H

namespace clang::constexpr_tools {

/// Runs one Debug Adapter Protocol session over stdin/stdout.
int runDAPServer();

} // namespace clang::constexpr_tools

#endif
