//===--- Coverage.cpp - Constant-evaluation source coverage --------------===//

#include "Coverage.h"
#include "clang/Basic/SourceManager.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"
#include <cctype>
#include <set>
#include <string>
#include <tuple>

using namespace clang::constexpr_tools;

namespace {
static std::set<unsigned> executableLines(llvm::StringRef Buffer) {
  std::set<unsigned> Result;
  bool InComment = false;
  unsigned Number = 0;
  while (!Buffer.empty()) {
    ++Number;
    llvm::StringRef Line;
    std::tie(Line, Buffer) = Buffer.split('\n');
    std::string Text = Line.str();
    if (InComment) {
      size_t End = Text.find("*/");
      if (End == std::string::npos)
        continue;
      Text.erase(0, End + 2);
      InComment = false;
    }
    for (;;) {
      size_t Block = Text.find("/*");
      size_t Slash = Text.find("//");
      if (Slash != std::string::npos &&
          (Block == std::string::npos || Slash < Block)) {
        Text.erase(Slash);
        break;
      }
      if (Block == std::string::npos)
        break;
      size_t End = Text.find("*/", Block + 2);
      if (End == std::string::npos) {
        Text.erase(Block);
        InComment = true;
        break;
      }
      Text.erase(Block, End + 2 - Block);
    }
    llvm::StringRef Trimmed = llvm::StringRef(Text).trim();
    if (!Trimmed.empty() && Trimmed != "{" && Trimmed != "}" &&
        Trimmed != "};" && !Trimmed.starts_with("#"))
      Result.insert(Number);
  }
  return Result;
}
} // namespace

void CoverageReport::count(SourceRange Range, const SourceManager &SM) {
  if (!Range.isValid())
    return;
  Range = SM.getExpansionRange(Range).getAsRange();
  PresumedLoc Begin = SM.getPresumedLoc(Range.getBegin());
  PresumedLoc End = SM.getPresumedLoc(Range.getEnd());
  if (!Begin.isValid() || !End.isValid() || End.getLine() < Begin.getLine())
    return;
  FileCoverage &File = Files[Begin.getFilename()];
  File.Path = Begin.getFilename();
  for (unsigned Line = Begin.getLine(); Line <= End.getLine(); ++Line)
    ++File.Lines[Line];
}

llvm::Error CoverageReport::printLCOV(llvm::raw_ostream &OS) const {
  for (const auto &[Path, File] : Files) {
    std::set<unsigned> Lines;
    auto Buffer = llvm::MemoryBuffer::getFile(Path);
    if (Buffer)
      Lines = executableLines((*Buffer)->getBuffer());
    for (const auto &[Line, Count] : File.Lines)
      Lines.insert(Line);
    OS << "TN:constant-evaluation\nSF:" << Path << '\n';
    unsigned Hit = 0;
    for (unsigned Line : Lines) {
      auto Found = File.Lines.find(Line);
      uint64_t Count = Found == File.Lines.end() ? 0 : Found->second;
      OS << "DA:" << Line << ',' << Count << '\n';
      Hit += Count != 0;
    }
    OS << "LF:" << Lines.size() << "\nLH:" << Hit << "\nend_of_record\n";
  }
  return llvm::Error::success();
}

llvm::Error CoverageReport::printGCOV(llvm::raw_ostream &OS,
                                      llvm::StringRef Source) const {
  auto File = Files.find(Source.str());
  if (File == Files.end())
    return llvm::createStringError(llvm::inconvertibleErrorCode(),
                                   "source is absent from coverage data: %s",
                                   Source.str().c_str());
  auto Buffer = llvm::MemoryBuffer::getFile(Source);
  if (!Buffer)
    return llvm::errorCodeToError(Buffer.getError());
  std::set<unsigned> Executable = executableLines((*Buffer)->getBuffer());
  OS << "        -:    0:Source:" << Source << '\n'
     << "        -:    0:Graph:" << llvm::sys::path::filename(Source)
     << ".trace\n        -:    0:Data:-\n";
  llvm::StringRef Text = (*Buffer)->getBuffer();
  unsigned Line = 0;
  while (!Text.empty()) {
    llvm::StringRef Contents;
    std::tie(Contents, Text) = Text.split('\n');
    ++Line;
    auto Hit = File->second.Lines.find(Line);
    if (Hit != File->second.Lines.end())
      OS << llvm::formatv("{0,9}: {1,4}:{2}\n", Hit->second, Line, Contents);
    else if (Executable.count(Line))
      OS << llvm::formatv("    #####: {0,4}:{1}\n", Line, Contents);
    else
      OS << llvm::formatv("        -: {0,4}:{1}\n", Line, Contents);
  }
  return llvm::Error::success();
}
