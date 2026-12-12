// Architecture test startup, signature bounds and termination for this machine.
// riscv-arch-test 3.10.0 (riscof-plugins/rv32/sail_cSim/env/model_test.h; BSD 3-clause licence).
#ifndef _COMPLIANCE_MODEL_H
#define _COMPLIANCE_MODEL_H

#define RVMODEL_DATA_SECTION \
        .pushsection .tohost,"aw",@progbits;                            \
        .align 8; .global tohost; tohost: .dword 0;                     \
        .align 8; .global fromhost; fromhost: .dword 0;                 \
        .popsection;                                                    \
        .align 8; .global begin_regstate; begin_regstate:               \
        .word 128;                                                      \
        .align 8; .global end_regstate; end_regstate:                   \
        .word 4;

// Sail and the model stop at tohost. The chip then reads its results through the D-cache.
#define RVMODEL_HALT               ;\
    li x1, 1                       ;\
    sw x1, tohost, t2              ;\
    .global signature_dump         ;\
signature_dump:                    ;\
    la t0, begin_signature         ;\
    la t1, end_signature           ;\
    .global signature_read         ;\
signature_read: lw t2, 0(t0)       ;\
    addi t0, t0, 4                 ;\
    bltu t0, t1, signature_read    ;\
    li t0, 0xf0000108              ;\
    sw zero, 0(t0)                 ;\
1:  j 1b                           ;

#define RVMODEL_BOOT

//RV_COMPLIANCE_DATA_BEGIN
#define RVMODEL_DATA_BEGIN		;\
RVMODEL_DATA_SECTION			;\
.align 4                  ;\
.global begin_signature   ;\
begin_signature:

//RV_COMPLIANCE_DATA_END
#define RVMODEL_DATA_END                                                      \
.global end_signature; end_signature:


//RVTEST_IO_INIT
#define RVMODEL_IO_INIT
//RVTEST_IO_WRITE_STR
#define RVMODEL_IO_WRITE_STR(_R, _STR)
//RVTEST_IO_CHECK
#define RVMODEL_IO_CHECK()
//RVTEST_IO_ASSERT_GPR_EQ
#define RVMODEL_IO_ASSERT_GPR_EQ(_S, _R, _I)
//RVTEST_IO_ASSERT_SFPR_EQ
#define RVMODEL_IO_ASSERT_SFPR_EQ(_F, _R, _I)
//RVTEST_IO_ASSERT_DFPR_EQ
#define RVMODEL_IO_ASSERT_DFPR_EQ(_D, _R, _I)

#define RVMODEL_SET_MSW_INT

#define RVMODEL_CLEAR_MSW_INT

#define RVMODEL_CLEAR_MTIMER_INT

#define RVMODEL_CLEAR_MEXT_INT


#endif // _COMPLIANCE_MODEL_H
