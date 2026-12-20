//===-- CFGBuilder.cpp - Binary control flow graph builder ----------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "CFGBuilder.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Demangle/Demangle.h"
#include "llvm/MC/MCDisassembler/MCDisassembler.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCInstPrinter.h"
#include "llvm/MC/MCInstrAnalysis.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/Object/ELFObjectFile.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>

using namespace llvm;
using namespace llvm::object;
using namespace llvm::mc::cfg;

namespace {

char getMappingSymbolKind(ArrayRef<std::pair<uint64_t, char>> MappingSymbols,
                          uint64_t Offset) {
  auto It = llvm::partition_point(
      MappingSymbols, [Offset](const std::pair<uint64_t, char> &Entry) {
        return Entry.first <= Offset;
      });
  if (It == MappingSymbols.begin())
    return '\0';
  return (It - 1)->second;
}

uint64_t
nextMappingSymbolOffset(ArrayRef<std::pair<uint64_t, char>> MappingSymbols,
                        uint64_t Offset, uint64_t EndOffset) {
  auto It = llvm::partition_point(
      MappingSymbols, [Offset](const std::pair<uint64_t, char> &Entry) {
        return Entry.first <= Offset;
      });
  if (It == MappingSymbols.end())
    return EndOffset;
  return std::min(It->first, EndOffset);
}

std::string normalizeInstText(StringRef Raw) {
  StringRef Trimmed = Raw.trim(" \t\r\n");
  std::string Out;
  Out.reserve(Trimmed.size());
  bool PrevWasSpace = false;
  for (char C : Trimmed) {
    if (C == '\t' || C == ' ') {
      if (!PrevWasSpace) {
        Out.push_back(' ');
        PrevWasSpace = true;
      }
    } else if (C != '\r' && C != '\n') {
      Out.push_back(C);
      PrevWasSpace = false;
    }
  }
  return Out;
}

struct RelocInfo {
  bool Found = false;
  bool IsExternal = false;
  std::optional<uint64_t> LocalTargetAddr;
  std::string SymbolName;
};

bool isMarkerRelocation(const ObjectFile &Obj, const RelocationRef &Rel) {
  if (!Obj.isELF())
    return false;
  if (Obj.getArch() == Triple::riscv32 || Obj.getArch() == Triple::riscv64) {
    uint64_t Type = Rel.getType();
    return Type == ELF::R_RISCV_RELAX || Type == ELF::R_RISCV_ALIGN;
  }
  return false;
}

RelocInfo inspectInstructionReloc(const ObjectFile &Obj,
                                  const SectionRef &Section, uint64_t FuncStart,
                                  uint64_t FuncEnd, uint64_t InstSecOffset,
                                  uint64_t InstSize, uint64_t RelAdjustment,
                                  ArrayRef<RelocationRef> SectionRelocs,
                                  size_t &RelCursor, bool Demangle) {
  RelocInfo Info;
  while (RelCursor < SectionRelocs.size()) {
    uint64_t RelOff = SectionRelocs[RelCursor].getOffset() - RelAdjustment;
    if (RelOff < InstSecOffset) {
      ++RelCursor;
      continue;
    }
    break;
  }

  for (size_t I = RelCursor; I < SectionRelocs.size(); ++I) {
    const RelocationRef &Rel = SectionRelocs[I];
    uint64_t RelOff = Rel.getOffset() - RelAdjustment;
    if (RelOff >= InstSecOffset + InstSize)
      break;
    if (isMarkerRelocation(Obj, Rel))
      continue;

    symbol_iterator SymIt = Rel.getSymbol();
    if (SymIt == Obj.symbol_end())
      continue;

    Info.Found = true;

    Expected<StringRef> NameOrErr = SymIt->getName();
    if (NameOrErr && !NameOrErr->empty()) {
      Info.SymbolName = Demangle ? demangle(*NameOrErr) : NameOrErr->str();
    } else if (!NameOrErr) {
      consumeError(NameOrErr.takeError());
    }

    Expected<uint32_t> FlagsOrErr = SymIt->getFlags();
    if (!FlagsOrErr) {
      consumeError(FlagsOrErr.takeError());
      Info.IsExternal = true;
      return Info;
    }
    if (*FlagsOrErr & SymbolRef::SF_Undefined) {
      Info.IsExternal = true;
      return Info;
    }

    Expected<section_iterator> SymSecOrErr = SymIt->getSection();
    if (!SymSecOrErr) {
      consumeError(SymSecOrErr.takeError());
      Info.IsExternal = true;
      return Info;
    }
    if (*SymSecOrErr == Obj.section_end() || **SymSecOrErr != Section) {
      Info.IsExternal = true;
      return Info;
    }

    bool IsSectionSym = false;
    if (Obj.isELF()) {
      Expected<uint8_t> TypeOrErr = ELFSymbolRef(*SymIt).getELFType();
      if (TypeOrErr)
        IsSectionSym = (*TypeOrErr == ELF::STT_SECTION);
      else
        consumeError(TypeOrErr.takeError());
    }

    Expected<uint64_t> SymAddrOrErr = SymIt->getAddress();
    if (!SymAddrOrErr) {
      consumeError(SymAddrOrErr.takeError());
      Info.IsExternal = true;
      return Info;
    }
    uint64_t SymAddr = *SymAddrOrErr;

    if (IsSectionSym) {
      Info.IsExternal = true;
      return Info;
    }

    if (SymAddr >= FuncStart && SymAddr < FuncEnd) {
      Info.LocalTargetAddr = SymAddr;
    } else {
      Info.IsExternal = true;
    }
    return Info;
  }

  return Info;
}

} // namespace

