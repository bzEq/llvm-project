//===-- llvm-mc-cfg.cpp - Binary control flow graph dumping utility -------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// This program disassembles functions in an object file using LLVM's MC
// disassembler and MCInstrAnalysis, reconstructs intra-procedural control flow
// graphs, and prints them in Graphviz DOT format.
//
//===----------------------------------------------------------------------===//

#include "CFGBuilder.h"
#include "DOTPrinter.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/Twine.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/BinaryFormat/MachO.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/MC/MCAsmInfo.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCDisassembler/MCDisassembler.h"
#include "llvm/MC/MCInstPrinter.h"
#include "llvm/MC/MCInstrAnalysis.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCObjectFileInfo.h"
#include "llvm/MC/MCRegisterInfo.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/MCTargetOptions.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Object/Binary.h"
#include "llvm/Object/ELFObjectFile.h"
#include "llvm/Object/MachO.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Option/Arg.h"
#include "llvm/Option/ArgList.h"
#include "llvm/Option/Option.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/LibraryOptionsContext.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/ToolOutputFile.h"
#include "llvm/Support/WithColor.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/SubtargetFeature.h"
#include "llvm/TargetParser/Triple.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

using namespace llvm;
using namespace llvm::object;
using namespace llvm::opt;
using namespace llvm::mc::cfg;

namespace {

enum ID {
  OPT_INVALID = 0,
#define OPTION(...) LLVM_MAKE_OPT_ID(__VA_ARGS__),
#include "Opts.inc"
#undef OPTION
};

#define OPTTABLE_CODE
#include "Opts.inc"

class MCCFGOptTable : public opt::OptTable {
public:
  MCCFGOptTable() : OptTable(optionTables()) {
    setGroupedShortOptions(true);
    setDashDashParsing(true);
  }
};

static StringRef ToolName;
static cl::LibraryOptionsContext LibraryOptions;

[[noreturn]] static void reportError(const Twine &Msg) {
  WithColor::error(errs(), ToolName) << Msg << "\n";
  exit(1);
}

[[noreturn]] static void reportFileError(StringRef File, const Twine &Msg) {
  WithColor::error(errs(), ToolName) << "'" << File << "': " << Msg << "\n";
  exit(1);
}

[[noreturn]] static void reportFileError(Error E, StringRef File) {
  reportFileError(File, toString(std::move(E)));
}

static void reportWarning(StringRef File, const Twine &Msg) {
  WithColor::warning(errs(), ToolName) << "'" << File << "': " << Msg << "\n";
}

template <typename T> static T unwrapOrError(Expected<T> EO, StringRef File) {
  if (EO)
    return std::move(*EO);
  reportFileError(EO.takeError(), File);
}

struct TargetDisassembler {
  const Target *TheTarget = nullptr;
  Triple TheTriple;
  MCTargetOptions Options;
  std::unique_ptr<const MCRegisterInfo> MRI;
  std::unique_ptr<const MCAsmInfo> MAI;
  std::unique_ptr<const MCSubtargetInfo> STI;
  std::unique_ptr<const MCInstrInfo> MII;
  std::unique_ptr<MCContext> Ctx;
  std::unique_ptr<MCObjectFileInfo> MOFI;
  std::unique_ptr<MCDisassembler> DisAsm;
  std::unique_ptr<MCInstrAnalysis> MIA;
  std::unique_ptr<MCInstPrinter> IP;

