# REQUIRES: aarch64-registered-target
# RUN: llvm-mc -filetype=obj -triple=aarch64-unknown-linux-gnu %s -o %t.o
# RUN: llvm-mc-cfg --func=foo %t.o | FileCheck %s

  .text
  .globl foo
  .type foo, @function
foo:
  adrp x8, ext_var
  cbz x0, .Ltail
  bl ext_call
  mov w0, #1
  ret
.Ltail:
  b ext_tail
.Lfoo_end:
  .size foo, .Lfoo_end - foo

# CHECK:      digraph "CFG for 'foo' function" {
# CHECK-NEXT:   label="CFG for 'foo' function";
# CHECK-NEXT:   node [fontname="monospace"];
# CHECK:        Node[[BB0:0x[0-9a-f]+]] [shape=record,label="{bb0:|0: adrp x8, {{.*}} \<ext_var\>\l4: cbz x0, 0x14 \<foo+0x14\>\l|{<s0>T|<s1>F}}"];
# CHECK-NEXT:   Node[[BB0]]:s0 -> Node[[BB2:0x[0-9a-f]+]];
# CHECK-NEXT:   Node[[BB0]]:s1 -> Node[[BB1:0x[0-9a-f]+]];
# CHECK-NEXT:   Node[[BB1]] [shape=record,label="{bb1:|8: bl {{.*}} \<ext_call\>\lc: mov w0, #0x1\l10: ret\l}"];
# CHECK-NEXT:   Node[[BB2]] [shape=record,label="{bb2:|14: b {{.*}} \<ext_tail\>\l}"];
# CHECK-NEXT: }
