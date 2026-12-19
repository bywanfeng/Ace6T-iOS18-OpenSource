// SPDX-License-Identifier: BSD-2-Clause-Patent
// Windows ARM64 __chkstk. The caller allocates x15 * 16 bytes on return.
// Walk every 4 KiB and probe the final partial page. Preserve x15 and sp.
.text
.p2align 2
.globl __chkstk
__chkstk:
  mov x16, sp
  sub x17, x16, x15, lsl #4
  cbz x15, 3f
1:
  sub x16, x16, #4096
  cmp x16, x17
  b.ls 2f
  ldrb wzr, [x16]
  b 1b
2:
  ldrb wzr, [x17]
3:
  ret
