; SPDX-License-Identifier: MIT
; A register script interpreter for the C6748's PRUs (firmware/kernel/stock.c loads it into both: PRU0 runs the way
; back from the original firmware, PRU1 the power keeper; first written for the PRU experiment, branch
; pru-experiment). The DSP writes a script and starts the PRU; the PRU runs it on its own, so a script can hold the
; DSP in local reset, change its start address and let it go. Only PRUv1 instructions (the C6748's PRUSS).
;
; Data RAM (the PRU's address 0; the DSP's 0x01C30000):
;   +0   the script's address (in data RAM: 0x20)
;   +4   ops done (written after each op is fetched, so a hang shows which op)
;   +8   state: 0 running, 1 finished, 2 an unknown op
;   +12  the last value a COPY read
;   +16  the step (the DSP's note; unused here)
;   +20  waits that gave up (a WAITZERO / WAITSET gives up after its reads, and goes on)
;   +24  ops in the script (the DSP's note; unused here)
;   +32  the script (or anywhere the PRU can read: shared RAM, PRU1's data RAM at 0x2000): ops of three words, type,
;        address, value. The type's low byte is the op, and bits 31-8 its argument.
;
; Ops:  0 END       state 1, halt
;       1 WRITE     *address = value
;       2 WAITZERO  until (*address & value) == 0, or it gives up: after 50,000 reads (about 6 ms on a unit), or
;                   the argument x 256 reads when it isn't 0
;       3 DELAY     value x 2 cycles (186 MHz: 93 a microsecond)
;       4 COPY      *value = *address (a register into data RAM, for the DSP to read)
;       5 WAITSET   until (*address & value) != 0, or it gives up (as WAITZERO)
;       6 SKIPZERO  if (*address & value) == 0, skip the argument's count of bytes of script (12 an op)
;       7 JUMP      the script goes on at value
;
; Assemble with binutils built for --target=pru: tools/pru_asm.py writes pru_script.h from this file
; (python3 -B tools/pru_asm.py firmware/pru/pru_script.S).
        .text
        .global _start
_start:
        ldi     r0, 0
        lbbo    &r10, r0, 0, 4          ; the script
        ldi     r11, 0                  ; ops done
next:
        lbbo    &r1, r10, 0, 12         ; r1 type, r2 address, r3 value
        add     r10, r10, 12
        add     r11, r11, 1
        sbbo    &r11, r0, 4, 4
        lsr     r7, r1, 8               ; the argument
        and     r1, r1, 0xFF            ; the op
        qbeq    finish, r1, 0
        qbeq    write, r1, 1
        qbeq    waitzero, r1, 2
        qbeq    delay, r1, 3
        qbeq    copy, r1, 4
        qbeq    waitset, r1, 5
        qbeq    skipzero, r1, 6
        qbeq    jump, r1, 7
        ldi     r4, 2
        sbbo    &r4, r0, 8, 4
        halt
write:
        sbbo    &r3, r2, 0, 4
        jmp     next
waitzero:
        ldi     r5, 50000
        qbeq    waitzero_read, r7, 0
        lsl     r5, r7, 8
waitzero_read:
        lbbo    &r4, r2, 0, 4
        and     r4, r4, r3
        qbeq    next, r4, 0
        sub     r5, r5, 1
        qbne    waitzero_read, r5, 0
        jmp     gave_up
waitset:
        ldi     r5, 50000
        qbeq    waitset_read, r7, 0
        lsl     r5, r7, 8
waitset_read:
        lbbo    &r4, r2, 0, 4
        and     r4, r4, r3
        qbne    next, r4, 0
        sub     r5, r5, 1
        qbne    waitset_read, r5, 0
gave_up:
        lbbo    &r6, r0, 20, 4
        add     r6, r6, 1
        sbbo    &r6, r0, 20, 4
        jmp     next
skipzero:
        lbbo    &r4, r2, 0, 4
        and     r4, r4, r3
        qbne    next, r4, 0
        add     r10, r10, r7
        jmp     next
jump:
        mov     r10, r3
        jmp     next
delay:
        sub     r3, r3, 1
        qbne    delay, r3, 0
        jmp     next
copy:
        lbbo    &r4, r2, 0, 4
        sbbo    &r4, r3, 0, 4
        sbbo    &r4, r0, 12, 4
        jmp     next
finish:
        ldi     r4, 1
        sbbo    &r4, r0, 8, 4
        halt
