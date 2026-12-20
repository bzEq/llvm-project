# REQUIRES: riscv-registered-target
# RUN: llvm-mc -filetype=obj -triple=riscv64-unknown-linux-gnu %s -o %t.o
# RUN: llvm-mc-cfg --func=foo %t.o | FileCheck %s --check-prefix=FOO
# RUN: llvm-mc-cfg --func=tail_fn %t.o | FileCheck %s --check-prefix=TAIL

  .text
  .globl foo
  .type foo, @function
foo:
  beq a0, zero, .Lzero
  call ext_fn
  li a0, 1
  j .Lexit
.Lzero:
  li a0, 0
.Lexit:
  ret
.Lfoo_end:
  .size foo, .Lfoo_end - foo

  .globl tail_fn
  .type tail_fn, @function
tail_fn:
  beq a0, zero, .Ltail_ret
  tail ext_tail
.Ltail_ret:
  ret
.Ltail_end:
  .size tail_fn, .Ltail_end - tail_fn

# FOO:      digraph "CFG for 'foo' function" {
# FOO:        Node[[BB0:0x[0-9a-f]+]] [shape=record,label="{bb0:|0: beqz a0, 0x14 \<foo+0x14\>\l|{<s0>T|<s1>F}}"];
# FOO-NEXT:   Node[[BB0]]:s0 -> Node[[BB2:0x[0-9a-f]+]];
# FOO-NEXT:   Node[[BB0]]:s1 -> Node[[BB1:0x[0-9a-f]+]];
# FOO-NEXT:   Node[[BB1]] [shape=record,label="{bb1:|4: auipc ra, 0x0 \<ext_fn\>\l8: jalr ra\lc: li a0, 0x1\l10: j 0x18 \<foo+0x18\>\l}"];
# FOO-NEXT:   Node[[BB1]] -> Node[[BB3:0x[0-9a-f]+]];
# FOO-NEXT:   Node[[BB2]] [shape=record,label="{bb2:|14: li a0, 0x0\l}"];
# FOO-NEXT:   Node[[BB2]] -> Node[[BB3]];
# FOO-NEXT:   Node[[BB3]] [shape=record,label="{bb3:|18: ret\l}"];
# FOO-NEXT: }

# TAIL:      digraph "CFG for 'tail_fn' function" {
# TAIL:        Node[[TBB0:0x[0-9a-f]+]] [shape=record,label="{bb0:|{{.*}}beqz a0, {{0x[0-9a-f]+}} \<tail_fn+0xc\>\l|{<s0>T|<s1>F}}"];
# TAIL-NEXT:   Node[[TBB0]]:s0 -> Node[[TBB2:0x[0-9a-f]+]];
# TAIL-NEXT:   Node[[TBB0]]:s1 -> Node[[TBB1:0x[0-9a-f]+]];
# TAIL-NEXT:   Node[[TBB1]] [shape=record,label="{bb1:|{{.*}}auipc t1, 0x0 \<ext_tail\>\l{{.*}}jr t1\l}"];
# TAIL-NEXT:   Node[[TBB2]] [shape=record,label="{bb2:|{{.*}}ret\l}"];
# TAIL-NEXT: }