  DisassemblerContext asContext() const {
    return {STI.get(), MII.get(), DisAsm.get(), MIA.get(), IP.get()};
  }
};

static std::unique_ptr<TargetDisassembler>
createTargetDisassembler(const Target *TheTarget, const ObjectFile &Obj,
                         const Triple &TheTriple, StringRef MCPU,
                         const SubtargetFeatures &Features, bool PrintImmHex,
                         ArrayRef<std::string> DisassemblerOptions) {
  auto TD = std::make_unique<TargetDisassembler>();
  TD->TheTarget = TheTarget;
  TD->TheTriple = TheTriple;
  TD->Options.LibraryOptions = &LibraryOptions;

  StringRef TripleStr = TheTriple.getTriple();
  StringRef FileName = Obj.getFileName();

  TD->MRI.reset(TheTarget->createMCRegInfo(TheTriple));
  if (!TD->MRI)
    reportFileError(FileName, "no register info for target " + TripleStr);

  TD->MAI.reset(TheTarget->createMCAsmInfo(*TD->MRI, TheTriple, TD->Options));
  if (!TD->MAI)
    reportFileError(FileName, "no assembly info for target " + TripleStr);

  TD->STI.reset(
      TheTarget->createMCSubtargetInfo(TheTriple, MCPU, Features.getString()));
  if (!TD->STI)
    reportFileError(FileName, "no subtarget info for target " + TripleStr);

  TD->MII.reset(TheTarget->createMCInstrInfo());
  if (!TD->MII)
    reportFileError(FileName, "no instruction info for target " + TripleStr);

  TD->Ctx =
      std::make_unique<MCContext>(TheTriple, *TD->MAI, *TD->MRI, *TD->STI);
  TD->MOFI.reset(TheTarget->createMCObjectFileInfo(*TD->Ctx, /*PIC=*/false));
  TD->Ctx->setObjectFileInfo(TD->MOFI.get());

  TD->DisAsm.reset(TheTarget->createMCDisassembler(*TD->STI, *TD->Ctx));
  if (!TD->DisAsm)
    reportFileError(FileName, "no disassembler for target " + TripleStr);

  if (const auto *ELFObj = dyn_cast<ELFObjectFileBase>(&Obj))
    TD->DisAsm->setABIVersion(ELFObj->getEIdentABIVersion());

  TD->MIA.reset(TheTarget->createMCInstrAnalysis(TD->MII.get()));

  int AsmPrinterVariant = TD->MAI->getAssemblerDialect();
  TD->IP.reset(TheTarget->createMCInstPrinter(TheTriple, AsmPrinterVariant,
                                              *TD->MAI, *TD->MII, *TD->MRI));
  if (!TD->IP)
    reportFileError(FileName, "no instruction printer for target " + TripleStr);
  TD->IP->setPrintImmHex(PrintImmHex);
  TD->IP->setPrintBranchImmAsAddress(true);
  TD->IP->setMCInstrAnalysis(TD->MIA.get());

  for (StringRef Opt : DisassemblerOptions) {
    if (!TD->IP->applyTargetSpecificCLOption(Opt))
      reportFileError(FileName, "unrecognized disassembler option: " + Opt);
  }

  return TD;
}

static bool isArmElf(const ObjectFile &Obj) {
  return Obj.isELF() &&
         (Obj.getArch() == Triple::arm || Obj.getArch() == Triple::armeb ||
          Obj.getArch() == Triple::thumb || Obj.getArch() == Triple::thumbeb);
}

static bool hasMappingSymbols(const ObjectFile &Obj) {
  return isArmElf(Obj) || Obj.getArch() == Triple::aarch64 ||
         Obj.getArch() == Triple::aarch64_be ||
         Obj.getArch() == Triple::aarch64_32;
}

static uint8_t getElfSymbolType(const ObjectFile &Obj, const SymbolRef &Sym) {
  assert(Obj.isELF());
  if (isa<ELFObjectFileBase>(&Obj)) {
    Expected<uint8_t> TypeOrErr = ELFSymbolRef(Sym).getELFType();
    if (TypeOrErr)
      return *TypeOrErr;
    consumeError(TypeOrErr.takeError());
  }
  return ELF::STT_NOTYPE;
}

static DenseMap<SectionRef, SmallVector<RelocationRef, 8>>
buildRelocMap(const ObjectFile &Obj) {
  DenseMap<SectionRef, SmallVector<RelocationRef, 8>> RelocMap;
  for (const SectionRef &Sec : Obj.sections()) {
    if (Obj.isELF() && (ELFSectionRef(Sec).getFlags() & ELF::SHF_ALLOC))
      continue;
    if (Sec.relocations().empty())
      continue;
    Expected<section_iterator> RelocatedOrErr = Sec.getRelocatedSection();
    if (!RelocatedOrErr) {
      consumeError(RelocatedOrErr.takeError());
      continue;
    }
    section_iterator Relocated = *RelocatedOrErr;
    if (Relocated == Obj.section_end())
      continue;
    auto &Vec = RelocMap[*Relocated];
    append_range(Vec, Sec.relocations());
    llvm::stable_sort(Vec, [](const RelocationRef &A, const RelocationRef &B) {
      return A.getOffset() < B.getOffset();
    });
  }
  return RelocMap;
}

struct OptionsConfig {
  std::string InputFile;
  std::string OutputFile = "-";
  std::vector<std::string> Funcs;
  std::vector<std::string> Sections;
  std::string TripleName;
  std::string MCPU;
  SmallVector<std::string, 4> MAttrs;
  SmallVector<std::string, 4> DisassemblerOptions;
  bool Demangle = false;
  bool LeadingAddr = true;
  bool ShowRawInsn = false;
  bool CFGOnly = false;
  bool PrintImmHex = true;
};

static int processObjectFile(const ObjectFile &Obj, const OptionsConfig &Cfg,
                             raw_ostream &OS) {
  StringRef FileName = Obj.getFileName();

  Triple TheTriple;
  if (Cfg.TripleName.empty()) {
    TheTriple = Obj.makeTriple();
  } else {
    TheTriple = Triple(Triple::normalize(Cfg.TripleName));
    auto Arch = Obj.getArch();
    if (Arch == Triple::arm || Arch == Triple::armeb)
      Obj.setARMSubArch(TheTriple);
  }
  std::string TargetErr;
  const Target *TheTarget = TargetRegistry::lookupTarget(TheTriple, TargetErr);
  if (!TheTarget)
    reportFileError(FileName, TargetErr);

  Expected<SubtargetFeatures> FeaturesOrErr = Obj.getFeatures();
  if (!FeaturesOrErr)
    reportFileError(FeaturesOrErr.takeError(), FileName);
  SubtargetFeatures Features = *FeaturesOrErr;

  if (!Cfg.MAttrs.empty()) {
    for (const std::string &Attr : Cfg.MAttrs)
      Features.AddFeature(Attr);
  } else if (Cfg.MCPU.empty() && TheTriple.isAArch64()) {
    Features.AddFeature("+all");
  }

  std::string CPU = Cfg.MCPU;
  if (CPU.empty())
    CPU = Obj.tryGetCPUName().value_or("").str();

  if (isArmElf(Obj)) {
    const auto *Elf32BE = dyn_cast<ELF32BEObjectFile>(&Obj);
    if (Elf32BE && (Elf32BE->isRelocatableObject() ||
                    !(Elf32BE->getPlatformFlags() & ELF::EF_ARM_BE8)))
      Features.AddFeature("+big-endian-instructions");
  }

  std::unique_ptr<TargetDisassembler> PrimaryTD =
      createTargetDisassembler(TheTarget, Obj, TheTriple, CPU, Features,
                               Cfg.PrintImmHex, Cfg.DisassemblerOptions);

  std::unique_ptr<TargetDisassembler> SecondaryTD;
  bool PrimaryIsThumb = false;
  if (isArmElf(Obj) && !PrimaryTD->STI->checkFeatures("+mclass")) {
    PrimaryIsThumb = PrimaryTD->STI->checkFeatures("+thumb-mode");
    SubtargetFeatures SecFeatures = Features;
    SecFeatures.AddFeature(PrimaryIsThumb ? "-thumb-mode" : "+thumb-mode");
    SecondaryTD =
        createTargetDisassembler(TheTarget, Obj, TheTriple, CPU, SecFeatures,
                                 Cfg.PrintImmHex, Cfg.DisassemblerOptions);
  }

  // Collect symbols and mapping symbols per section.
  DenseMap<SectionRef, SmallVector<SymbolEntry, 8>> SectionSymbols;
  DenseMap<SectionRef, SmallVector<std::pair<uint64_t, char>, 8>>
      SectionMappingSymbols;
  SmallVector<SymbolEntry, 8> AbsoluteSymbols;
  const auto *MachO = dyn_cast<MachOObjectFile>(&Obj);

  auto addSymbol = [&](const SymbolRef &Sym) {
    Expected<StringRef> NameOrErr = Sym.getName();
    if (!NameOrErr) {
      reportWarning(FileName, toString(NameOrErr.takeError()));
      return;
    }
    if (NameOrErr->empty())
      return;

    Expected<uint32_t> FlagsOrErr = Sym.getFlags();
    if (!FlagsOrErr) {
      consumeError(FlagsOrErr.takeError());
      return;
    }
    uint32_t Flags = *FlagsOrErr;
    if (Flags & SymbolRef::SF_Undefined)
      return;

    if (Obj.isELF() && (Flags & SymbolRef::SF_FormatSpecific)) {
      if (getElfSymbolType(Obj, Sym) != ELF::STT_SECTION &&
          hasMappingSymbols(Obj)) {
        Expected<section_iterator> SecOrErr = Sym.getSection();
        if (SecOrErr && *SecOrErr != Obj.section_end()) {
          uint64_t SecAddr = (*SecOrErr)->getAddress();
          Expected<uint64_t> AddrOrErr = Sym.getAddress();
          if (AddrOrErr) {
            StringRef Name = *NameOrErr;
            if (Name.consume_front("$") && !Name.empty() &&
                strchr("adtx", Name[0])) {
              SectionMappingSymbols[**SecOrErr].emplace_back(
                  *AddrOrErr - SecAddr, Name[0]);
            }
          } else {
            consumeError(AddrOrErr.takeError());
          }
        } else if (!SecOrErr) {
          consumeError(SecOrErr.takeError());
        }
      }
      return;
    }

    if (MachO) {
      if (NameOrErr->starts_with("__mh_") && NameOrErr->ends_with("_header"))
        return;
      DataRefImpl DRI = Sym.getRawDataRefImpl();
      uint8_t NType = MachO->is64Bit()
                          ? MachO->getSymbol64TableEntry(DRI).n_type
                          : MachO->getSymbolTableEntry(DRI).n_type;
      if (NType & MachO::N_STAB)
        return;
    }

    Expected<uint64_t> AddrOrErr = Sym.getAddress();
    if (!AddrOrErr) {
      consumeError(AddrOrErr.takeError());
      return;
    }

    SymbolEntry Entry;
    Entry.Addr = *AddrOrErr;
    Entry.Name = Cfg.Demangle ? demangle(*NameOrErr) : NameOrErr->str();
    if (Obj.isELF()) {
      uint8_t ElfType = getElfSymbolType(Obj, Sym);
      Entry.Size = ELFSymbolRef(Sym).getSize();
      Entry.IsFunc =
          (ElfType == ELF::STT_FUNC || ElfType == ELF::STT_GNU_IFUNC);
      Entry.IsData = (ElfType == ELF::STT_OBJECT || ElfType == ELF::STT_COMMON);
    } else {
      Expected<SymbolRef::Type> SymTypeOrErr = Sym.getType();
      if (SymTypeOrErr) {
        Entry.IsFunc = (*SymTypeOrErr == SymbolRef::ST_Function);
        Entry.IsData = (*SymTypeOrErr == SymbolRef::ST_Data);
      } else {
        consumeError(SymTypeOrErr.takeError());
      }
    }

    Expected<section_iterator> SecOrErr = Sym.getSection();
    if (!SecOrErr) {
      consumeError(SecOrErr.takeError());
      return;
    }
    if (*SecOrErr != Obj.section_end())
      SectionSymbols[**SecOrErr].push_back(std::move(Entry));
    else
      AbsoluteSymbols.push_back(std::move(Entry));
  };

  for (const SymbolRef &Sym : Obj.symbols())
    addSymbol(Sym);

  // Fall back to dynamic symbols for stripped ELF binaries.
  if (SectionSymbols.empty()) {
    if (const auto *ELFObj = dyn_cast<ELFObjectFileBase>(&Obj)) {
      for (const SymbolRef &Sym : ELFObj->getDynamicSymbolIterators())
        addSymbol(Sym);
    }
  }

  for (auto &[Sec, Syms] : SectionSymbols) {
    llvm::stable_sort(Syms, [](const SymbolEntry &A, const SymbolEntry &B) {
      if (A.Addr != B.Addr)
        return A.Addr < B.Addr;
      // Prefer explicit function symbols over non-function/data aliases.
      if (A.IsFunc != B.IsFunc)
        return A.IsFunc > B.IsFunc;
      return A.Size > B.Size;
    });
  }
  llvm::stable_sort(AbsoluteSymbols,
                    [](const SymbolEntry &A, const SymbolEntry &B) {
                      return A.Addr < B.Addr;
                    });
  for (auto &[Sec, MapSyms] : SectionMappingSymbols)
    llvm::sort(MapSyms);

  // Build sorted section list for non-relocatable target symbol resolution.
  SmallVector<std::pair<uint64_t, SectionRef>, 16> SectionAddresses;
  for (const SectionRef &Sec : Obj.sections())
    SectionAddresses.emplace_back(Sec.getAddress(), Sec);
  llvm::stable_sort(SectionAddresses, [](const auto &LHS, const auto &RHS) {
    if (LHS.first != RHS.first)
      return LHS.first < RHS.first;
    return LHS.second.getSize() < RHS.second.getSize();
  });

  DenseMap<SectionRef, SmallVector<RelocationRef, 8>> RelocMap;
  if (Obj.isRelocatableObject())
    RelocMap = buildRelocMap(Obj);

  StringSet<> SectionFilter;
  for (const std::string &S : Cfg.Sections)
    SectionFilter.insert(S);

  StringSet<> RequestedFuncs;
  for (const std::string &F : Cfg.Funcs)
    RequestedFuncs.insert(F);
  StringSet<> FoundFuncs;

  DOTPrintOptions DOTOpts;
  DOTOpts.LeadingAddr = Cfg.LeadingAddr;
  DOTOpts.ShowRawInsn = Cfg.ShowRawInsn;
  DOTOpts.CFGOnly = Cfg.CFGOnly;

  CFGBuildOptions BuildOpts;
  BuildOpts.Demangle = Cfg.Demangle;

  DisassemblerContext PrimaryCtx = PrimaryTD->asContext();
  std::optional<DisassemblerContext> SecondaryCtxStorage;
  if (SecondaryTD)
    SecondaryCtxStorage = SecondaryTD->asContext();
  const DisassemblerContext *SecondaryCtx =
      SecondaryCtxStorage ? &*SecondaryCtxStorage : nullptr;

  bool EmittedAny = false;

  for (const SectionRef &Sec : Obj.sections()) {
    StringRef SecName = unwrapOrError(Sec.getName(), FileName);
    if (!SectionFilter.empty()) {
      if (!SectionFilter.count(SecName))
        continue;
    } else if (!Sec.isText() || Sec.isVirtual()) {
      continue;
    }

    uint64_t SecAddr = Sec.getAddress();
    uint64_t SecSize = Sec.getSize();
    if (SecSize == 0 || Sec.isVirtual())
      continue;

    auto SymIt = SectionSymbols.find(Sec);
    if (SymIt == SectionSymbols.end() || SymIt->second.empty())
      continue;
    const SmallVectorImpl<SymbolEntry> &Syms = SymIt->second;

    ArrayRef<uint8_t> Bytes =
        arrayRefFromStringRef(unwrapOrError(Sec.getContents(), FileName));
    ArrayRef<std::pair<uint64_t, char>> MapSyms;
    if (auto MIt = SectionMappingSymbols.find(Sec);
        MIt != SectionMappingSymbols.end())
      MapSyms = MIt->second;

    ArrayRef<RelocationRef> SecRelocs;
    if (auto RIt = RelocMap.find(Sec); RIt != RelocMap.end())
      SecRelocs = RIt->second;

    SymbolResolverFn ResolveSymbol = [&](uint64_t Target, uint64_t FuncStart,
                                         uint64_t FuncEnd,
                                         StringRef FuncName) -> std::string {
      if (Target >= FuncStart && Target < FuncEnd) {
        uint64_t Disp = Target - FuncStart;
        if (Disp == 0)
          return FuncName.str();
        return (FuncName + "+0x" + Twine::utohexstr(Disp)).str();
      }

      auto LookupIn = [&](ArrayRef<SymbolEntry> List) -> const SymbolEntry * {
        auto It = llvm::partition_point(
            List, [Target](const SymbolEntry &E) { return E.Addr <= Target; });
        if (It == List.begin())
          return nullptr;
        --It;
        return &*It;
      };

      const SymbolEntry *Found = nullptr;
      if (!Obj.isRelocatableObject()) {
        auto It = llvm::partition_point(
            SectionAddresses,
            [Target](const std::pair<uint64_t, SectionRef> &P) {
              return P.first <= Target;
            });
        while (It != SectionAddresses.begin()) {
          --It;
          if (Target >= It->first &&
              Target < It->first + It->second.getSize()) {
            auto SIt = SectionSymbols.find(It->second);
            if (SIt != SectionSymbols.end())
              Found = LookupIn(SIt->second);
            if (Found)
              break;
          }
          if (It->first + It->second.getSize() < Target)
            break;
        }
      } else {
        Found = LookupIn(Syms);
      }
      if (!Found)
        Found = LookupIn(AbsoluteSymbols);
      if (!Found)
        return "";

      uint64_t Disp = Target - Found->Addr;
      if (Disp == 0)
        return Found->Name;
      return (Found->Name + "+0x" + Twine::utohexstr(Disp)).str();
    };

    const uint64_t SecEnd = SecAddr + SecSize;
    uint64_t CoveredUntil = SecAddr;

    for (size_t SI = 0, SE = Syms.size(); SI < SE;) {
      uint64_t Start = Syms[SI].Addr;
      size_t GroupBegin = SI;
      while (SI < SE && Syms[SI].Addr == Start)
        ++SI;

      if (Start < SecAddr || Start >= SecEnd)
        continue;

      // Determine which symbol(s) at this address to process.
      SmallVector<size_t, 2> SelectedIndices;
      if (!RequestedFuncs.empty()) {
        for (size_t K = GroupBegin; K < SI; ++K) {
          if (RequestedFuncs.count(Syms[K].Name))
            SelectedIndices.push_back(K);
        }
        if (SelectedIndices.empty())
          continue;
      } else {
        // When dumping all functions, skip symbols that fall inside a
        // previously emitted function with an explicit size (e.g. internal
        // local labels), and skip data symbols.
        if (Start < CoveredUntil)
          continue;
        size_t BestIdx = GroupBegin;
        bool HasNonData = false;
        for (size_t K = GroupBegin; K < SI; ++K) {
          if (!Syms[K].IsData) {
            BestIdx = K;
            HasNonData = true;
            break;
          }
        }
        if (!HasNonData)
          continue;
        SelectedIndices.push_back(BestIdx);
      }

      for (size_t SymIdx : SelectedIndices) {
        const SymbolEntry &Sym = Syms[SymIdx];
        uint64_t End = SecEnd;
        if (Sym.Size > 0) {
          End = std::min(SecEnd, Start + Sym.Size);
        } else if (SI < SE) {
          End = std::min(SecEnd, Syms[SI].Addr);
        }
        if (Start >= End)
          continue;

        FoundFuncs.insert(Sym.Name);
        if (Sym.Size > 0)
          CoveredUntil = std::max(CoveredUntil, End);

        FunctionCFG CFG =
            buildFunctionCFG(Obj, Sec, Sym.Name, Start, End, Bytes, SecAddr,
                             PrimaryCtx, SecondaryCtx, PrimaryIsThumb, MapSyms,
                             SecRelocs, ResolveSymbol, BuildOpts);

        if (EmittedAny)
          OS << "\n";
        printFunctionCFGAsDOT(CFG, OS, DOTOpts);
        EmittedAny = true;
      }
    }
  }

  if (!RequestedFuncs.empty()) {
    bool MissingAny = false;
    for (const std::string &F : Cfg.Funcs) {
      if (!FoundFuncs.count(F)) {
        WithColor::error(errs(), ToolName)
            << "cannot find function '" << F << "' in '" << FileName << "'\n";
        MissingAny = true;
      }
    }
    if (MissingAny)
      return 1;
  }

  return 0;
}

} // namespace

