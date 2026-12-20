# REQUIRES: arm-registered-target
# RUN: llvm-mc -filetype=obj -triple=armv7-unknown-linux-gnueabi %s -o %t.o
# RUN: llvm-mc-cfg --func=foo %t.o | FileCheck %s

  .arch armv7-a
  .text
  .globl foo
  .type foo, %function
foo:
  cmp r0, #0
  beq .Lzero
  mov r0, #1
  bx lr
.Lzero:
  mov r0, #0
  bx lr
.Lpool:
  .word 0x12345678
.Lfoo_end:
  .size foo, .Lfoo_end - foo

# CHECK:      digraph "CFG for 'foo' function" {
# CHECK:        Node[[BB0:0x[0-9a-f]+]] [shape=record,label="{bb0:|0: cmp r0, #0\l4: beq 0x10 \<foo+0x10\>\l|{<s0>T|<s1>F}}"];
# CHECK-NEXT:   Node[[BB0]]:s0 -> Node[[BB2:0x[0-9a-f]+]];
# CHECK-NEXT:   Node[[BB0]]:s1 -> Node[[BB1:0x[0-9a-f]+]];
# CHECK-NEXT:   Node[[BB1]] [shape=record,label="{bb1:|8: mov r0, #1\lc: bx lr\l}"];
# CHECK-NEXT:   Node[[BB2]] [shape=record,label="{bb2:|10: mov r0, #0\l14: bx lr\l}"];
# CHECK-NEXT: }
