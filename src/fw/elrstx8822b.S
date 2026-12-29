# SPDX-License-Identifier: GPL-2.0-only
# ExpressLRS packets on a fixed grid of slots, hopping, from the 8822B's own CPU (MIPS16), linked at 0x80000230. TRANSMITS. It is given each
# packet's symbols, not its samples: it works the chirps out itself, in the silence before the packet, and while it plays them it only adds.
# A sample is one of 256 words for the RF's carrier register each 200 ns (the bus's pace; seq8822b.S found out how). A chip of LoRa's
# (1 / 812.5 kHz) is 80/13 of that: times are counted in 1/13 samples, and are exact.
#
# What keeps it from sending what it must not: a slot whose place does not hold a packet with just this slot's number stays silent (so nothing
# old goes out, and nothing when the host stands still); only the channel bytes 1 to 13 are tuned to (2412 to 2472 MHz: 14 is 2484, 0 is none);
# a packet that would begin late is left out; after so many silent slots in a row, and at the last one in any case, it ends.
#
# DMEM block at 0x80201000 (* the host's):
#   +0 magic 0x454c5458 ("ELTX")  *+4 go: another number for each run  +8 done (= go when it is through)  +0x0c when slot 0 is (REG 0x568)
#   +0x10 the slot (*0)  *+0x14 the one after the last  *+0x18 us a slot  *+0x1c, *+0x20 RF 0x18's words, paths A and B, channel byte 0
#  *+0x24 the port the phases go to  *+0x28 the channel byte it is on (0xff)  +0x2c left out: too late  +0x30 sent  +0x34 the slot's time
#   +0x38, +0x3c least and most us from a packet's begin to its end  +0x40 silent slots in a row  *+0x44 so many of these end it  +0x48 most us
#   from a slot's begin of work until its packet is made  *+0x4c 1: make it, but neither tune, switch on nor play  *+0x50 stop
#  *+0x60 symbols a packet  *+0x64 chips a symbol  *+0x68 frequency at a chirp's begin  *+0x6c .. each chip more  *+0x70 .. each 1/13 sample
#  *+0x74 .. each sample  *+0x78 1/13 samples from the head's end to the next sample  *+0x7c the frequency at its end  *+0x80 the head's pieces
#   +0x84 .. 0x98 the same while it makes a packet: to the next sample, frequency at the end, where the next piece goes, the packet's offset, symbols
#   left, where the next one is      (frequencies: 2^32 = 5 MHz)
#  *+0x100, *+0x180 what switches the transmitter on, and off: register, value .. a register of 0 ends it
#  *+0x400 the 256 words  *+0x800 the head's pieces  +0xa00 the packet's: samples, frequency, the phase's correction, frequency a sample; 0 samples end it
#  *+0x1400 256 places of 64 bytes, slot k's in k & 255: k << 16 | channel byte; the frequency beside the carrier; from +8 on the symbols, a byte each
        .set    noreorder
        .set    mips16

        .macro  LI32 reg, val
        lui     \reg, (((\val) + 0x8000) >> 16) & 0xffff
        addiu   \reg, ((\val) & 0xffff) - (((\val) & 0x8000) << 1)
        .endm
        # A list of writes at a0 (clobbers v0, v1)
        .macro  WRITES
71:     lw      $3, 0($4)
        beqz    $3, 72f
        lw      $2, 4($4)
        addu    $3, $3, $17
        sw      $2, 0($3)
        addiu   $4, 8
        b       71b
72:
        .endm

        .text
        .globl  _start
_start:
        LI32    $16, 0x80201000         # s0 = block
        lui     $17, 0xb864             # s1 = registers
        lw      $2, 0x568($17)
        LI32    $2, 0x454c5458
        sw      $2, 0($16)
idle:   li      $3, 40
1:      addiu   $3, -1
        bnez    $3, 1b
        nop
        lw      $2, 4($16)
        lw      $3, 8($16)
        xor     $2, $3
        beqz    $2, idle
        lw      $2, 0x568($17)
        addiu   $2, 1000
        sw      $2, 0x0c($16)

