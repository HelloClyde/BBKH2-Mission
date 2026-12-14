/* The game has nested dialog/script loops. Do not use the desktop task's stack. */
.set noreorder
.text
.globl h2_main
.ent h2_main
h2_main:
    move $t0, $sp
    la $sp, __stack_top
    addiu $sp, $sp, -32
    sw $t0, 24($sp)
    sw $ra, 28($sp)
    jal mission_main
    nop
    lw $ra, 28($sp)
    lw $sp, 24($sp)
    jr $ra
    nop
.end h2_main
