.section __S5U,__text,regular,pure_instructions
.thumb
.align 2
.globl _s5u_stage2
_s5u_stage2:
    .space 0x40, 0x00
    /* Stage-2 entry at 0x07EE8040 (Thumb 0x07EE8041) right after 64 B S5U1 header.
     * Runs on caller's full RTOS UI task stack (S5ST canary already planted by Stage-1). */
    push {r4, lr}
    bl _s5u_entry
    pop {r4, pc}

/* Universal IMX410 SHS1 / Synchro Scan hook trampoline (target of 0x070DD1C0 cave).
 * Displaced instruction at 0x066F4CA2: push.w {r4, r5, r6, r7, r8, sb, lr}
 * Preserves r1, r2, r3, lr across C helper _cam_shs1_override_lines(r0=lines, r1, r2=tg_ptr). */
.align 2
.globl _cam_shs1_hook_asm
_cam_shs1_hook_asm:
    push {r1, r2, r3, lr}
    bl _cam_shs1_override_lines
    pop {r1, r2, r3, lr}
    push.w {r4, r5, r6, r7, r8, sb, lr}
    ldr.w pc, 1f
.balign 4
1:  .word 0x066F4CA7

/* Synchronous OSD dirty hook trampoline (target of 0x070DD1A0 cave).
 * Displaced instructions at 0x072899A6: strb r0, [r2, r1]; bx lr (4 bytes).
 * Preserves r0, r1, r2, r3, r12, lr (24 B, 8-byte SP aligned) across
 * _cam_v11_osd_dirty_hook(r0=dirty, r1=plane), then commits the dirty byte
 * AFTER plugins have painted on top of Panasonic's freshly rendered OSD. */
.align 2
.globl _cam_osd_dirty_hook_asm
_cam_osd_dirty_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v11_osd_dirty_hook
    pop {r0, r1, r2, r3, r12, lr}
    strb r0, [r2, r1]
    bx lr

/* CINELOOK ISP_FRONT tone-curve hook trampoline (target of 0x070DD140 cave).
 * Displaced instruction at 0x06595E24: push.w {r4, r5, r6, r7, r8, sb, sl, fp, lr} (4 B). */
.align 2
.globl _cam_isp_front_hook_asm
_cam_isp_front_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_isp_front_hook
    pop {r0, r1, r2, r3, r12, lr}
    push.w {r4, r5, r6, r7, r8, sb, sl, fp, lr}
    ldr.w pc, 1f
.balign 4
1:  .word 0x06595E29

/* CINELOOK ISP_YC chroma-matrix & saturation hook trampoline (target of 0x070DD160 cave).
 * Displaced instruction at 0x06554816: add.w r1, r3, #0x1c (4 B). */
.align 2
.globl _cam_isp_yc_hook_asm
_cam_isp_yc_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_isp_yc_hook
    pop {r0, r1, r2, r3, r12, lr}
    add.w r1, r3, #0x1c
    ldr.w pc, 1f
.balign 4
1:  .word 0x0655481B

/* Per-look CINELOOK nr=0 convergence hooks (caves 0x070DD000..0x070DD02F).
 * Each preserves r0-r3, r12, lr (6 regs = 24 B, 8-byte SP aligned) across
 * _cam_v12_cinelook_nr_off() (Creative Video mode_dial==0x12 + active nr_off==1). */
.align 2
.globl _cam_nr_tdnr_hook_asm
_cam_nr_tdnr_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_cinelook_nr_off
    cmp r0, #0
    pop {r0, r1, r2, r3, r12, lr}
    bne 2f
    ldrh.w r1, [r4, #0x14c]
    ldr.w pc, 1f
2:  movs r1, #0
    ldr.w pc, 1f
.balign 4
1:  .word 0x06514FB9

.align 2
.globl _cam_nr_sharp1_hook_asm
_cam_nr_sharp1_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_cinelook_nr_off
    cmp r0, #0
    pop {r0, r1, r2, r3, r12, lr}
    it ne
    movne r7, #1
    ldrb.w r0, [r8, #0x0b]
    ldr.w pc, 1f
.balign 4
1:  .word 0x0652DC07

.align 2
.globl _cam_nr_sharp2_hook_asm
_cam_nr_sharp2_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_cinelook_nr_off
    cmp r0, #0
    pop {r0, r1, r2, r3, r12, lr}
    it ne
    movne r6, #1
    ldrb.w r0, [r9, #0x0b]
    ldr.w pc, 1f
.balign 4
1:  .word 0x067CD317

.align 2
.globl _cam_nr_2d1_hook_asm
_cam_nr_2d1_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_cinelook_nr_off
    cmp r0, #0
    pop {r0, r1, r2, r3, r12, lr}
    it ne
    movne r3, #1
    lsrs r0, r3, #8
    lsrs r5, r4, #8
    ldr.w pc, 1f
.balign 4
1:  .word 0x06525855

.align 2
.globl _cam_nr_2d2_hook_asm
_cam_nr_2d2_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_cinelook_nr_off
    cmp r0, #0
    pop {r0, r1, r2, r3, r12, lr}
    it ne
    movne r0, #1
    lsrs r3, r0, #8
    strh r3, [r1]
    ldr.w pc, 1f
.balign 4
1:  .word 0x067C94DF

.align 2
.globl _cam_nr_2d3_hook_asm
_cam_nr_2d3_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_cinelook_nr_off
    cmp r0, #0
    pop {r0, r1, r2, r3, r12, lr}
    it ne
    movne r0, #1
    tst.w r0, #0xff
    ldr.w pc, 1f
.balign 4
1:  .word 0x06524ABF

/* CINELOOK ISP_YC parameter-builder post-hook @ 0x86514F72 (cave 0x070DD030).
 * Runs right after 0x86514F20 finishes writing stock matrix/sat/sat-vs-luma to
 * 0x08AB3898..A0 and 0x08AB3A4C..54 so shadow RAM always holds the active CineLook.
 * Displaced instruction at 0x06514F72: add.w r0, r4, #0x240 (0xF504 0x7010). */
.align 2
.globl _cam_yc_build_hook_asm
_cam_yc_build_hook_asm:
    push {r0, r1, r2, r3, r12, lr}
    bl _cam_v12_yc_built
    pop {r0, r1, r2, r3, r12, lr}
    add.w r0, r4, #0x240
    ldr.w pc, 1f
.balign 4
1:  .word 0x06514F77
