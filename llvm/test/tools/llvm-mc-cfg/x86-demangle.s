# REQUIRES: x86-registered-target
# RUN: llvm-mc -filetype=obj -triple=x86_64-unknown-linux-gnu %s -o %t.o
# RUN: llvm-mc-cfg --demangle --func="foo(int)" %t.o | FileCheck %s
# RUN: llvm-mc-cfg --func=_Z3fooi %t.o | FileCheck %s --check-prefix=MANGLED

  .text
  .globl _Z3fooi
  .type _Z3fooi, @function
_Z3fooi:
  movl %edi, %eax
  retq
.Lend:
  .size _Z3fooi, .Lend - _Z3fooi

# CHECK:      digraph "CFG for 'foo(int)' function" {
# CHECK-NEXT:   label="CFG for 'foo(int)' function";
# CHECK-NEXT:   node [fontname="monospace"];
# CHECK:        Node{{0x[0-9a-f]+}} [shape=record,label="{bb0:|0: movl %edi, %eax\l2: retq\l}"];
# CHECK-NEXT: }

# MANGLED: digraph "CFG for '_Z3fooi' function" {
