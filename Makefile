# `make help` lists what you can ask for. Everything is built under build/.

# The tools. Any of these can be given on the command line: make CROSS=riscv-none-elf- test
VERILATOR ?= verilator
PYTHON    ?= python3
VIVADO    ?= vivado
CROSS     ?= $(firstword $(foreach p,riscv64-unknown-elf- riscv-none-elf- riscv32-unknown-elf-,\
               $(if $(shell command -v $(p)gcc),$(p))) riscv64-unknown-elf-)
JOBS      ?= $(shell nproc)
export CROSS

.PHONY: help
help:
	@echo 'make hello        run a small program on the simulated chip: the four cores say hello'
	@echo 'make mnist        four simulated cores read 16 handwritten digits (half a minute)'
	@echo 'make speed        compare four cores with one, in simulation (a few minutes)'
	@echo 'make latency      how many clock cycles instructions take (see docs/performance.md)'
	@echo 'make test         the quick tests (7 minutes on 4 cores)'
	@echo 'make test-full    all tests (half an hour on 4 cores); docs/testing.md says what they are'
	@echo 'make check-tests  put bugs into the chip, and see if the tests notice'
	@echo 'make nuttx-sim    run NuttX, a small operating system, and type at it (needs a download: nuttx/README.md)'
	@echo 'make test-nuttx   test NuttX on the simulated chip (14 minutes on 4 cores; needs the same download)'
	@echo 'make sim          just build the simulator: build/sim program.elf'
	@echo 'make bitstream    build the chip for the Arty A7-100T board; needs Vivado (see docs/board.md)'
	@echo 'make clean        delete build/'

.DELETE_ON_ERROR:
.SECONDARY:

build:
	mkdir -p $@

# ---------------------------------------------------------------- the chip

