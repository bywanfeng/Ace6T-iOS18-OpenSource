// SPDX-License-Identifier: BSD-2-Clause-Patent
// One direct Image. No synthetic tree or nested entry is supplied to SEC.
.section .entry,"ax"
.global _start
_start:
  b begin
  nop
  .quad 0
  .quad KERNEL_RESERVE + 0x8800000
  .quad KERNEL_FLAGS
  .quad 0,0,0
  .ascii "ARM\x64"
  .long 0
  b resume
begin:
  adr x20,_start
  mov x5,#0xa8000000
  cmp x20,x5
  b.ne stock_jump
  // Reject an aliased tree before touching the state area or C stack.
  mov x5,#0xb0800000
  cmp x0,x5
  b.lo stock_jump
  mov x19,x0
  mov x21,#0xa8400000
  orr x22,x1,x2
  orr x22,x22,x3
  mrs x23,CurrentEL
  cmp x23,#4
  b.ne stock_jump
  mrs x24,daif
  mrs x25,sctlr_el1
  tbnz x25,#0,stock_jump
  tbnz x25,#2,stock_jump
  tbnz x25,#25,stock_jump
  msr daifset,#15
  mrs x26,id_aa64mmfr0_el1
  mrs x27,cntfrq_el0
  mrs x28,mpidr_el1
  mov x5,#0xa8100000
  stp x0,x1,[x5]
  stp x2,x3,[x5,#16]
  stp x25,x24,[x5,#32]
  mov x7,sp
  mrs x8,vbar_el1
  stp x7,x8,[x5,#48]
  mrs x7,tcr_el1
  mrs x8,ttbr0_el1
  stp x7,x8,[x5,#64]
  mrs x7,mair_el1
  mrs x8,cpacr_el1
  stp x7,x8,[x5,#80]
  mrs x7,tpidr_el0
  stp x7,x26,[x5,#96]
  mrs x8,ttbr1_el1
  stp x27,x8,[x5,#112]
  mrs x8,spsel
  cmp x8,#1
  b.ne stock_jump
  mrs x8,sp_el0
  str x8,[x5,#480]
  mrs x7,tpidr_el1
  mrs x8,tpidrro_el0
  add x6,x5,#512
  stp x7,x8,[x6]
  mrs x7,elr_el1
  mrs x8,spsr_el1
  stp x7,x8,[x6,#16]
  mrs x7,esr_el1
  mrs x8,far_el1
  stp x7,x8,[x6,#32]
  mov sp,x5
  bl prepare
  cbz x0,decline
  cmp x0,x19
  b.ne decline
  // Preserve x19..x28 across the copy exactly as captured.
  mov x1,x21
  mov x5,#0xa7100000
  mov x4,x5
  mov x6,#0x300000
1:
  ldp x2,x3,[x1],#16
  stp x2,x3,[x4],#16
  subs x6,x6,#16
  b.ne 1b
  dsb sy
  mrs x10,ctr_el0
  ubfx x10,x10,#16,#4
  mov x11,#4
  lsl x10,x11,x10
  mov x4,x5
  mov x6,#0xa7400000
2:
  dc cvac,x4
  add x4,x4,x10
  cmp x4,x6
  b.lo 2b
  dsb sy
  ic iallu
  dsb sy
  isb
  br x5
resume:
  mov x5,#0xa8100000
  ldp x7,x8,[x5,#64]
  msr tcr_el1,x7
  msr ttbr0_el1,x8
  ldp x7,x8,[x5,#80]
  msr mair_el1,x7
  msr cpacr_el1,x8
  ldr x7,[x5,#96]
  msr tpidr_el0,x7
  add x6,x5,#512
  ldp x7,x8,[x6]
  msr tpidr_el1,x7
  msr tpidrro_el0,x8
  ldp x7,x8,[x6,#16]
  msr elr_el1,x7
  msr spsr_el1,x8
  ldp x7,x8,[x6,#32]
  msr esr_el1,x7
  msr far_el1,x8
  ldr x7,[x5,#120]
  msr ttbr1_el1,x7
  ldr x8,[x5,#56]
  msr vbar_el1,x8
  ldr x4,[x5,#32]
  msr sctlr_el1,x4
  dsb sy
  isb
  mov sp,x5
  bl finish
  b restore
decline:
  mov x5,#0xa8100000
  ldr x0,[x5]
restore:
  mov x5,#0xa8100000
  ldr x8,[x5,#480]
  msr sp_el0,x8
  ldr x7,[x5,#48]
  mov sp,x7
  mov x8,#62
3:
  stp xzr,xzr,[x5],#16
  subs x8,x8,#1
  b.ne 3b
stock_jump:
  msr daifset,#15
  mov x1,xzr
  mov x2,xzr
  mov x3,xzr
  dsb sy
  isb
  adr x4,_start
  mov x5,#0x8800000
  add x4,x4,x5
  br x4