int main(int argc, char **argv) {
  InitLLVM X(argc, argv);
  ToolName = sys::path::filename(argv[0]);

  MCCFGOptTable Opts;
  BumpPtrAllocator Alloc;
  StringSaver Saver(Alloc);
  opt::InputArgList Args = Opts.parseArgs(
      argc, argv, OPT_UNKNOWN, Saver, [&](StringRef Msg) { reportError(Msg); });

  if (Args.hasArg(OPT_help)) {
    Opts.printHelp(outs(),
                   (ToolName + " [options] <input object file>").str().c_str(),
                   "LLVM binary control flow graph dumper");
    return 0;
  }

  InitializeAllTargetInfos();
  InitializeAllTargetMCs();
  InitializeAllDisassemblers();

  if (Args.hasArg(OPT_version)) {
    cl::PrintVersionMessage();
    outs() << "\n";
    TargetRegistry::printRegisteredTargetsForVersion(outs());
    return 0;
  }

  OptionsConfig Cfg;
  Cfg.Funcs = Args.getAllArgValues(OPT_func_EQ);
  Cfg.Sections = Args.getAllArgValues(OPT_section_EQ);
  Cfg.TripleName = Args.getLastArgValue(OPT_triple_EQ).str();
  Cfg.MCPU = Args.getLastArgValue(OPT_mcpu_EQ).str();
  for (StringRef Val : Args.getAllArgValues(OPT_mattr_EQ)) {
    SmallVector<StringRef, 4> Parts;
    SplitString(Val, Parts, ",");
    for (StringRef P : Parts)
      Cfg.MAttrs.push_back(P.str());
  }
  Cfg.OutputFile = Args.getLastArgValue(OPT_output_EQ, "-").str();
  Cfg.Demangle = Args.hasArg(OPT_demangle);
  Cfg.ShowRawInsn = Args.hasArg(OPT_show_raw_insn);
  Cfg.CFGOnly = Args.hasArg(OPT_cfg_only);
  Cfg.LeadingAddr = !Args.hasArg(OPT_no_leading_addr);
  Cfg.PrintImmHex = Args.hasFlag(OPT_print_imm_hex, OPT_no_print_imm_hex, true);

  // Forward -M att / -M intel to X86 library options just like llvm-objdump.
  const char *AsmSyntax = nullptr;
  for (StringRef Val : Args.getAllArgValues(OPT_disassembler_options_EQ)) {
    SmallVector<StringRef, 4> Parts;
    SplitString(Val, Parts, ",");
    for (StringRef P : Parts) {
      if (P == "att")
        AsmSyntax = "--x86-asm-syntax=att";
      else if (P == "intel")
        AsmSyntax = "--x86-asm-syntax=intel";
      else
        Cfg.DisassemblerOptions.push_back(P.str());
    }
  }
  if (AsmSyntax) {
    SmallVector<const char *, 2> LibArgs = {"llvm-mc-cfg", AsmSyntax};
    cl::parseCommandLineOptions(LibraryOptions, LibArgs);
  }

  std::vector<std::string> Inputs = Args.getAllArgValues(OPT_INPUT);
  if (Inputs.empty())
    reportError("no input file specified");
  if (Inputs.size() > 1)
    reportError("expected a single input file");
  Cfg.InputFile = Inputs[0];

  OwningBinary<Binary> OBin =
      unwrapOrError(createBinary(Cfg.InputFile), Cfg.InputFile);
  auto *Obj = dyn_cast<ObjectFile>(OBin.getBinary());
  if (!Obj)
    reportFileError(Cfg.InputFile,
                    "unsupported file type (expected object file)");

  std::error_code EC;
  auto Out =
      std::make_unique<ToolOutputFile>(Cfg.OutputFile, EC, sys::fs::OF_Text);
  if (EC)
    reportFileError(Cfg.OutputFile, EC.message());

  int RC = processObjectFile(*Obj, Cfg, Out->os());
  if (RC == 0)
    Out->keep();
  return RC;
}
