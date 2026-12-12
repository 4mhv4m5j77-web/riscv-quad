# Pins and clock for the Digilent Arty A7-100T. Two things are set elsewhere: the DDR3 pins, in a
# file that comes with the memory controller scripts/mig_gen.tcl generates, and the delay limits
# between the core clock and the DDR3 clock, in scripts/vivado_build.tcl.
set_property -dict {PACKAGE_PIN E3 IOSTANDARD LVCMOS33} [get_ports CLK100MHZ]
create_clock -period 10.000 -name sys_clk [get_ports CLK100MHZ]

set_property -dict {PACKAGE_PIN C2  IOSTANDARD LVCMOS33} [get_ports ck_rst]
set_property -dict {PACKAGE_PIN A9  IOSTANDARD LVCMOS33} [get_ports uart_txd_in]
set_property -dict {PACKAGE_PIN D10 IOSTANDARD LVCMOS33} [get_ports uart_rxd_out]

set_property -dict {PACKAGE_PIN H5  IOSTANDARD LVCMOS33} [get_ports {led[0]}]
set_property -dict {PACKAGE_PIN J5  IOSTANDARD LVCMOS33} [get_ports {led[1]}]
set_property -dict {PACKAGE_PIN T9  IOSTANDARD LVCMOS33} [get_ports {led[2]}]
set_property -dict {PACKAGE_PIN T10 IOSTANDARD LVCMOS33} [get_ports {led[3]}]

# The reset button and the serial input can change at any time. Both go through synchronizers on the
# chip, so there is no path to time.
set_false_path -from [get_ports ck_rst]
set_false_path -from [get_ports uart_txd_in]
