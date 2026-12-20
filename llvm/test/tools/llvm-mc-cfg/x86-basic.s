# REQUIRES: x86-registered-target
# RUN: llvm-mc -filetype=obj -triple=x86_64-unknown-linux-gnu %s -o %t.o

# RUN: llvm-mc-cfg --func=diamond %t.o | FileCheck %s --check-prefix=DIAMOND
# RUN: llvm-mc-cfg --func=diamond --cfg-only %t.o | FileCheck %s --check-prefix=CFGONLY
# RUN: llvm-mc-cfg --func loop_and_call %t.o | FileCheck %s --check-prefix=LOOP
# RUN: llvm-mc-cfg --func=tail_call %t.o | FileCheck %s --check-prefix=TAIL
# RUN: llvm-mc-cfg --func=indirect_br %t.o | FileCheck %s --check-prefix=INDIRECT
# RUN: llvm-mc-cfg --func=diamond --no-leading-addr %t.o | FileCheck %s --check-prefix=NOADDR
# RUN: llvm-mc-cfg --func=diamond --show-raw-insn %t.o | FileCheck %s --check-prefix=RAW
# RUN: llvm-mc-cfg --func=diamond -M intel %t.o | FileCheck %s --check-prefix=INTEL
# RUN: llvm-mc-cfg --func=diamond -o %t.dot %t.o && FileCheck %s --check-prefix=DIAMOND < %t.dot
# RUN: llvm-mc-cfg %t.o | FileCheck %s --check-prefix=ALL
# RUN: not llvm-mc-cfg --func=nonexistent %t.o 2>&1 | FileCheck %s --check-prefix=NOTFOUND

  .text
  .globl diamond
  .type diamond, @function
diamond:
  testq %rdi, %rdi
  je .Lelse
  movl $1, %eax
  jmp .Lmerge
.Lelse:
  movl $2, %eax
.Lmerge:
  retq
.Ldiamond_end:
  .size diamond, .Ldiamond_end - diamond

  .globl loop_and_call
  .type loop_and_call, @function
loop_and_call:
  pushq %rbx
  movl %edi, %ebx
.Lloop:
  callq ext_fn
  decl %ebx
  jne .Lloop
  popq %rbx
  retq
.Lloop_end:
  .size loop_and_call, .Lloop_end - loop_and_call

  .globl tail_call
  .type tail_call, @function
tail_call:
  testq %rdi, %rdi
  je .Ltail_ret
  jmp ext_fn
.Ltail_ret:
  retq
.Ltail_end:
  .size tail_call, .Ltail_end - tail_call

  .globl indirect_br
  .type indirect_br, @function
indirect_br:
  jmpq *%rdi
  movl $42, %eax
  retq
.Lindirect_end:
  .size indirect_br, .Lindirect_end - indirect_br

# DIAMOND:      digraph "CFG for 'diamond' function" {
# DIAMOND-NEXT:   label="CFG for 'diamond' function";
# DIAMOND-NEXT:   node [fontname="monospace"];
# DIAMOND:        Node[[BB0:0x[0-9a-f]+]] [shape=record,label="{bb0:|0: testq %rdi, %rdi\l3: je 0xc \<diamond+0xc\>\l|{<s0>T|<s1>F}}"];
# DIAMOND-NEXT:   Node[[BB0]]:s0 -> Node[[BB2:0x[0-9a-f]+]];
# DIAMOND-NEXT:   Node[[BB0]]:s1 -> Node[[BB1:0x[0-9a-f]+]];
# DIAMOND-NEXT:   Node[[BB1]] [shape=record,label="{bb1:|5: movl $0x1, %eax\la: jmp 0x11 \<diamond+0x11\>\l}"];
# DIAMOND-NEXT:   Node[[BB1]] -> Node[[BB3:0x[0-9a-f]+]];
# DIAMOND-NEXT:   Node[[BB2]] [shape=record,label="{bb2:|c: movl $0x2, %eax\l}"];
# DIAMOND-NEXT:   Node[[BB2]] -> Node[[BB3]];
# DIAMOND-NEXT:   Node[[BB3]] [shape=record,label="{bb3:|11: retq\l}"];
# DIAMOND-NEXT: }

