# Build and run the model, unit tests and instruction-by-instruction chip comparisons.
QUICK = lint test-model test-units test-core test-quad test-icarus test-scripts test-arch
FULL = $(QUICK) test-single test-programs test-bitmanip test-boot test-ddr test-random test-reset
.PHONY: test test-full $(FULL)
test test-full $(FULL): | build tools
	@$(PYTHON) -B tb/tests.py $@ "$(MAKE)" "$(JOBS)" $(if $(filter test-full,$@),$(FULL),$(QUICK))

MODEL = model/csr.cpp model/elf.cpp model/hart.cpp model/mem.cpp
HEADERS = $(wildcard model/*.h) tb/bext_reference.h tb/m_semantics.h tb/counter_reads.h \
          tb/interrupt_check.h tb/final_memory.h tb/isa_ext_monitor.h tb/device_reads.h tb/serial_rx.h \
          tb/instruction_counts.h
PUBLIC = --public-flat-rw
BANK = -DBANK_ID_ASSERT
DELAY = -DRING_DELAY_INJECT
UART_SIM = -GP_UART_REAL=1 -GP_UART_CLK_DIV=16
CACHE_small = -GP_CAPACITY=512
CACHE_direct = $(CACHE_small) -GP_ASSOC=1
CACHE_bank = -GP_NUM_BANKS=4 -GP_BANK_ID=2
TEST_CXX = -std=c++17 -O2 -I$(abspath model)
MON = -DISA_EXT_MONITOR

# name, top, RTL, bench, elaboration options, C++ options, model sources
define test_binary
build/obj_$(1)/run: $(3) $(4) $(7) $(HEADERS) $(WAIVERS) rtl/net/ring_msg.vh tb/tests.mk | build tools
	$$(call verilate,$(2),obj_$(1),run,$(5) $(3) $(abspath $(4) $(7)) -CFLAGS "$(TEST_CXX) $(6)")
endef
$(foreach u,mul_iter div_rest,\
    $(eval $(call test_binary,$(u),$(u),rtl/core/$(u).v,tb/tb_$(u).cpp,,,$(MODEL))))
$(eval $(call test_binary,bext,bext,$(wildcard rtl/core/bext*.v),tb/tb_bext.cpp))
$(foreach c,default small direct bank,$(eval $(call test_binary,cache_$(c),cache,$(RTL_CACHE),\
    tb/tb_cache.cpp,$(CACHE_$(c)) $(BANK))))
$(eval $(call test_binary,ring,ring_net4,$(RTL_NET),tb/tb_ring_net4.cpp,$(PUBLIC) -GP_PAYLOAD=16))
$(eval $(call test_binary,cachenet,cachenet_tb,$(RTL_NET) tb/cachenet_tb.v,tb/tb_cachenet.cpp))
$(eval $(call test_binary,memnet,memnet,$(RTL_NET),tb/tb_memnet.cpp))
$(eval $(call test_binary,arbiter,periph_arbiter4,rtl/soc/periph_arbiter4.v,tb/tb_periph_arbiter4.cpp))
$(eval $(call test_binary,adapter,uart_adapter_tb_top,$(RTL_UART) tb/uart_adapter_tb_top.v,\
    tb/tb_uart_adapter.cpp,$(PUBLIC)))
$(eval $(call test_binary,fifo,uart_rx_fifo2k,rtl/periph/uart_rx_fifo2k.v,\
    tb/tb_uart_rx_fifo2k.cpp,$(PUBLIC)))
$(eval $(call test_binary,uart,uart,$(RTL_UART),tb/tb_uart_rx2k.cpp,$(PUBLIC) -GRX_2K=1 -GCLK_DIV=8))
$(eval $(call test_binary,ddr,ddr3_bridge,$(RTL_DDR),tb/tb_ddr_bridge.cpp,$(PUBLIC)))
$(eval $(call test_binary,redirect,core_cache_tb,$(RTL_CORE) $(RTL_CACHE) tb/core_cache_tb.v,\
    tb/tb_core_cache.cpp))
$(eval $(call test_binary,core,core,$(RTL_CORE),tb/tb_core_lockstep.cpp,$(PUBLIC),\
    $(MON) -DISA_EXT_CORE,$(MODEL)))
$(eval $(call test_binary,hart2,core,$(RTL_CORE),tb/tb_core_lockstep.cpp,$(PUBLIC) -GHART_ID=2,,$(MODEL)))
$(foreach s,soc soc_small soc_uart,$(eval $(call test_binary,$(s),soc_single,$(RTL_SINGLE),\
    tb/tb_soc_lockstep.cpp,\
    $(PUBLIC) $(if $(filter soc_small,$(s)),-GP_CACHE_CAP=512) $(if $(filter soc_uart,$(s)),$(UART_SIM)),\
    $(MON) -DISA_EXT_SOC $(if $(filter soc_uart,$(s)),-DTEST_UART),$(MODEL))))
$(foreach s,quad quad_uart,$(eval $(call test_binary,$(s),soc_mcore,$(RTL_QUAD),tb/tb_mcore4_lockstep.cpp,\
    $(PUBLIC) $(BANK) $(DELAY) $(if $(filter quad_uart,$(s)),$(UART_SIM)),\
    $(MON) $(DELAY) $(if $(filter quad_uart,$(s)),-DTEST_UART),$(MODEL))))

LINT = $(VERILATOR) --lint-only -Wall $(WAIVERS) -Irtl/net --Mdir build/lint --top-module
define lint_shape
.PHONY: lint-$(1)
lint-$(1): | build tools
	$(LINT) $(2) $(3)
endef
$(eval $(call lint_shape,single,soc_single,$(RTL_SINGLE) $(RTL_DDR)))
$(eval $(call lint_shape,quad,soc_mcore,$(BANK) $(RTL_QUAD)))
$(eval $(call lint_shape,quad-delay,soc_mcore,$(BANK) $(DELAY) $(RTL_QUAD)))
$(eval $(call lint_shape,board,soc_top_mcore,-GP_DDR_REAL=1 -GP_UART_RX2K=1 $(BANK) \
    rtl/soc/soc_top_mcore.v $(RTL_QUAD) $(RTL_DDR)))
$(foreach c,default small direct bank,$(eval $(call lint_shape,cache-$(c),cache,$(CACHE_$(c)) $(RTL_CACHE))))
$(eval $(call lint_shape,cache-one-way,cache,-GP_ASSOC=1 $(RTL_CACHE)))
$(eval $(call lint_shape,cache-one-way-bank,cache,-GP_ASSOC=1 -GP_NUM_BANKS=4 $(RTL_CACHE)))

ASM_FLAGS = $(ARCH) -nostdlib -mno-relax -Itb/asm -Wl,--no-warn-rwx-segments
FLAT = build/asm
SPARSE = build/sparse
$(FLAT) $(SPARSE): | build
	mkdir -p $@
$(FLAT)/%.elf: tb/asm/%.S tb/asm/link.ld $(wildcard tb/asm/*.inc) | $(FLAT) tools
	$(CROSS)gcc $(ASM_FLAGS) -T tb/asm/link.ld $< -o $@
$(SPARSE)/%.elf: tb/asm/%.S tb/asm/link_soc.ld $(wildcard tb/asm/*.inc) | $(SPARSE) tools
	$(CROSS)gcc $(ASM_FLAGS) -T tb/asm/link_soc.ld $< -o $@
$(FLAT)/random_%.S: tb/random_program.py | $(FLAT)
	$(PYTHON) $< $* >$@
$(FLAT)/random_%.elf: $(FLAT)/random_%.S tb/asm/link.ld tb/asm/common.inc tb/asm/trap_common.inc | tools
	$(CROSS)gcc $(ASM_FLAGS) -T tb/asm/link.ld $< -o $@
$(FLAT)/%.bin: $(FLAT)/%.elf
	$(CROSS)objcopy -O binary $< $@

SANITIZE = -fsanitize=undefined -fno-sanitize-recover=undefined
build/model-%: tb/model/%.cpp $(MODEL) $(HEADERS) | build tools
	$(CXX) $(TEST_CXX) $(SANITIZE) -Wall -Werror $(MODEL) $< -o $@
build/model-cli: model/main.cpp $(MODEL) $(HEADERS) | build tools
	$(CXX) $(TEST_CXX) $(SANITIZE) -Wall -Werror $(MODEL) $< -o $@

build/model-images: | build
	mkdir -p $@
build/model-images/entry_multiseg.elf: MODEL_LINK = tb/model/entry_multiseg.ld
MODEL_LINK = tb/model/elf_smoke.ld
build/model-images/%.elf: tb/model/%.S tb/model/elf_smoke.ld tb/model/entry_multiseg.ld \
    | build/model-images tools
	$(CROSS)gcc $(ASM_FLAGS) -T $(MODEL_LINK) $< -o $@

build/obj_arch/run: $(RTL_SINGLE) sim/public.vlt tb/arch/chip.cpp $(WAIVERS) tb/tests.mk | build
	$(call verilate,soc_single,obj_arch,run,-GDDR_LINES=131072 sim/public.vlt \
	    $(RTL_SINGLE) $(abspath tb/arch/chip.cpp))

# Shorter firmware deadlines and eight clocks per UART bit keep pin-level runs affordable.
BOOT_HZ = 2000000
BOOT_DIV = 8
build/serial-loader.hex: fw/loader.c fw/crt0.S fw/evict.c fw/uart.c $(FW_H) fw/link.ld \
    scripts/boot_hex.py tb/tests.mk build/cross | build
	$(CROSS)gcc $(CFLAGS) -DCLK_HZ=$(BOOT_HZ) -DEVICT_BANKED=1 -T fw/link.ld \
	    fw/crt0.S fw/loader.c fw/uart.c fw/evict.c \
	    -Wl,--no-warn-rwx-segments -lgcc -o build/serial-loader.elf
	$(CROSS)objcopy -O binary build/serial-loader.elf build/serial-loader.bin
	$(PYTHON) scripts/boot_hex.py build/serial-loader.bin $@

DDR_PATH = -GP_DDR_REAL=1 -GP_UI_CLK_EXT=1
BOOT_UART = $(DDR_PATH) -GP_UART_REAL=1 -GP_UART_RX2K=1 -GP_UART_CLK_DIV=$(BOOT_DIV)
BOOT_FLAGS = $(BOOT_UART) -GBOOT_INIT_FILE='"build/serial-loader.hex"' \
    -CFLAGS "-DUART_DIV=$(BOOT_DIV) -DLOADER_HZ=$(BOOT_HZ) -DCORE_HALF=4 -DUI_HALF=3"
# Measure UART service during POST with the board loader and its actual cycle budget.
BOARD_FLAGS = $(BOOT_UART) -GBOOT_INIT_FILE='"build/loader.hex"' \
    -CFLAGS "-DUART_DIV=$(BOOT_DIV) -DLOADER_HZ=65000000 -DCORE_HALF=5 -DUI_HALF=4"
build/obj_boot/run: build/serial-loader.hex
build/obj_post/run: build/loader.hex
build/obj_post/run: BOOT_FLAGS = $(BOARD_FLAGS)
build/obj_boot/run build/obj_post/run: $(RTL_QUAD) $(RTL_DDR) tb/boot/line.cpp tb/boot/clock.h \
    tb/tests.mk tb/boot/ddr.vlt $(WAIVERS) rtl/net/ring_msg.vh | build
	$(call verilate,soc_mcore,$(notdir $(@D)),run,$(BOOT_FLAGS) tb/boot/ddr.vlt $(RTL_QUAD) $(RTL_DDR) \
	    $(abspath tb/boot/line.cpp))

build/core-icarus: tb/arch/core_icarus.v $(RTL_CORE) | build
	iverilog -g2012 -s core_icarus -o $@ $^

DDR_BENCH = $(abspath tb/boot/ddr.cpp $(MODEL))
DDR_DEPS = tb/final_memory.h tb/counter_reads.h tb/device_reads.h tb/boot/ddr.cpp tb/boot/clock.h \
    tb/boot/ddr.vlt $(MODEL) $(wildcard model/*.h) $(RTL_DDR) $(WAIVERS) rtl/net/ring_msg.vh tb/tests.mk
build/obj_ddr_single/run: DDR_UART = 1
build/obj_ddr_shim/run: DDR_UART = 0
build/obj_ddr_single/run build/obj_ddr_shim/run: $(DDR_DEPS) $(RTL_SINGLE) | build
	$(call verilate,soc_single,$(notdir $(@D)),run,$(PUBLIC) $(DDR_PATH) -GP_UART_REAL=$(DDR_UART) \
	    -GP_CAL_MODE=1 -GP_CAL_DELAY=2000 -CFLAGS "$(TEST_CXX) -DDDR_UART=$(DDR_UART)" \
	    tb/boot/ddr.vlt $(RTL_SINGLE) $(RTL_DDR) $(DDR_BENCH))
build/obj_ddr_quad/run: $(DDR_DEPS) $(RTL_QUAD) | build
	$(call verilate,soc_mcore,obj_ddr_quad,run,$(PUBLIC) $(DDR_PATH) -CFLAGS "$(TEST_CXX) -DQUAD" \
	    tb/boot/ddr.vlt $(RTL_QUAD) $(RTL_DDR) $(DDR_BENCH))
build/obj_no_ddr/run: $(RTL_SINGLE) $(RTL_DDR) tb/boot/line.cpp tb/boot/clock.h build/serial-loader.hex \
                      $(WAIVERS) tb/tests.mk | build
	$(call verilate,soc_single,obj_no_ddr,run,$(BOOT_FLAGS) -GP_CAL_MODE=2 -CFLAGS "-DSINGLE" \
	    $(RTL_SINGLE) $(RTL_DDR) $(abspath tb/boot/line.cpp))

build/ready.elf: tb/boot/ready.S tb/asm/common.inc tb/asm/link.ld | build
	$(CROSS)gcc $(ASM_FLAGS) -T tb/asm/link.ld $< -o $@

$(SPARSE)/shared_%.S: tb/random_program.py | $(SPARSE)
	$(PYTHON) $< $* quad >$@
$(SPARSE)/shared_%.elf: $(SPARSE)/shared_%.S tb/asm/link_soc.ld tb/asm/mcore4_common.inc | tools
	$(CROSS)gcc $(ASM_FLAGS) -T tb/asm/link_soc.ld $< -o $@

# Fixtures match today's simulation. Recordings also include board counters and earlier AMO operands.
build/atomics_mt.txt: tb/fixtures/atomics_mt.in | build
	awk '/\\$$/ {sub(/\\$$/,""); printf "%s",$$0; next} {print}' $< >$@

.PHONY: check-tests
check-tests: | build tools
	@$(PYTHON) -B tb/check_tests.py "$(MAKE)" "$(JOBS)"

$(eval $(call test_binary,mem_arbiter,mem_arbiter2,rtl/soc/mem_arbiter2.v,tb/tb_mem_arbiter2.cpp))
$(eval $(call test_binary,board,soc_top_mcore,rtl/soc/soc_top_mcore.v $(RTL_QUAD),tb/boot/board.cpp,\
    -GCORE_CLK_MHZ=65 -GBOOT_INIT_FILE='"build/loader.hex"'))
build/obj_board/run: build/loader.hex

build/ddr-range.elf: RANGE_FLAGS = -DLAST_WORD=0x4ffffffc -DPASS_CODE=0
build/bridge-range.elf: RANGE_FLAGS = -DLAST_WORD=0x41fffffc -DPASS_CODE=1
build/ddr-range.elf build/bridge-range.elf: tb/boot/ddr_range.S tb/asm/link.ld \
    build/cross tb/tests.mk | build
	$(CROSS)gcc $(ASM_FLAGS) $(RANGE_FLAGS) -T tb/asm/link.ld $< -o $@

$(eval $(call test_binary,msip,msip,rtl/periph/msip.v,tb/tb_interrupt_device.cpp,,-DMSIP))
$(eval $(call test_binary,mtimer,mtimer,rtl/periph/mtimer.v,tb/tb_interrupt_device.cpp))
$(foreach n,0 1,$(eval $(call test_binary,uart_irq_$(n),uart_adapter_tb_top,\
    $(RTL_UART) tb/uart_adapter_tb_top.v,tb/tb_uart_interrupt.cpp,-GCLK_DIV=8 -GRX_2K=$(n) -GIRQ=1)))

build/retained.elf: tb/boot/retained.c fw/crt0.S fw/bthread.c fw/bthread.h fw/link_sim.ld build/cross
	$(LINK) -Ifw -T fw/link_sim.ld fw/crt0.S $< fw/bthread.c -lgcc
build/retained.bin: build/retained.elf tb/tests.mk
	$(CROSS)objcopy -j .text -j .data -j .rodata -j .boot_flags -O binary $< $@

$(SPARSE)/start_%.elf: tb/asm/start_delays.S tb/asm/link_soc.ld tb/asm/mcore4_common.inc | $(SPARSE) tools
	$(CROSS)gcc $(ASM_FLAGS) -DDELAY_HART=$(word 1,$(subst _, ,$*)) \
	    -DDELAY_AT=$(word 2,$(subst _, ,$*)) -T tb/asm/link_soc.ld $< -o $@

# NuttX uses the full 256 MiB and a 65 MHz timer.
.PHONY: test-nuttx
test-nuttx: | build tools
	@test -r "$(or $(NUTTX_SRC),nuttx-src)/nuttx.tar" && test -r "$(or $(NUTTX_SRC),nuttx-src)/apps.tar" \
	    || { echo 'test-nuttx needs nuttx.tar and apps.tar. See nuttx/README.md.' >&2; exit 1; }
	@$(PYTHON) -B tb/tests.py $@ "$(MAKE)" "$(JOBS)"

# First compile with counters. Boot the model briefly, then let GCC use the counts to optimize it.
NUTTX_MODEL = $(VERILATOR) --cc --exe --verilate-jobs 1 -O3 -Irtl/net --top-module soc_mcore \
    -Mdir $(@D) -o run $(WAIVERS) -CFLAGS "-O3 -march=native"
NUTTX_COUNTS = CXX=g++ OPT_FAST=-fprofile-generate LDFLAGS=-fprofile-generate
NUTTX_DEPS = $(RTL_QUAD) $(WAIVERS) rtl/net/ring_msg.vh tb/tests.mk
build/obj_nuttx/train: $(NUTTX_DEPS) tb/nuttx/serial.cpp sim/public.vlt | build
	$(NUTTX_MODEL) --assert $(BANK) -GP_UART_REAL=1 -GP_UART_RX2K=1 \
	    -GP_UART_CLK_DIV=564 -GDDR_LINES=16777216 -CFLAGS "-DUART_DIV=564" \
	    sim/public.vlt $(RTL_QUAD) $(abspath tb/nuttx/serial.cpp)
	$(MAKE) -B -C $(@D) -f Vsoc_mcore.mk $(NUTTX_COUNTS) run
	mv $(@D)/run $@

# Board clock ratio, full DDR address range and the production boot ROM. Send eight clocks per UART bit.
build/obj_nuttx_boot/train: $(NUTTX_DEPS) $(RTL_DDR) tb/boot/line.cpp tb/boot/clock.h tb/boot/ddr.vlt \
    build/loader.hex | build
	$(NUTTX_MODEL) $(BOARD_FLAGS) -GP_STUB_LINES=16777216 \
	    tb/boot/ddr.vlt $(RTL_QUAD) $(RTL_DDR) $(abspath tb/boot/line.cpp)
	$(MAKE) -B -C $(@D) -f Vsoc_mcore.mk $(NUTTX_COUNTS) run
	mv $(@D)/run $@

build/obj_nuttx/run: sample = 2000000 0 0 0
build/obj_nuttx/run: sample_args = build/nuttx/nuttx.bin -1
build/obj_nuttx/run: | build/nuttx.img
build/obj_nuttx_boot/run: sample = r500000
build/obj_nuttx/run build/obj_nuttx_boot/run: %/run: %/train
	rm -f $(@D)/*.gcda
	echo "$(sample)" | $< $(sample_args) >/dev/null
	$(MAKE) -B -C $(@D) -f Vsoc_mcore.mk CXX=g++ OPT_FAST=-fprofile-use run

build/keyboard.elf: tb/host/keyboard.S build/cross | build
	$(CROSS)gcc $(ASM_FLAGS) -Wl,-Ttext=0x40000804 -Wl,-e,_start $< -o $@

build/serial-print.board.elf: tb/board/serial-print.c fw/crt0_app.S fw/uart.c fw/uart.h fw/cycles.h \
    fw/link_app.ld build/cross
	$(LINK) -Ifw -T fw/link_app.ld fw/crt0_app.S $< fw/uart.c -lgcc
