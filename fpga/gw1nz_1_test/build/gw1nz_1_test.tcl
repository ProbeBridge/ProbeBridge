# Gowin build script for gw1nz_1_test.
# Run with: gw_sh ./build/gw1nz_1_test.tcl

set prj_name gw1nz_1_test
set top_name gw1nz_1_test_top
set part_name GW1NZ-LV1QN48C6/I5
set proj_dir [file normalize [file join [file dirname [info script]] ..]]

if {[file exists [file join $proj_dir $prj_name.gprj]]} {
    open_project [file join $proj_dir $prj_name.gprj]
} else {
    create_project -name $prj_name -dir $proj_dir -pn $part_name -device_version NA -force
}

set_option -top_module $top_name
set_option -output_base_name $top_name
set_option -synthesis_tool gowinsynthesis
set_option -verilog_std sysv2017
set_option -use_jtag_as_gpio 0
set_option -use_sspi_as_gpio 0
set_option -use_mspi_as_gpio 1
set_option -use_ready_as_gpio 0
set_option -use_done_as_gpio 0
set_option -use_reconfign_as_gpio 0
set_option -use_mode_as_gpio 0

add_file [file join $proj_dir src gw1nz_1_test_top.v]
add_file [file join $proj_dir src pll_20m_to_400m.v]
add_file [file join $proj_dir generated ides8_8ch gowin_ides8_8ch.v]
add_file [file join $proj_dir constraints pins_placeholder.cst]
add_file [file join $proj_dir constraints timing.sdc]

run all
