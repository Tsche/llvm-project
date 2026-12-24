//===--- LLVMReport.cpp - Bytecode source line coverage ------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "LLVMReport.h"
#include "clang/ConstexprTooling/Evaluation.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/Basic/FileManager.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/CompilerInstance.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/ObjectYAML/ELFYAML.h"
#include "llvm/ObjectYAML/yaml2obj.h"
#include "llvm/ProfileData/Coverage/CoverageMappingWriter.h"
#include "llvm/ProfileData/InstrProfWriter.h"
#include "llvm/Support/EndianStream.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/ToolOutputFile.h"

using namespace clang;
using namespace clang::constexpr_tools;
using namespace llvm::coverage;

class LLVMReport::Recorder final : public Observer {
  LLVMReport &Report;
  ASTContext &AST;
  SourceManager &SM;
  struct Entry {
    Function *Record = nullptr;
    FileID File;
  };
  llvm::DenseMap<const interp::Function *, Entry> Entries;
  llvm::DenseMap<FileID, std::string> Files;

  Entry index(const interp::Function &Code, const FunctionDecl &FD) {
    auto Loc = SM.getExpansionLoc(FD.getLocation());
    if (Loc.isInvalid() || SM.isInSystemHeader(Loc))
      return {};
    FileID ID = SM.getFileID(Loc);
    auto File = SM.getFileEntryRefForID(ID);
    if (!File)
      return {};
    auto [It, New] = Files.try_emplace(ID);
    if (New) {
      llvm::SmallString<256> Path(File->getName());
      SM.getFileManager().makeAbsolutePath(Path);
      It->second = Path.str().str();
      uint64_t Digest =
          llvm::IndexedInstrProf::ComputeHash(SM.getBufferData(ID));
      auto [D, First] = Report.Digests.try_emplace(It->second, Digest);
      if (!First && D->second != Digest)
        Report.Inconsistent = true;
    }
    std::string Name;
    llvm::raw_string_ostream OS(Name);
    OS << "constexpr/";
    FD.getNameForDiagnostic(OS, AST.getPrintingPolicy(), true);
    OS << "@" << It->second << ":" << SM.getFileOffset(Loc);
    Function &F = Report.Functions[Name];
    F.File = It->second;
    auto Mark = [&](SourceLocation L, bool Hit) {
      if (L.isInvalid() || SM.getFileID(L) != ID)
        return;
      unsigned Number = SM.getSpellingLineNumber(L);
      auto [LineIt, Inserted] = F.Lines.try_emplace(Number, Line{1, false});
      if (Inserted) {
        auto Start = SM.getFileOffset(L) - (SM.getSpellingColumnNumber(L) - 1);
        auto Text = SM.getBufferData(ID).drop_front(Start).split('\n').first;
        LineIt->second.EndColumn = Text.rtrim("\r").size() + 1;
      }
      LineIt->second.Hit |= Hit;
    };
    // A real entry establishes that the function ran. Enumerate the static
    // bytecode source map once, including instructions on untaken paths.
    Mark(Loc, true);
    interp::visitFunctionSources(Code, [&](interp::DebugSource Source) {
      Mark(SM.getExpansionLoc(Source.getLoc()), false);
    });
    return {&F, ID};
  }

  void hit(const interp::Function &Code, const FunctionDecl &FD,
           interp::DebugSource Source) {
    auto [It, New] = Entries.try_emplace(&Code);
    if (New)
      It->second = index(Code, FD);
    const auto &E = It->second;
    auto Loc = SM.getExpansionLoc(Source.getLoc());
    if (!E.Record || Loc.isInvalid() || SM.getFileID(Loc) != E.File)
      return;
    auto LineIt = E.Record->Lines.find(SM.getSpellingLineNumber(Loc));
    if (LineIt != E.Record->Lines.end())
      LineIt->second.Hit = true;
  }

public:
  Recorder(LLVMReport &Report, CompilerInstance &CI)
      : Report(Report), AST(CI.getASTContext()), SM(CI.getSourceManager()) {
    Debugger.FilterEvaluation = [](void *, interp::DebugEvaluationKind,
                                   interp::DebugEvaluationMode Mode,
                                   interp::DebugSource, bool, bool) {
      return EvaluationTracker::isExecutionMode(Mode) &&
             Mode != interp::DebugEvaluationMode::IgnoreSideEffects;
    };
    Debugger.LocationContext = this;
    Debugger.OnLocation = [](void *Opaque, const interp::Function &Code,
                             const FunctionDecl &FD,
                             interp::DebugSource Source) {
      static_cast<Recorder *>(Opaque)->hit(Code, FD, Source);
    };
  }
};

std::unique_ptr<Observer> LLVMReport::observe(CompilerInstance &CI) {
  return std::make_unique<Recorder>(*this, CI);
}

