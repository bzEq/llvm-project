include "llvm/Option/OptParser.td"

multiclass Eq<string name, string help> {
  def NAME #_EQ : Joined<["--"], name #"=">, HelpText<help>;
  def : Separate<["--"], name>, Alias<!cast<Joined>(NAME #_EQ)>;
}

def help : Flag<["--"], "help">,
  HelpText<"Display available options">;
def : Flag<["-"], "h">, Alias<help>, HelpText<"Alias for --help">;

def version : Flag<["--"], "version">,
  HelpText<"Display the version of this program">;
def : Flag<["-"], "v">, Alias<version>, HelpText<"Alias for --version">;

defm func : Eq<"func",
  "Dump CFG only for the specified function symbol (may be specified multiple times)">,
  MetaVarName<"<name>">;

def output_EQ : Joined<["--"], "output=">,
  MetaVarName<"<file>">,
  HelpText<"Write output to <file> (default: '-' for stdout)">;
def : Separate<["--"], "output">, Alias<output_EQ>;
def : JoinedOrSeparate<["-"], "o">, Alias<output_EQ>,
  HelpText<"Alias for --output">;

def demangle : Flag<["--"], "demangle">,
  HelpText<"Demangle symbol names">;
def : Flag<["-"], "C">, Alias<demangle>, HelpText<"Alias for --demangle">;

defm section : Eq<"section",
  "Operate on the specified section(s) only">,
  MetaVarName<"<section>">;
def : JoinedOrSeparate<["-"], "j">, Alias<section_EQ>,
  HelpText<"Alias for --section">;

defm triple : Eq<"triple",
  "Target triple to disassemble for">,
  MetaVarName<"<triple>">;

defm mcpu : Eq<"mcpu",
  "Target a specific CPU type">,
  MetaVarName<"<cpu>">;

defm mattr : Eq<"mattr",
  "Target specific attributes (comma-separated)">,
  MetaVarName<"<a1,+a2,-a3,...>">;

def disassembler_options_EQ : Joined<["--"], "disassembler-options=">,
  MetaVarName<"<options>">,
  HelpText<"Pass target specific disassembler options (e.g., att, intel)">;
def : Separate<["--"], "disassembler-options">,
  Alias<disassembler_options_EQ>;
def : JoinedOrSeparate<["-"], "M">, Alias<disassembler_options_EQ>,
  HelpText<"Alias for --disassembler-options">;

def show_raw_insn : Flag<["--"], "show-raw-insn">,
  HelpText<"Include raw instruction bytes in basic block labels">;

def cfg_only : Flag<["--"], "cfg-only">,
  HelpText<"Print only basic block structure without instructions">;

def no_leading_addr : Flag<["--"], "no-leading-addr">,
  HelpText<"Do not print leading addresses for instructions">;

def print_imm_hex : Flag<["--"], "print-imm-hex">,
  HelpText<"Use hex format for immediate values (default)">;
def no_print_imm_hex : Flag<["--"], "no-print-imm-hex">,
  HelpText<"Do not use hex format for immediate values">;