slot:   lw      $4, 0x10($16)           # a0 = its number
        lw      $2, 0x14($16)
        sltu    $4, $2
        bteqz   over
        lw      $2, 0x50($16)
        bnez    $2, over
        lw      $2, 0x18($16)
        multu   $4, $2
        mflo    $6
        lw      $2, 0x0c($16)
        addu    $6, $2, $6
        sw      $6, 0x34($16)           # its time
        li      $5, 255
        and     $5, $4
        sll     $5, $5, 6
        addu    $5, $5, $16
        addiu   $5, 0x1400              # a1 = its place
        # until 0.3 ms before its time the packet may come
2:      lw      $3, 0($5)
        srl     $2, $3, 16
        sll     $7, $4, 16
        srl     $7, $7, 16
        xor     $2, $7
        beqz    $2, 3f
        lw      $2, 0x568($17)
        subu    $2, $2, $6
        addiu   $2, 300
        slti    $2, 0
        btnez   2b
silent: lw      $2, 0x40($16)
        addiu   $2, 1
        sw      $2, 0x40($16)
        lw      $3, 0x44($16)
        sltu    $2, $3
        bteqz   over
        b       past
3:      li      $2, 255                 # (this CPU has no zeb, and div and mult were never seen to work: only their unsigned kin here)
        and     $3, $2
        addiu   $2, $3, -1
        sltiu   $2, 13
        bteqz   silent                  # not one to send on
        lw      $7, 0x568($17)
        sw      $7, 0x9c($16)
        lw      $2, 0x4c($16)
        bnez    $2, 4f
        lw      $2, 0x28($16)
        xor     $2, $3
        beqz    $2, 4f
        sw      $3, 0x28($16)
        lw      $2, 0x1c($16)
        addu    $2, $2, $3
        sw      $2, 0xc90($17)
        lw      $2, 0x20($16)
        addu    $2, $2, $3
        sw      $2, 0xe90($17)

        # the head's pieces, moved to beside the carrier
4:      lw      $7, 4($5)
        sw      $7, 0x90($16)
        addiu   $2, $5, 8
        sw      $2, 0x98($16)
        lw      $2, 0x60($16)
        sw      $2, 0x94($16)
        lw      $2, 0x78($16)
        sw      $2, 0x84($16)
        lw      $2, 0x7c($16)
        sw      $2, 0x88($16)
        lw      $3, 0x80($16)
        addiu   $4, $16, 0x800
        addiu   $5, $16, 0xa00
5:      lw      $2, 0($4)
        sw      $2, 0($5)
        lw      $2, 4($4)
        addu    $2, $2, $7
        sw      $2, 4($5)
        lw      $2, 8($4)
        sw      $2, 8($5)
        lw      $2, 12($4)
        sw      $2, 12($5)
        addiu   $4, 16
        addiu   $5, 16
        addiu   $3, -1
        bnez    $3, 5b
        sw      $5, 0x8c($16)
        # and the symbols': value v begins v chips up and jumps down by the whole band v chips before its end
6:      lw      $2, 0x98($16)
        lbu     $5, 0($2)
        addiu   $2, 1
        sw      $2, 0x98($16)
        lw      $4, 0x6c($16)
        multu   $4, $5
        mflo    $4
        lw      $2, 0x68($16)
        addu    $4, $2, $4
        lw      $2, 0x64($16)
        subu    $5, $2, $5
        jal     piece
        nop
        lw      $2, 0x98($16)
        addiu   $2, -1
        lbu     $5, 0($2)
        beqz    $5, 7f
        lw      $4, 0x68($16)
        jal     piece
        nop
7:      lw      $2, 0x94($16)
        addiu   $2, -1
        sw      $2, 0x94($16)
        bnez    $2, 6b
        lw      $5, 0x8c($16)
        li      $2, 0
        sw      $2, 0($5)
        lw      $2, 0x568($17)
        lw      $3, 0x9c($16)
        subu    $2, $2, $3
        lw      $3, 0x48($16)
        sltu    $3, $2
        bteqz   1f
        sw      $2, 0x48($16)
1:      li      $2, 0
        sw      $2, 0x40($16)
        lw      $2, 0x4c($16)
        bnez    $2, past                # made, no more

        lw      $6, 0x34($16)
