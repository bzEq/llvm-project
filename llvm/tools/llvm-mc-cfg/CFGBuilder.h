//===-- CFGBuilder.h - Binary control flow graph builder --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_TOOLS_LLVM_MC_CFG_CFGBUILDER_H
#define LLVM_TOOLS_LLVM_MC_CFG_CFGBUILDER_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/iterator.h"
#include "llvm/Object/ObjectFile.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace llvm {
class MCDisassembler;
class MCInstPrinter;
class MCInstrAnalysis;
class MCInstrInfo;
class MCSubtargetInfo;

namespace mc {
namespace cfg {

struct BasicBlock;

enum class EdgeKind {
  /// Unconditional branch or sequential fallthrough into a merge block.
  Unconditional,
  /// Taken edge of a conditional branch.
  CondTaken,
  /// Fallthrough edge of a conditional branch.
  CondFallthrough,
};

struct CFGEdge {
  const BasicBlock *Target = nullptr;
  EdgeKind Kind = EdgeKind::Unconditional;
};

struct DecodedInstruction {
  uint64_t Address = 0;
  uint64_t Size = 0;
  SmallVector<uint8_t, 8> Bytes;
  std::string Text;
  bool EndsBlock = false;
  bool CanFallthrough = true;
  bool IsConditionalBranch = false;
  std::optional<uint64_t> BranchTarget;
};

struct BasicBlock {
  unsigned ID = 0;
  uint64_t StartAddr = 0;
  SmallVector<DecodedInstruction, 8> Instructions;
  SmallVector<CFGEdge, 2> Successors;
  SmallVector<const BasicBlock *, 2> Predecessors;

  class SuccIterator
      : public iterator_adaptor_base<
            SuccIterator, SmallVectorImpl<CFGEdge>::const_iterator,
            std::random_access_iterator_tag, const BasicBlock *, ptrdiff_t,
            const BasicBlock *const *, const BasicBlock *> {
  public:
    using BaseT = iterator_adaptor_base<
        SuccIterator, SmallVectorImpl<CFGEdge>::const_iterator,
        std::random_access_iterator_tag, const BasicBlock *, ptrdiff_t,
        const BasicBlock *const *, const BasicBlock *>;
    SuccIterator() = default;
    explicit SuccIterator(SmallVectorImpl<CFGEdge>::const_iterator It)
        : BaseT(It) {}

    const BasicBlock *operator*() const { return I->Target; }
    EdgeKind getEdgeKind() const { return I->Kind; }
  };

  using const_pred_iterator =
      SmallVectorImpl<const BasicBlock *>::const_iterator;

  SuccIterator succ_begin() const { return SuccIterator(Successors.begin()); }
  SuccIterator succ_end() const { return SuccIterator(Successors.end()); }

  const_pred_iterator pred_begin() const { return Predecessors.begin(); }
  const_pred_iterator pred_end() const { return Predecessors.end(); }
};

struct FunctionCFG {
  std::string Name;
  uint64_t StartAddr = 0;
  uint64_t EndAddr = 0;
  SmallVector<std::unique_ptr<BasicBlock>, 16> Blocks;

  class BlockIterator
      : public iterator_adaptor_base<
            BlockIterator,
            SmallVectorImpl<std::unique_ptr<BasicBlock>>::const_iterator,
            std::random_access_iterator_tag, const BasicBlock *, ptrdiff_t,
            const BasicBlock *const *, const BasicBlock *> {
  public:
    using BaseT = iterator_adaptor_base<
        BlockIterator,
        SmallVectorImpl<std::unique_ptr<BasicBlock>>::const_iterator,
        std::random_access_iterator_tag, const BasicBlock *, ptrdiff_t,
        const BasicBlock *const *, const BasicBlock *>;
    BlockIterator() = default;
    explicit BlockIterator(
        SmallVectorImpl<std::unique_ptr<BasicBlock>>::const_iterator It)
        : BaseT(It) {}

    const BasicBlock *operator*() const { return I->get(); }
  };

