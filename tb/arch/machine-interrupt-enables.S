// Check every writable mie bit in machine mode, with all three input pins low.
#include "model_test.h"
.section .text.init,"ax"
.global rvtest_entry_point
rvtest_entry_point:
    li t0, -1
    csrw mie, t0
    csrr t1, mie
    la t2, begin_signature
    sw t1, 0(t2)
    RVMODEL_HALT
.section .data
RVMODEL_DATA_BEGIN
.word 0
RVMODEL_DATA_END
