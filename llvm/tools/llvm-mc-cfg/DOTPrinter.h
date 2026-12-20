//===-- DOTPrinter.h - Graphviz DOT printer for binary CFGs -----*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_TOOLS_LLVM_MC_CFG_DOTPRINTER_H
#define LLVM_TOOLS_LLVM_MC_CFG_DOTPRINTER_H

#include "CFGBuilder.h"
#include "llvm/Support/DOTGraphTraits.h"
#include "llvm/Support/raw_ostream.h"

namespace llvm {
namespace mc {
namespace cfg {

struct DOTPrintOptions {
  bool LeadingAddr = true;
  bool ShowRawInsn = false;
  bool CFGOnly = false;
};

/// Wrapper pairing a FunctionCFG with DOT printing options for use with
/// llvm::WriteGraph and llvm::DOTGraphTraits.
struct DOTCFGInfo {
  const FunctionCFG *CFG = nullptr;
  DOTPrintOptions Opts;
};

/// Prints a single FunctionCFG as a Graphviz DOT digraph using
/// llvm::WriteGraph.
void printFunctionCFGAsDOT(const FunctionCFG &CFG, raw_ostream &OS,
                           const DOTPrintOptions &Opts);

} // namespace cfg
} // namespace mc

template <>
struct GraphTraits<const mc::cfg::DOTCFGInfo *>
    : public GraphTraits<const mc::cfg::BasicBlock *> {
  static NodeRef getEntryNode(const mc::cfg::DOTCFGInfo *Info) {
    return Info->CFG->getEntryBlock();
  }

  using nodes_iterator = mc::cfg::FunctionCFG::BlockIterator;
  static nodes_iterator nodes_begin(const mc::cfg::DOTCFGInfo *Info) {
    return Info->CFG->begin();
  }
  static nodes_iterator nodes_end(const mc::cfg::DOTCFGInfo *Info) {
    return Info->CFG->end();
  }
  static size_t size(const mc::cfg::DOTCFGInfo *Info) {
    return Info->CFG->size();
  }
};

template <>
struct DOTGraphTraits<const mc::cfg::DOTCFGInfo *>
    : public DefaultDOTGraphTraits {
  explicit DOTGraphTraits(bool IsSimple = false)
      : DefaultDOTGraphTraits(IsSimple) {}

  static std::string getGraphName(const mc::cfg::DOTCFGInfo *Info);
  static std::string getGraphProperties(const mc::cfg::DOTCFGInfo *Info);
  std::string getNodeLabel(const mc::cfg::BasicBlock *Node,
                           const mc::cfg::DOTCFGInfo *Info);
  static std::string getEdgeSourceLabel(const mc::cfg::BasicBlock *Node,
                                        mc::cfg::BasicBlock::SuccIterator I);
};

} // namespace llvm

#endif // LLVM_TOOLS_LLVM_MC_CFG_DOTPRINTER_H
