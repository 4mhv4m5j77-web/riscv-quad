# RISC-V architecture tests

Test programs from RISC-V International, unchanged:
[riscv-arch-test](https://github.com/riscv-non-isa/riscv-arch-test), tag 3.10.0
(commit `fc32e41d49480fd99ba0a192dfff9c3319b44873`). How they are used here is in docs/testing.md.

Of the original's `riscv-test-suite/rv32i_m`, this has all of `I`, `M`, `A` and `privilege`, and the 21 tests in `B` for
instructions that this chip has (Zba and Zbb). The other 11 in `B` are for Zbc and Zbs.

The `A` tests cover the nine atomic operations such as `amoadd.w`, but not `lr.w` and `sc.w`.

Copyright RISC-V International. The programs say they are under the BSD 3-clause licence (COPYING.BSD); the original's
other licence files are here too.