namespace {
// Use an ELF container with no executable code, symbols or relocations.
// The file is input to llvm-cov, independent of the evaluated target ABI.
llvm::Error writeObject(llvm::raw_ostream &OS, llvm::StringRef Map,
                        llvm::StringRef Records, llvm::StringRef Names) {
  using namespace llvm;
  ELFYAML::Object Obj{};
  Obj.Header.Class = ELF::ELFCLASS64;
  Obj.Header.Data = ELF::ELFDATA2LSB;
  Obj.Header.Machine = ELF::EM_X86_64;
  Obj.Header.Type = ELF::ET_REL;
  auto Add = [&](StringRef Name, StringRef Data) {
    auto S = std::make_unique<ELFYAML::RawContentSection>();
    S->Name = Name;
    S->Type = ELF::SHT_PROGBITS;
    S->AddressAlign = 8;
    S->Content = yaml::BinaryRef(arrayRefFromStringRef(Data));
    Obj.Chunks.push_back(std::move(S));
  };
  auto MapName = getInstrProfSectionName(IPSK_covmap, Triple::ELF);
  auto FuncName = getInstrProfSectionName(IPSK_covfun, Triple::ELF);
  auto NamesName = getInstrProfSectionName(IPSK_name, Triple::ELF);
  Add(MapName, Map);
  Add(FuncName, Records);
  Add(NamesName, Names);
  std::string Failure;
  if (!yaml::yaml2elf(
          Obj, OS, [&](const Twine &Msg) { Failure += Msg.str(); }, UINT64_MAX))
    return createStringError("cannot write mapping object: %s",
                             Failure.c_str());
  return Error::success();
}
} // namespace

llvm::Error LLVMReport::write(llvm::StringRef Prefix) const {
  using namespace llvm;
  if (Inconsistent)
    return createStringError("source changed between translation units");
  if (Functions.empty())
    return createStringError("no user bytecode functions observed");

  std::vector<std::string> Paths{""};
  std::map<std::string, unsigned> FileIDs;
  for (const auto &D : Digests) {
    FileIDs[D.first] = Paths.size();
    Paths.push_back(D.first);
  }
  std::string Filenames, Map, Records, Names;
  raw_string_ostream FileOS(Filenames), MapOS(Map), RecordOS(Records);
  CoverageFilenamesSectionWriter(Paths).write(FileOS, false);
  uint64_t FilesHash = IndexedInstrProf::ComputeHash(Filenames);

  // The reader expects a little-endian CovMapHeader followed by the filename
  // block. Version 4+ stores the per-function records in a separate section.
  support::endian::Writer Header(MapOS, endianness::little);
  Header.write<uint32_t>(0);
  Header.write<uint32_t>(Filenames.size());
  Header.write<uint32_t>(0);
  Header.write<uint32_t>(CovMapVersion::CurrentVersion);
  MapOS << Filenames;
  support::endian::Writer Writer(RecordOS, endianness::little);
  InstrProfWriter Profile;
  std::vector<std::string> FunctionNames;
  for (const auto &[Name, F] : Functions) {
    std::vector<CounterMappingRegion> Regions;
    std::vector<uint64_t> Counts;
    for (const auto &[Number, L] : F.Lines) {
      Regions.push_back(
          CounterMappingRegion::makeRegion(Counter::getCounter(Counts.size()),
                                           0, Number, 1, Number, L.EndColumn));
      Counts.push_back(L.Hit);
    }
    std::string Mapping;
    raw_string_ostream OS(Mapping);
    CoverageMappingWriter({FileIDs.at(F.File)}, {}, Regions).write(OS);
    uint64_t Hash = IndexedInstrProf::ComputeHash(Mapping) ^ Digests.at(F.File);
    FunctionNames.push_back(Name);
    Error Failure = Error::success();
    Profile.addRecord(NamedInstrProfRecord(Name, Hash, std::move(Counts)),
                      [&](Error E) {
                        Failure = joinErrors(std::move(Failure), std::move(E));
                      });
    if (Failure)
      return Failure;
    // CovMapFunctionRecordV3, packed, with each record aligned to 8 bytes.
    RecordOS.write_zeros(offsetToAlignment(Records.size(), Align(8)));
    Writer.write<uint64_t>(IndexedInstrProf::ComputeHash(Name));
    Writer.write<uint32_t>(Mapping.size());
    Writer.write<uint64_t>(Hash);
    Writer.write<uint64_t>(FilesHash);
    RecordOS << Mapping;
  }
  if (auto E = collectGlobalObjectNameStrings(FunctionNames, false, Names))
    return E;
  std::error_code EC;
  ToolOutputFile Object((Prefix + ".o").str(), EC, sys::fs::OF_None);
  if (EC)
    return errorCodeToError(EC);
  ToolOutputFile Data((Prefix + ".profdata").str(), EC, sys::fs::OF_None);
  if (EC)
    return errorCodeToError(EC);
  if (auto E = writeObject(Object.os(), Map, Records, Names))
    return E;
  if (auto E = Profile.write(Data.os()))
    return E;
  Object.os().close();
  Data.os().close();
  auto ObjectError = Object.os().error();
  auto DataError = Data.os().error();
  Object.os().clear_error();
  Data.os().clear_error();
  if (ObjectError || DataError)
    return errorCodeToError(ObjectError ? ObjectError : DataError);
  Object.keep();
  Data.keep();
  return Error::success();
}
