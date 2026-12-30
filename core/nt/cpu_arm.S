@ The border between guest code and Vindu on a processor that runs 32-bit ARM itself.
@
@ Windows keeps a thread's TEB in TPIDRURW, which Linux leaves to programs and keeps per thread; the C library here has
@ TPIDRURO. A TEB block of Vindu's is two pages long, and the word at TEB+0x1FF0 is the thread's Regs (nt.h): CONTEXT
@ at 0, the host's stack pointer at 0x1A0.
    .syntax unified
    .arch armv7-a
    .fpu neon
    .thumb
    .text

#define HOST_SP 0x1A0

@ ntdll's and win32u's stubs come here with the call's number in ip, as they came to the kernel with svc #1.
    .global cpuCallEntry
    .type cpuCallEntry, %function
    .thumb_func
    .align 2
cpuCallEntry:
    push    {r0, r1}
    mrc     p15, 0, r0, c13, c0, 2
.Lcall:
    add     r0, r0, #0x1000
    ldr     r0, [r0, #0xFF0]
    str     r2, [r0, #0x0C]
    str     r3, [r0, #0x10]
    add     r1, r0, #0x14
    stm     r1, {r4-r12}
    pop     {r2, r3}
    str     r2, [r0, #0x04]
    str     r3, [r0, #0x08]
    str     sp, [r0, #0x38]
    str     lr, [r0, #0x3C]
    str     lr, [r0, #0x40]
    vmrs    r1, fpscr
    str     r1, [r0, #0x48]
    add     r1, r0, #0x90           @ d8 of D[32] at 0x50
    vstmia  r1, {d8-d15}
    mov     r4, r0
    ldr     r1, [r0, #HOST_SP]
    mov     sp, r1
    bl      cpuCall
    cbnz    r0, 1f
    ldr     r1, [r4, #0x38]
    mov     sp, r1
    ldr     lr, [r4, #0x3C]
    ldr     r0, [r4, #0x04]
    ldr     r4, [r4, #0x14]
    bx      lr
1:  mov     r0, r4
    b       cpuLoad
    .size cpuCallEntry, .-cpuCallEntry

@ The same where the kernel does not keep TPIDRURW: the TEB is in word 7 (TEB_SLOT) of the C library's thread block.
    .global cpuCallEntryTls
    .type cpuCallEntryTls, %function
    .thumb_func
    .align 2
cpuCallEntryTls:
    push    {r0, r1}
    mrc     p15, 0, r0, c13, c0, 3
    ldr     r0, [r0, #28]
    b       .Lcall
    .size cpuCallEntryTls, .-cpuCallEntryTls

@ void cpuEnter(Regs *r): the first step of a thread into guest code; returns never (endThread leaves by itself).
    .global cpuEnter
    .type cpuEnter, %function
    .thumb_func
    .align 2
cpuEnter:
    push    {r4, lr}
    mov     r1, sp
    bic     r1, r1, #7
    str     r1, [r0, #HOST_SP]
    b       cpuLoad
    .size cpuEnter, .-cpuEnter

@ void cpuLoad(const Context *c): every register from c. The two words under the guest's stack pointer are used on the
@ way, as nothing may be kept there across a call.
    .global cpuLoad
    .type cpuLoad, %function
    .thumb_func
    .align 2
cpuLoad:
    ldr     r1, [r0, #0x48]
    vmsr    fpscr, r1
    add     r1, r0, #0x50
    vldmia  r1!, {d0-d15}
    vldmia  r1, {d16-d31}
    ldr     r1, [r0, #0x44]
    msr     APSR_nzcvqg, r1
    ldr     r1, [r0, #0x38]
    ldr     r2, [r0, #0x40]
    orr     r2, r2, #1
    str     r2, [r1, #-4]
    ldr     r2, [r0, #0x04]
    str     r2, [r1, #-8]!
    add     r2, r0, #0x10
    ldm     r2, {r3-r12}
    ldr     lr, [r0, #0x3C]
    ldr     r2, [r0, #0x0C]
    mov     sp, r1
    ldr     r1, [r0, #0x08]
    ldr     r0, [sp], #4
    ldr     pc, [sp], #4
    .size cpuLoad, .-cpuLoad

@ The guest's first steps when it is a packaged app (process.cpp copies them to the guest and fills in the words): vindurt.dll is
@ loaded and its VinduStart called, which starts the services that the app's first calls go to; then the program itself.
    .section .rodata
    .global startCode, startWords, startEnd
    .thumb
    .align 3
startCode:
    push    {r0, r4, r5, lr}
    sub     sp, #8
    movs    r0, #0
    movs    r1, #0
    ldr     r2, startWords+4
    mov     r3, sp
    ldr     r4, startWords+8
    blx     r4                  @ LdrLoadDll(null, null, "vindurt.dll", &module)
    cbnz    r0, 1f
    ldr     r0, [sp]
    ldr     r1, startWords+12
    movs    r2, #0
    add     r3, sp, #4
    ldr     r4, startWords+16
    blx     r4                  @ LdrGetProcedureAddress(module, "VinduStart", 0, &start)
    cbnz    r0, 1f
    ldr     r4, [sp, #4]
    blx     r4
1:  add     sp, #8
    pop     {r0, r4, r5}
    pop     {r1}
    mov     lr, r1
    ldr     r1, startWords
    bx      r1
    .align 2
startWords:
    .word   0, 0, 0, 0, 0       @ the program, UNICODE_STRING *, LdrLoadDll, ANSI_STRING *, LdrGetProcedureAddress
startEnd:

    .section .note.GNU-stack,"",%progbits