FunctionCFG llvm::mc::cfg::buildFunctionCFG(
    const ObjectFile &Obj, const SectionRef &Section, StringRef FuncName,
    uint64_t FuncStart, uint64_t FuncEnd, ArrayRef<uint8_t> SectionBytes,
    uint64_t SectionAddr, const DisassemblerContext &PrimaryCtx,
    const DisassemblerContext *SecondaryCtx, bool PrimaryIsThumb,
    ArrayRef<std::pair<uint64_t, char>> MappingSymbols,
    ArrayRef<RelocationRef> SectionRelocs,
    const SymbolResolverFn &ResolveSymbol, const CFGBuildOptions &Opts) {
  FunctionCFG CFG;
  CFG.Name = FuncName.str();
  CFG.StartAddr = FuncStart;
  CFG.EndAddr = FuncEnd;

  if (FuncStart >= FuncEnd)
    return CFG;

  const uint64_t StartOffset = FuncStart - SectionAddr;
  const uint64_t EndOffset =
      std::min<uint64_t>(FuncEnd - SectionAddr, SectionBytes.size());
  if (StartOffset >= EndOffset)
    return CFG;

  const bool IsRelocatable = Obj.isRelocatableObject();
  const uint64_t RelAdjustment = IsRelocatable ? 0 : SectionAddr;
  size_t RelCursor = 0;

  if (PrimaryCtx.MIA)
    PrimaryCtx.MIA->resetState();
  if (SecondaryCtx && SecondaryCtx->MIA)
    SecondaryCtx->MIA->resetState();

  SmallVector<DecodedInstruction, 32> Insts;
  const DisassemblerContext *Ctx = &PrimaryCtx;

  bool PendingDelaySlot = false;
  bool DelaySlotCanFallthrough = false;
  bool DelaySlotIsCondBr = false;
  std::optional<uint64_t> DelaySlotTarget;

  for (uint64_t Offset = StartOffset; Offset < EndOffset;) {
    if (!MappingSymbols.empty()) {
      char Kind = getMappingSymbolKind(MappingSymbols, Offset);
      if (Kind == 'd') {
        Offset = nextMappingSymbolOffset(MappingSymbols, Offset, EndOffset);
        if (Ctx->MIA)
          Ctx->MIA->resetState();
        PendingDelaySlot = false;
        continue;
      }
      if (SecondaryCtx) {
        if (Kind == 'a')
          Ctx = PrimaryIsThumb ? SecondaryCtx : &PrimaryCtx;
        else if (Kind == 't')
          Ctx = PrimaryIsThumb ? &PrimaryCtx : SecondaryCtx;
      }
    }

    const uint64_t Addr = SectionAddr + Offset;
    const uint64_t Remaining = EndOffset - Offset;
    ArrayRef<uint8_t> Slice = SectionBytes.slice(Offset, Remaining);

    MCInst Inst;
    uint64_t Size = 0;
    SmallString<64> CommentBuf;
    raw_svector_ostream CommentOS(CommentBuf);
    bool Disassembled =
        Ctx->DisAsm->getInstruction(Inst, Size, Slice, Addr, CommentOS);
    if (Size == 0)
      Size = std::min<uint64_t>(Remaining,
                                Ctx->DisAsm->suggestBytesToSkip(Slice, Addr));
    if (Size == 0)
      Size = 1;
    Size = std::min<uint64_t>(Size, Remaining);

    DecodedInstruction DI;
    DI.Address = Addr;
    DI.Size = Size;
    DI.Bytes.append(Slice.begin(), Slice.begin() + Size);

    RelocInfo Rel;
    if (IsRelocatable && !SectionRelocs.empty()) {
      Rel = inspectInstructionReloc(Obj, Section, FuncStart, FuncEnd, Offset,
                                    Size, RelAdjustment, SectionRelocs,
                                    RelCursor, Opts.Demangle);
    }

    if (Disassembled) {
      std::string RawText;
      raw_string_ostream TextOS(RawText);
      // On X86, PC-relative immediates are relative to the next instruction, so
      // MCInstPrinter::printInst expects Addr + Size.
      uint64_t PrintAddr =
          Addr + (Ctx->STI->getTargetTriple().isX86() ? Size : 0);
      Ctx->IP->printInst(&Inst, PrintAddr, "", *Ctx->STI, TextOS);
      DI.Text = normalizeInstText(RawText);

      if (Ctx->MIA) {
        const bool IsCall = Ctx->MIA->isCall(Inst);
        const bool IsBranch = Ctx->MIA->isBranch(Inst);
        const bool IsCondBr = Ctx->MIA->isConditionalBranch(Inst);
        const bool IsUncondBr = Ctx->MIA->isUnconditionalBranch(Inst);
        const bool IsIndirectBr = Ctx->MIA->isIndirectBranch(Inst);
        const bool IsReturn = Ctx->MIA->isReturn(Inst);
        const bool IsTerminator = Ctx->MIA->isTerminator(Inst);
        const bool IsBarrier = Ctx->MIA->isBarrier(Inst);

        uint64_t EvalTarget = 0;
        bool EvalKnown = Ctx->MIA->evaluateBranch(Inst, Addr, Size, EvalTarget);

        // Append target symbol annotation for branches and calls.
        if (Rel.Found && !Rel.SymbolName.empty()) {
          DI.Text += " <" + Rel.SymbolName + ">";
        } else if (EvalKnown && (IsBranch || IsCall)) {
          std::string SymAnnot =
              ResolveSymbol(EvalTarget, FuncStart, FuncEnd, FuncName);
          if (!SymAnnot.empty())
            DI.Text += " <" + SymAnnot + ">";
        }

        if (PendingDelaySlot) {
          DI.EndsBlock = true;
          DI.CanFallthrough = DelaySlotCanFallthrough;
          DI.IsConditionalBranch = DelaySlotIsCondBr;
          DI.BranchTarget = DelaySlotTarget;
          PendingDelaySlot = false;
        } else {
          bool EndsBlock = IsBranch || IsReturn || IsTerminator || IsBarrier;
          if (EndsBlock) {
            bool CanFallthrough =
                !(IsUncondBr || IsIndirectBr || IsReturn || IsBarrier);
            std::optional<uint64_t> Target;
            if (IsBranch && !IsReturn && !IsCall) {
              if (Rel.Found) {
                if (!Rel.IsExternal && Rel.LocalTargetAddr)
                  Target = *Rel.LocalTargetAddr;
              } else if (EvalKnown) {
                Target = EvalTarget;
              }
            }

            bool HasDelaySlot =
                Ctx->MII && Ctx->MII->get(Inst.getOpcode()).hasDelaySlot();
            if (HasDelaySlot && Offset + Size < EndOffset) {
              PendingDelaySlot = true;
              DelaySlotCanFallthrough = CanFallthrough;
              DelaySlotIsCondBr = IsCondBr;
              DelaySlotTarget = Target;
            } else {
              DI.EndsBlock = true;
              DI.CanFallthrough = CanFallthrough;
              DI.IsConditionalBranch = IsCondBr;
              DI.BranchTarget = Target;
            }
          }
        }

        if (Rel.Found)
          Ctx->MIA->resetState();
        else
          Ctx->MIA->updateState(Inst, Ctx->STI, Addr);
      }
    } else {
      DI.Text = "<unknown>";
      if (Ctx->MIA)
        Ctx->MIA->resetState();
      if (PendingDelaySlot) {
        DI.EndsBlock = true;
        DI.CanFallthrough = DelaySlotCanFallthrough;
        DI.IsConditionalBranch = DelaySlotIsCondBr;
        DI.BranchTarget = DelaySlotTarget;
        PendingDelaySlot = false;
      }
    }

    Insts.push_back(std::move(DI));
    Offset += Size;
  }

  if (Insts.empty())
    return CFG;

  // Map each decoded instruction address to its index in Insts.
  DenseMap<uint64_t, size_t> AddrToInstIdx;
  AddrToInstIdx.reserve(Insts.size());
  for (size_t I = 0; I < Insts.size(); ++I)
    AddrToInstIdx[Insts[I].Address] = I;

  // Identify basic block leaders:
  // 1. Entry instruction (index 0).
  // 2. Any intra-function branch target.
  // 3. Any instruction immediately following a block-ending instruction.
  SmallVector<bool, 64> IsLeader(Insts.size(), false);
  IsLeader[0] = true;
  for (size_t I = 0; I < Insts.size(); ++I) {
    if (Insts[I].BranchTarget) {
      auto It = AddrToInstIdx.find(*Insts[I].BranchTarget);
      if (It != AddrToInstIdx.end())
        IsLeader[It->second] = true;
    }
    if (Insts[I].EndsBlock && I + 1 < Insts.size())
      IsLeader[I + 1] = true;
  }

  // Partition instructions into basic blocks.
  SmallVector<unsigned, 64> InstIdxToBB(Insts.size(), 0);
  SmallVector<size_t, 32> BlockLastInstIdx;
  for (size_t I = 0; I < Insts.size(); ++I) {
    if (IsLeader[I]) {
      auto BB = std::make_unique<BasicBlock>();
      BB->ID = static_cast<unsigned>(CFG.Blocks.size());
      BB->StartAddr = Insts[I].Address;
      CFG.Blocks.push_back(std::move(BB));
      BlockLastInstIdx.push_back(I);
    }
    unsigned BBID = static_cast<unsigned>(CFG.Blocks.size() - 1);
    InstIdxToBB[I] = BBID;
    BlockLastInstIdx.back() = I;
    CFG.Blocks.back()->Instructions.push_back(std::move(Insts[I]));
  }

  // Populate CFG edges.
  for (size_t BI = 0; BI < CFG.Blocks.size(); ++BI) {
    BasicBlock &BB = *CFG.Blocks[BI];
    const DecodedInstruction &Last = BB.Instructions.back();
    const size_t LastIdx = BlockLastInstIdx[BI];

    auto AddEdge = [&](unsigned TargetBBID, EdgeKind Kind) {
      BasicBlock *TargetBB = CFG.Blocks[TargetBBID].get();
      for (const CFGEdge &E : BB.Successors) {
        if (E.Target == TargetBB && E.Kind == Kind)
          return;
      }
      BB.Successors.push_back({TargetBB, Kind});
      if (!llvm::is_contained(TargetBB->Predecessors, &BB))
        TargetBB->Predecessors.push_back(&BB);
    };

    if (Last.EndsBlock) {
      std::optional<unsigned> TakenBB;
      if (Last.BranchTarget) {
        auto It = AddrToInstIdx.find(*Last.BranchTarget);
        if (It != AddrToInstIdx.end())
          TakenBB = InstIdxToBB[It->second];
      }

      std::optional<unsigned> FallBB;
      if (Last.CanFallthrough && LastIdx + 1 < InstIdxToBB.size())
        FallBB = InstIdxToBB[LastIdx + 1];

      if (Last.IsConditionalBranch) {
        if (TakenBB && FallBB && *TakenBB == *FallBB) {
          AddEdge(*TakenBB, EdgeKind::Unconditional);
        } else {
          if (TakenBB)
            AddEdge(*TakenBB, EdgeKind::CondTaken);
          if (FallBB)
            AddEdge(*FallBB, EdgeKind::CondFallthrough);
        }
      } else {
        if (TakenBB)
          AddEdge(*TakenBB, EdgeKind::Unconditional);
        if (FallBB)
          AddEdge(*FallBB, EdgeKind::Unconditional);
      }
    } else if (LastIdx + 1 < InstIdxToBB.size()) {
      AddEdge(InstIdxToBB[LastIdx + 1], EdgeKind::Unconditional);
    }
  }

  return CFG;
}
