# vivado_build.tcl - build the chip for the Arty A7-100T board. `make bitstream` runs this in the top folder.
#
# Writes build/soc_top_mcore.bit, and reports on timing, area and clock crossings next to it. It writes no .bit file
# if the chip does not meet its timing.

set part     xc7a100tcsg324-1
set core_mhz 65

proc stop {why} {
    puts "ERROR: $why"
    exit 1
}

# ---------------------------------------------------------------- sources
create_project -in_memory -part $part
read_verilog [glob rtl/core/*.v rtl/cache/*.v rtl/mem/*.v rtl/net/*.v rtl/periph/*.v rtl/soc/*.v]
set_property include_dirs rtl/net [current_fileset]
read_xdc constraints/arty_a7_100t.xdc

set mig build/mig_prj/mig_gen.srcs/sources_1/ip/mig_7series_0/mig_7series_0.xci
read_ip $mig
generate_target all [get_ips mig_7series_0]

# -------------------------------------------------------------- synthesis
synth_design -top soc_top_mcore -part $part -verilog_define SYNTHESIS -verilog_define SYNTH_MIG \
    -generic CORE_CLK_MHZ=$core_mhz -generic P_DDR_REAL=1 -generic P_UART_RX2K=1 \
    -generic BOOT_INIT_FILE=[file normalize build/loader.hex]

# ------------------------------------------------------------ constraints
# The board's clock pin is in another clock region than the DDR3 controller's PLL; this lets Vivado route it there.
set_property CLOCK_DEDICATED_ROUTE BACKBONE [get_nets CLK100MHZ_IBUF]

# The core clock and the DDR3 controller's clock (81.25 MHz) are unrelated. Limit the delay of every wire between them
# to one period of the second, so that the bits of a FIFO pointer arrive together (rtl/mem/afifo.v).
set core_clk [get_clocks -of_objects [get_pins u_mmcm/CLKOUT0]]
set ui_clk   [get_clocks -of_objects [get_nets u_soc/g_ddrreal.ui_clk]]
if {[llength $core_clk] != 1 || [llength $ui_clk] != 1} { stop "cannot find the two clocks" }
if {abs([get_property PERIOD $core_clk] - 1000.0 / $core_mhz) > 0.02} { stop "the core clock is not $core_mhz MHz" }
set_max_delay -datapath_only -from $core_clk -to $ui_clk 12.3
set_max_delay -datapath_only -from $ui_clk -to $core_clk 12.3

# --------------------------------------------------------- place and route
# There is no phys_opt_design after routing: Vivado 2025.2 crashes in it on this design.
opt_design      -directive Explore
place_design    -directive AltSpreadLogic_high
phys_opt_design -directive AggressiveExplore
route_design    -directive AggressiveExplore

write_checkpoint -force build/routed.dcp
report_timing_summary           -file build/timing.rpt
report_utilization -hierarchical -file build/area.rpt
report_cdc -details             -file build/cdc.rpt

# ------------------------------------------------------------------ checks
set setup [get_timing_paths -setup]
set hold  [get_timing_paths -hold]
if {[llength $setup] == 0 || [llength $hold] == 0} { stop "no timing paths: the constraints did not apply" }
set setup [get_property SLACK $setup]
set hold  [get_property SLACK $hold]
puts "Spare time on the slowest path: $setup ns. On the fastest: $hold ns."
if {$setup < 0 || $hold < 0} { stop "the chip does not meet its timing" }

# Vivado calls a wire from one clock to the other "critical" unless it knows the circuit that receives it. Those in the
# DDR3 bridge and the reset we know about (rtl/mem/afifo.v describes a weakness there); stop at any other. This goes by
# place only: it would not notice a new kind of crossing in these places.
set expected {
    *g_ddrreal.u_bridge/* *g_ddrreal.u_ddr3/* *g_ddrreal.calib_sync_r* *g_ddrreal.ui_rdy_sync_c_r*
    *g_ddrreal.core_rdy_sync_u_r* *g_ddrreal.fifo_rst_c_n_r* *g_ddrreal.fifo_rst_u_n_r* rst_sync1_r_reg*
}
set crossings 0
set f [open build/cdc.rpt]
foreach line [split [read $f] "\n"] {
    if {![regexp {^\s*\d+\s+CDC-\d+\s+Critical\s} $line]} { continue }
    incr crossings
    foreach end [lrange $line end-1 end] {
        set known 0
        foreach pattern $expected { if {[string match $pattern $end]} { set known 1 } }
        if {!$known} { stop "unexpected clock crossing: $line" }
    }
}
close $f
if {$crossings == 0} { stop "cannot read the clock crossing report" }
puts "Clock crossings that Vivado calls critical: $crossings, all in the DDR3 bridge or the reset."

write_bitstream -force build/soc_top_mcore.bit
