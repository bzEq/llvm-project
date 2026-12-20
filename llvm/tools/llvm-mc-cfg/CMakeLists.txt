set(LLVM_LINK_COMPONENTS
  AllTargetsDescs
  AllTargetsDisassemblers
  AllTargetsInfos
  BinaryFormat
  Demangle
  MC
  MCDisassembler
  Object
  Option
  Support
  TargetParser
  )

set(LLVM_TARGET_DEFINITIONS Opts.td)
llvm_tablegen(Opts.inc -gen-opt-parser-defs)
add_public_tablegen_target(MCCFGOptsTableGen)

add_llvm_tool(llvm-mc-cfg
  CFGBuilder.cpp
  DOTPrinter.cpp
  llvm-mc-cfg.cpp
  DEPENDS
  MCCFGOptsTableGen
  )