2:      lw      $2, 0x568($17)
        subu    $2, $2, $6
        addiu   $2, 40
        slti    $2, 0                   # T = more than 40 us to go
        btnez   2b
        slti    $2, 25
        btnez   3f
        lw      $2, 0x2c($16)           # too late for it
        addiu   $2, 1
        sw      $2, 0x2c($16)
        b       past
3:      addiu   $4, $16, 0x100
        WRITES
        lw      $3, 0x24($16)
        addu    $3, $3, $17             # v1 = the port
        li      $4, 0                   # a0 = the phase
4:      lw      $2, 0x568($17)
        subu    $2, $2, $6
        slti    $2, 0
        btnez   4b
        LI32    $17, 0x80201a00         # s1 = the piece
        LI32    $16, 0x80201400         # s0 = the words
        lw      $7, 0($17)
5:      lw      $2, 8($17)
        addu    $4, $4, $2
        lw      $5, 4($17)              # a1 = the frequency
        lw      $6, 12($17)
        addiu   $17, 16
6:      addu    $5, $5, $6
        addu    $4, $4, $5
        srl     $2, $4, 24
        sll     $2, $2, 2
        addu    $2, $2, $16
        lw      $2, 0($2)
        sw      $2, 0($3)
        addiu   $7, -1
        bnez    $7, 6b
        lw      $7, 0($17)
        bnez    $7, 5b
        LI32    $16, 0x80201000
        lui     $17, 0xb864
        lw      $5, 0x568($17)
        addiu   $4, $16, 0x180
        WRITES
        lw      $2, 0x30($16)
        addiu   $2, 1
        sw      $2, 0x30($16)
        lw      $3, 0x34($16)
        subu    $5, $5, $3
        lw      $3, 0x3c($16)
        sltu    $3, $5
        bteqz   1f
        sw      $5, 0x3c($16)
1:      lw      $3, 0x38($16)
        sltu    $5, $3
        bteqz   past
        sw      $5, 0x38($16)
past:   lw      $2, 0x10($16)
        addiu   $2, 1
        sw      $2, 0x10($16)
        b       slot
over:   lw      $2, 4($16)
        sw      $2, 8($16)
        b       idle
        nop

        .align  2
        # A piece of a chirp: a1 chips long, a0 the frequency at its begin (clobbers all but s0, s1)
piece:  lw      $6, 0x84($16)           # a2 = 1/13 samples from its begin to its first sample
        lw      $7, 0x8c($16)           # a3 = where it goes
        lw      $2, 0x88($16)           # the frequency jumps here, between two samples: what the one before the jump would have given more
        subu    $2, $2, $4
        LI32    $3, 13 << 27            # (13 x 2^27 more, and 2^27 less after it: never negative so)
        addu    $2, $2, $3
        li      $3, 13
        divu    $0, $2, $3
        mflo    $2
        lui     $3, 0x0800
        subu    $2, $2, $3
        li      $3, 13
        subu    $3, $3, $6
        multu   $2, $3
        mflo    $2
        sw      $2, 8($7)
        lw      $2, 0x70($16)
        multu   $2, $6
        mflo    $2
        addu    $2, $2, $4
        lw      $3, 0x90($16)
        addu    $2, $2, $3
        sw      $2, 4($7)
        lw      $2, 0x74($16)
        sw      $2, 12($7)
        lw      $2, 0x6c($16)
        multu   $2, $5
        mflo    $2
        addu    $2, $2, $4
        sw      $2, 0x88($16)
        sll     $5, $5, 4
        sll     $2, $5, 2
        addu    $5, $5, $2              # a1 = its 1/13 samples: 80 a chip
        subu    $2, $5, $6
        addiu   $2, 12
        li      $3, 13
        divu    $0, $2, $3
        mflo    $2
        sw      $2, 0($7)
        multu   $2, $3
        mflo    $2
        addu    $2, $2, $6
        subu    $2, $2, $5
        sw      $2, 0x84($16)
        addiu   $7, 16
        sw      $7, 0x8c($16)
        jr      $31
        nop
