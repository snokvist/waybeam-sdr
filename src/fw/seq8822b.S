# SPDX-License-Identifier: GPL-2.0-only
# A register sequencer for the 8822B embedded CPU (MIPS16), linked at 0x80000230: "at this microsecond, write this
# register", so that the sample ring, the synthesizer and the RF mode change at known times, with no USB in between.
#
# DMEM block at 0x80201000:
#   +0 magic 0x53455131 ("SEQ1")   +4 go (host: another number for each run)   +8 done (= go when it is through)
#   +12 t0 (REG 0x568, us)         +16 n entries
#   +0x100 entries of 16 bytes: +0 when (us from t0; past: at once)   +4 register offset, [31] 1 = a byte
#          +8 value              +12 when it was written (us from t0, set here)
#   an entry with [30] 1 plays samples in place of a write: value is their address: a word with their number, then a byte
#          each: which of the 256 words at +0x400 goes to the register, one each 200 ns (the bus's pace: 5 MS/s)
        .set    noreorder
        .set    mips16

        .macro  LI32 reg, val
        lui     \reg, (((\val) + 0x8000) >> 16) & 0xffff
        addiu   \reg, ((\val) & 0xffff) - (((\val) & 0x8000) << 1)
        .endm

        .text
        .globl  _start
_start:
        LI32    $16, 0x80201000         # s0 = block
        lui     $17, 0xb864             # s1 = registers
        lw      $2, 0x568($17)
        LI32    $2, 0x53455131
        sw      $2, 0($16)
idle:   li      $3, 40                  # (some 10 us between looks: the host reaches this memory by a DMA of its own)
1:      addiu   $3, -1
        bnez    $3, 1b
        nop
        lw      $2, 4($16)
        lw      $3, 8($16)
        xor     $2, $3
        beqz    $2, idle
        nop
        lw      $4, 0x568($17)          # a0 = t0
        sw      $4, 12($16)
        addiu   $5, $16, 0x100          # a1 = entry
        lw      $6, 16($16)             # a2 = left
next:   beqz    $6, over
        nop
        lw      $7, 0($5)               # a3 = when
2:      lw      $2, 0x568($17)
        subu    $2, $2, $4
        sltu    $2, $7                  # T = now < when
        btnez   2b
        nop
        lw      $3, 4($5)
        lw      $7, 8($5)
        slti    $3, 0                   # T = a byte
        btnez   byte
        nop
        sll     $2, $3, 1
        slti    $2, 0                   # T = play
        btnez   play
        nop
        addu    $3, $17, $3
        sw      $7, 0($3)
        b       4f
        nop
byte:   sll     $3, $3, 1
        srl     $3, $3, 1
        addu    $3, $17, $3
        sb      $7, 0($3)
4:      lw      $2, 0x568($17)
        subu    $2, $2, $4
        sw      $2, 12($5)
        addiu   $5, 16
        addiu   $6, -1
        b       next
        nop
play:   sll     $3, $3, 2
        srl     $3, $3, 2
        addu    $3, $17, $3             # v1 = the port
        sw      $5, 20($16)             # (registers are few: a1, a2 kept in the block)
        sw      $6, 24($16)
        lw      $6, 0($7)               # a2 = samples
        addiu   $7, 4                   # a3 = bytes
        addiu   $5, $16, 0x400          # a1 = the words
5:      lbu     $2, 0($7)
        addiu   $7, 1
        sll     $2, $2, 2
        addu    $2, $5, $2
        lw      $2, 0($2)
        sw      $2, 0($3)
        addiu   $6, -1
        bnez    $6, 5b
        nop
        lw      $5, 20($16)
        lw      $6, 24($16)
        b       4b
        nop
over:   lw      $2, 4($16)
        sw      $2, 8($16)
        b       idle
        nop