# CFGONLY:      digraph "CFG for 'diamond' function" {
# CFGONLY:        Node[[CBB0:0x[0-9a-f]+]] [shape=record,label="{bb0 (0x0)|{<s0>T|<s1>F}}"];
# CFGONLY-NEXT:   Node[[CBB0]]:s0 -> Node[[CBB2:0x[0-9a-f]+]];
# CFGONLY-NEXT:   Node[[CBB0]]:s1 -> Node[[CBB1:0x[0-9a-f]+]];
# CFGONLY-NEXT:   Node[[CBB1]] [shape=record,label="{bb1 (0x5)}"];
# CFGONLY-NEXT:   Node[[CBB1]] -> Node[[CBB3:0x[0-9a-f]+]];
# CFGONLY-NEXT:   Node[[CBB2]] [shape=record,label="{bb2 (0xc)}"];
# CFGONLY-NEXT:   Node[[CBB2]] -> Node[[CBB3]];
# CFGONLY-NEXT:   Node[[CBB3]] [shape=record,label="{bb3 (0x11)}"];
# CFGONLY-NEXT: }

# LOOP:      digraph "CFG for 'loop_and_call' function" {
# LOOP:        Node[[LBB0:0x[0-9a-f]+]] [shape=record,label="{bb0:|{{.*}}pushq %rbx\l{{.*}}movl %edi, %ebx\l}"];
# LOOP-NEXT:   Node[[LBB0]] -> Node[[LBB1:0x[0-9a-f]+]];
# LOOP-NEXT:   Node[[LBB1]] [shape=record,label="{bb1:|{{.*}}callq {{.*}} \<ext_fn\>\l{{.*}}decl %ebx\l{{.*}}jne {{.*}} \<loop_and_call+0x{{[0-9a-f]+}}\>\l|{<s0>T|<s1>F}}"];
# LOOP-NEXT:   Node[[LBB1]]:s0 -> Node[[LBB1]];
# LOOP-NEXT:   Node[[LBB1]]:s1 -> Node[[LBB2:0x[0-9a-f]+]];
# LOOP-NEXT:   Node[[LBB2]] [shape=record,label="{bb2:|{{.*}}popq %rbx\l{{.*}}retq\l}"];
# LOOP-NEXT: }

# TAIL:      digraph "CFG for 'tail_call' function" {
# TAIL:        Node[[TBB0:0x[0-9a-f]+]] [shape=record,label="{bb0:|{{.*}}testq %rdi, %rdi\l{{.*}}je {{.*}} \<tail_call+0x{{[0-9a-f]+}}\>\l|{<s0>T|<s1>F}}"];
# TAIL-NEXT:   Node[[TBB0]]:s0 -> Node[[TBB2:0x[0-9a-f]+]];
# TAIL-NEXT:   Node[[TBB0]]:s1 -> Node[[TBB1:0x[0-9a-f]+]];
# TAIL-NEXT:   Node[[TBB1]] [shape=record,label="{bb1:|{{.*}}jmp {{.*}} \<ext_fn\>\l}"];
# TAIL-NEXT:   Node[[TBB2]] [shape=record,label="{bb2:|{{.*}}retq\l}"];
# TAIL-NEXT: }

# INDIRECT:      digraph "CFG for 'indirect_br' function" {
# INDIRECT:        Node{{0x[0-9a-f]+}} [shape=record,label="{bb0:|{{.*}}jmpq *%rdi\l}"];
# INDIRECT-NEXT:   Node{{0x[0-9a-f]+}} [shape=record,label="{bb1:|{{.*}}movl $0x2a, %eax\l{{.*}}retq\l}"];
# INDIRECT-NEXT: }

# NOADDR: label="{bb0:|testq %rdi, %rdi\lje 0xc \<diamond+0xc\>\l|{<s0>T|<s1>F}}"

# RAW: label="{bb0:|0: 48 85 ff testq %rdi, %rdi\l{{.*}}"

# INTEL: label="{bb0:|0: test rdi, rdi\l{{.*}}"

# ALL: digraph "CFG for 'diamond' function" {
# ALL: digraph "CFG for 'loop_and_call' function" {
# ALL: digraph "CFG for 'tail_call' function" {
# ALL: digraph "CFG for 'indirect_br' function" {

# NOTFOUND: error: cannot find function 'nonexistent'
