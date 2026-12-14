    .text
    .align 2
    .global tuneAudioStackEntry
    .type tuneAudioStackEntry, %function
tuneAudioStackEntry:
    .cfi_startproc
    stp x29, x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset 29, -16
    .cfi_offset 30, -8
    mov x29, sp
    .cfi_def_cfa_register 29

    // libnx entry/exit uses the stack above the player. The pointer supplied
    // by main is the aligned end of the 24 KiB player range in the alias.
    ldr x9, [x0]
    mov sp, x9
    bl tuneAudioMain
    mov sp, x29

    ldp x29, x30, [sp], #16
    .cfi_def_cfa 31, 0
    .cfi_restore 29
    .cfi_restore 30
    ret
    .cfi_endproc
    .size tuneAudioStackEntry, . - tuneAudioStackEntry