  BlockIterator begin() const { return BlockIterator(Blocks.begin()); }
  BlockIterator end() const { return BlockIterator(Blocks.end()); }
  size_t size() const { return Blocks.size(); }
  bool empty() const { return Blocks.empty(); }
  const BasicBlock *getEntryBlock() const {
    return Blocks.empty() ? nullptr : Blocks.front().get();
  }
};

struct DisassemblerContext {
  const MCSubtargetInfo *STI = nullptr;
  const MCInstrInfo *MII = nullptr;
  MCDisassembler *DisAsm = nullptr;
  MCInstrAnalysis *MIA = nullptr;
  MCInstPrinter *IP = nullptr;
};

struct SymbolEntry {
  uint64_t Addr = 0;
  uint64_t Size = 0;
  std::string Name;
  bool IsFunc = false;
  bool IsData = false;
};

struct CFGBuildOptions {
  bool Demangle = false;
};

/// Resolves an address to a symbol name + displacement for instruction
/// annotations.
using SymbolResolverFn = std::function<std::string(
    uint64_t Addr, uint64_t FuncStart, uint64_t FuncEnd, StringRef FuncName)>;

/// Builds an intra-procedural control flow graph for a single function span
/// [FuncStart, FuncEnd) within a section.
FunctionCFG buildFunctionCFG(
    const object::ObjectFile &Obj, const object::SectionRef &Section,
    StringRef FuncName, uint64_t FuncStart, uint64_t FuncEnd,
    ArrayRef<uint8_t> SectionBytes, uint64_t SectionAddr,
    const DisassemblerContext &PrimaryCtx,
    const DisassemblerContext *SecondaryCtx, bool PrimaryIsThumb,
    ArrayRef<std::pair<uint64_t, char>> MappingSymbols,
    ArrayRef<object::RelocationRef> SectionRelocs,
    const SymbolResolverFn &ResolveSymbol, const CFGBuildOptions &Opts);

} // namespace cfg
} // namespace mc

template <> struct GraphTraits<const mc::cfg::BasicBlock *> {
  using NodeRef = const mc::cfg::BasicBlock *;
  using ChildIteratorType = mc::cfg::BasicBlock::SuccIterator;

  static NodeRef getEntryNode(const mc::cfg::BasicBlock *BB) { return BB; }
  static ChildIteratorType child_begin(NodeRef N) { return N->succ_begin(); }
  static ChildIteratorType child_end(NodeRef N) { return N->succ_end(); }
};

template <> struct GraphTraits<Inverse<const mc::cfg::BasicBlock *>> {
  using NodeRef = const mc::cfg::BasicBlock *;
  using ChildIteratorType = mc::cfg::BasicBlock::const_pred_iterator;

  static NodeRef getEntryNode(Inverse<const mc::cfg::BasicBlock *> G) {
    return G.Graph;
  }
  static ChildIteratorType child_begin(NodeRef N) { return N->pred_begin(); }
  static ChildIteratorType child_end(NodeRef N) { return N->pred_end(); }
};

template <>
struct GraphTraits<const mc::cfg::FunctionCFG *>
    : public GraphTraits<const mc::cfg::BasicBlock *> {
  static NodeRef getEntryNode(const mc::cfg::FunctionCFG *F) {
    return F->getEntryBlock();
  }

  using nodes_iterator = mc::cfg::FunctionCFG::BlockIterator;
  static nodes_iterator nodes_begin(const mc::cfg::FunctionCFG *F) {
    return F->begin();
  }
  static nodes_iterator nodes_end(const mc::cfg::FunctionCFG *F) {
    return F->end();
  }
  static size_t size(const mc::cfg::FunctionCFG *F) { return F->size(); }
};

} // namespace llvm

#endif // LLVM_TOOLS_LLVM_MC_CFG_CFGBUILDER_H
