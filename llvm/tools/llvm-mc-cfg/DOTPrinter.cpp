//===-- DOTPrinter.cpp - Graphviz DOT printer for binary CFGs -------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "DOTPrinter.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/Format.h"
#include "llvm/Support/GraphWriter.h"

using namespace llvm;
using namespace llvm::mc::cfg;

std::string
DOTGraphTraits<const DOTCFGInfo *>::getGraphName(const DOTCFGInfo *Info) {
  return "CFG for '" + Info->CFG->Name + "' function";
}

std::string
DOTGraphTraits<const DOTCFGInfo *>::getGraphProperties(const DOTCFGInfo *) {
  return "\tnode [fontname=\"monospace\"];\n";
}

std::string
DOTGraphTraits<const DOTCFGInfo *>::getNodeLabel(const BasicBlock *Node,
                                                 const DOTCFGInfo *Info) {
  std::string Label;
  raw_string_ostream OS(Label);
  if (isSimple()) {
    OS << "bb" << Node->ID << " (0x" << Twine::utohexstr(Node->StartAddr)
       << ")";
    return Label;
  }

  OS << "bb" << Node->ID << ":\\|";
  for (const DecodedInstruction &Inst : Node->Instructions) {
    if (Info->Opts.LeadingAddr)
      OS << format("%" PRIx64 ": ", Inst.Address);
    if (Info->Opts.ShowRawInsn) {
      for (uint8_t B : Inst.Bytes)
        OS << format("%02x ", B);
    }
    OS << Inst.Text << "\\l";
  }
  return Label;
}

std::string DOTGraphTraits<const DOTCFGInfo *>::getEdgeSourceLabel(
    const BasicBlock *, BasicBlock::SuccIterator I) {
  switch (I.getEdgeKind()) {
  case EdgeKind::CondTaken:
    return "T";
  case EdgeKind::CondFallthrough:
    return "F";
  case EdgeKind::Unconditional:
    return "";
  }
  return "";
}

void llvm::mc::cfg::printFunctionCFGAsDOT(const FunctionCFG &CFG,
                                          raw_ostream &OS,
                                          const DOTPrintOptions &Opts) {
  const DOTCFGInfo Info{&CFG, Opts};
  llvm::WriteGraph(OS, &Info, Opts.CFGOnly);
}
