//===--- Coverage.h - Constant-evaluation source coverage ------*- C++ -*-===//

#ifndef LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_COV_COVERAGE_H
#define LLVM_CLANG_TOOLS_EXTRA_CONSTEXPR_COV_COVERAGE_H

#include "clang/Basic/SourceLocation.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Error.h"
#include <cstdint>
#include <map>
#include <string>

namespace llvm {
class raw_ostream;
}

namespace clang {
class SourceManager;

namespace constexpr_tools {

struct FileCoverage {
  std::string Path;
  std::map<unsigned, uint64_t> Lines;
};

class CoverageReport {
public:
  void count(SourceRange Range, const SourceManager &SM);

  const std::map<std::string, FileCoverage> &files() const { return Files; }
  llvm::Error printLCOV(llvm::raw_ostream &OS) const;
  llvm::Error printGCOV(llvm::raw_ostream &OS, llvm::StringRef Source) const;

private:
  std::map<std::string, FileCoverage> Files;
};

} // namespace constexpr_tools
} // namespace clang

#endif