RTL_CORE  = $(wildcard rtl/core/*.v)
RTL_CACHE = rtl/cache/cache.v rtl/mem/cache_tag_ram.v rtl/mem/cache_data_ram.v
RTL_NET   = $(wildcard rtl/net/*.v)
RTL_UART  = rtl/periph/uart.v rtl/periph/uart_rx_fifo2k.v rtl/soc/uart_adapter.v
RTL_IRQ   = rtl/periph/mtimer.v rtl/periph/msip.v
RTL_DDR   = rtl/mem/ddr3_bridge.v rtl/mem/ddr3_mem.v rtl/mem/afifo.v

# The four-core chip, and the one-core version it is compared with. Simulations use a block of RAM for memory; add
# RTL_DDR for the board's memory path.
RTL_QUAD   = rtl/soc/soc_mcore.v rtl/soc/dmem_splitter.v rtl/soc/mem_arbiter2.v rtl/soc/periph_arbiter4.v \
             rtl/soc/soc_ctrl.v rtl/mem/bram_line.v $(RTL_CORE) $(RTL_CACHE) $(RTL_NET) $(RTL_UART) $(RTL_IRQ)
RTL_SINGLE = rtl/soc/soc_single.v rtl/soc/dmem_splitter.v rtl/soc/mem_arbiter2.v \
             rtl/soc/soc_ctrl.v rtl/mem/bram_line.v $(RTL_CORE) $(RTL_CACHE) $(RTL_UART)

WAIVERS = rtl/lint_waivers.vlt

# One Verilator build: $(call verilate,top module,directory,program,flags and files). One job for Verilator itself:
# version 5.020 sometimes crashes at exit with more.
verilate = $(VERILATOR) --cc --exe --build --build-jobs $(JOBS) --verilate-jobs 1 -O3 -Irtl/net \
             --top-module $(1) -Mdir build/$(2) -o $(3) $(WAIVERS) $(4)

# ------------------------------------------------------------ the simulator

SIM_FLAGS = -GP_UART_REAL=1 -GP_UART_CLK_DIV=16 -GP_UART_RX2K=1 -GDDR_LINES=16777216 --x-assign fast --x-initial fast \
            -CFLAGS "-std=c++17 -O2 -DSIM_UART_DIV=16 -DSIM_DDR_LINES=16777216"

.PHONY: sim hello mnist latency speed
sim: build/sim
build/sim: sim/sim.cpp sim/public.vlt $(RTL_QUAD) $(WAIVERS) rtl/net/ring_msg.vh | build tools
	$(call verilate,soc_mcore,obj_sim,sim,$(SIM_FLAGS) sim/public.vlt $(RTL_QUAD) $(abspath sim/sim.cpp)) >build/sim.log \
	    || { tail -30 build/sim.log; exit 1; }
	cp build/obj_sim/sim $@

# The same for the one-core version.
build/sim_one_core: sim/sim.cpp sim/public.vlt $(RTL_SINGLE) $(WAIVERS) | build tools
	$(call verilate,soc_single,obj_sim_one,sim,$(SIM_FLAGS) -CFLAGS -DONE_CORE sim/public.vlt $(RTL_SINGLE) \
	    $(abspath sim/sim.cpp)) >build/sim.log || { tail -30 build/sim.log; exit 1; }
	cp build/obj_sim_one/sim $@

hello: build/sim build/hello.elf
	build/sim build/hello.elf

mnist: build/sim build/mnist_mt.elf
	build/sim build/mnist_mt.elf
	@echo 'These 16 pictures were chosen: they are ones the network reads correctly.'
	@echo 'Over all 10,000 test pictures it gets 96% right.'

latency: build/sim build/latency.elf
	build/sim build/latency.elf

speed: build/sim build/sim_one_core build/mnist_st.timed.elf build/mnist_mt.timed.elf
	$(PYTHON) scripts/speed.py

# -------------------------------------------------------------- the programs

ARCH   = -march=rv32ima_zicsr -mabi=ilp32
CFLAGS = $(ARCH) -Os -ffreestanding -nostdlib -mno-relax -Wall -Wextra -Werror
LINK   = $(CROSS)gcc $(CFLAGS) -Wl,--no-warn-rwx-segments -o $@

# From fw/name.c, name.elf runs in the simulator: code in boot RAM, data in DDR3. name.img goes to the board over the serial
# line: all in DDR3. After each link a script checks that no 16-bit instruction got in: the cores don't have them.
FW_LIB = fw/bthread.c fw/uart.c
FW_H   = $(wildcard fw/*.h) fw/generated/mnist_data.h
build/atomics_mt.elf build/atomics_mt.board.elf: CFLAGS += -fno-jump-tables
build/mnist_st.elf build/mnist_st.timed.elf build/mnist_st.board.elf: FW_LIB = fw/uart.c

# Changes when CROSS does, so that a new compiler rebuilds the programs.
build/cross: tools | build
	@echo '$(CROSS)' | cmp -s - $@ || echo '$(CROSS)' >$@

build/%.elf: fw/%.c fw/crt0.S $(FW_LIB) $(FW_H) fw/link_sim.ld build/cross
	$(LINK) -T fw/link_sim.ld fw/crt0.S $< $(FW_LIB) -lgcc
	$(PYTHON) scripts/check_no_compressed.py $@

# A program that also prints how long it took.
build/%.timed.elf: fw/%.c fw/crt0.S $(FW_LIB) $(FW_H) fw/link_sim.ld build/cross
	$(LINK) -DPERF -T fw/link_sim.ld fw/crt0.S $< $(FW_LIB) -lgcc
	$(PYTHON) scripts/check_no_compressed.py $@

build/%.board.elf: fw/%.c fw/crt0_app.S $(FW_LIB) $(FW_H) fw/link_app.ld build/cross
	$(LINK) -DBOARD -DPERF -T fw/link_app.ld fw/crt0_app.S $< $(FW_LIB) -lgcc
	$(PYTHON) scripts/check_no_compressed.py $@

build/%.img: build/%.board.elf scripts/mkimage.py
	$(CROSS)objcopy -O binary $< build/$*.bin
	$(PYTHON) scripts/mkimage.py build/$*.bin $@

# The boot loader, which lives in the chip's boot RAM. It times itself by the 65 MHz core clock and
# empties all four D-cache banks.
build/loader.elf: fw/loader.c fw/crt0.S fw/evict.c fw/uart.c $(FW_H) fw/link.ld build/cross
	$(LINK) -DCLK_HZ=65000000ull -DEVICT_BANKED=1 -T fw/link.ld fw/crt0.S fw/loader.c fw/evict.c \
	    fw/uart.c -lgcc
	$(PYTHON) scripts/check_no_compressed.py $@

build/loader.hex: build/loader.elf scripts/boot_hex.py
	$(CROSS)objcopy -O binary $< build/loader.bin
	$(PYTHON) scripts/boot_hex.py build/loader.bin $@

# ------------------------------------------------------------------ NuttX

# An operating system for the chip: see nuttx/README.md.
.PHONY: nuttx nuttx-sim
nuttx: build/nuttx.img

build/nuttx/nuttx.elf build/nuttx/nuttx.bin &: $(shell find nuttx -type f) fw/generated/mnist_data.h build/cross
	bash nuttx/build.sh
build/nuttx.img: build/nuttx/nuttx.bin scripts/mkimage.py
	$(PYTHON) scripts/mkimage.py $< $@

nuttx-sim: build/sim build/nuttx/nuttx.elf
	@echo 'NuttX starts in a few seconds. Try: help. To leave, press Ctrl and ].'
	build/sim --keyboard build/nuttx/nuttx.elf

# --------------------------------------------------------------- the board

.PHONY: bitstream
bitstream: build/soc_top_mcore.bit

# Xilinx's DDR3 memory controller, which Vivado generates.
MIG = build/mig_prj/mig_gen.srcs/sources_1/ip/mig_7series_0/mig_7series_0.xci

$(MIG): scripts/mig_gen.tcl scripts/mig_arty.prj | build
	$(VIVADO) -mode batch -source scripts/mig_gen.tcl -journal build/mig.jou -log build/mig.log

build/soc_top_mcore.bit: build/loader.hex $(wildcard rtl/*/*.v) rtl/net/ring_msg.vh \
                         constraints/arty_a7_100t.xdc scripts/vivado_build.tcl $(MIG)
	$(VIVADO) -mode batch -source scripts/vivado_build.tcl -journal build/vivado.jou -log build/vivado.log

# ---------------------------------------------------------------- the tests

include tb/tests.mk

.PHONY: tools clean
tools:
	@sh scripts/check_tools.sh "$(VERILATOR)" "$(CROSS)" $(MAKECMDGOALS)

clean:
	rm -rf build
