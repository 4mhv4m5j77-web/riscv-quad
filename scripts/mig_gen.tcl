# mig_gen.tcl - make the DDR3 memory controller with Xilinx's MIG generator, which comes with Vivado. `make bitstream`
# runs this once; the result, in build/mig_prj, is Xilinx's and is not part of this repository.
#
# The settings are in mig_arty.prj, which started as Digilent's for this board. Strict ordering is the one the chip
# depends on: ddr3_bridge.v needs reads to see all earlier writes.

create_project mig_gen build/mig_prj -part xc7a100tcsg324-1 -force
create_ip -name mig_7series -vendor xilinx.com -library ip -module_name mig_7series_0
set ip [get_ips mig_7series_0]
set_property CONFIG.XML_INPUT_FILE [file normalize scripts/mig_arty.prj] $ip
generate_target all $ip

# It is synthesized together with the chip (vivado_build.tcl).
set_property generate_synth_checkpoint false [get_files [get_property IP_FILE $ip]]
