#### JO added (2026-12-10, docs/evta_alu_rqacc.md): "manual incremental" for a netlist that matches a routed design by fewer cells than
#### Vivado 2020.1's incremental flow needs (80 %, config_implementation autoIncr.cellMatch cannot go lower; incr_impl.tcl): the cells of
#### <opt.dcp> with the same name and REF_NAME as a placed cell of <ref.dcp> are placed on that cell's site / BEL (place_cell), the rest
#### (e.g. the HLS compute internals renamed by a reschedule) by place_design; then phys_opt, route (from scratch), post-route phys_opt.
#### The matching runs in place_copy_match.py (python3): a Tcl loop over 200k cells in Vivado took hours.
#### usage (in the build's vivado dir): vivado -mode batch -source place_copy.tcl -tclargs <opt.dcp> <ref.dcp> <out> [place directive]
set opt [lindex $argv 0]; set ref [lindex $argv 1]; set out [lindex $argv 2]
set pdir [expr {[llength $argv] > 3 ? [lindex $argv 3] : "Default"}]
proc dump {pre props cells} {
  foreach p $props { set f [open $pre.[string tolower [lindex [split $p _] 0]] w]; puts $f [join [get_property $p $cells] \n]; close $f }
}
open_checkpoint $ref
dump $out.r {NAME REF_NAME LOC BEL} [get_cells -hier -filter {IS_PRIMITIVE && STATUS != UNPLACED}]
close_design
open_checkpoint $opt
dump $out.n {NAME REF_NAME} [get_cells -hier -filter {IS_PRIMITIVE}]
#### Vivado sets PYTHONHOME / PYTHONPATH for its own Python: clear them for the system python3
puts "CHK [exec env -u PYTHONHOME -u PYTHONPATH /usr/bin/python3 [file join [file dirname [info script]] place_copy_match.py] $out.r $out.n $out.place.tcl]"
source $out.place.tcl
#### place in batches; a batch that fails (macro members, LUT pairs on one site) is placed cell by cell, failures skipped
set ok 0; set bad 0
foreach b $copy_batches {
  if {![catch {place_cell $b}]} { incr ok [expr {[llength $b] / 2}]; continue }
  foreach {c sb} $b { if {[catch {place_cell [list $c $sb]}]} { incr bad } else { incr ok } }
}
puts "CHK placed from the reference $ok of $copy_match matched ($copy_total cells), could not $bad"
#### a copied cell can leave a slice whose control set (clock / CE / SR of its FFs) no new FF fits: place_design then fails with
#### "Failed to commit N instances: <cell> ... at SLICE_X..Y..". Those slices are emptied (every cell on them unplaced) and it tries again.
#### The log is read for them (vivado -log <out>.log, or VTA_PLACE_LOG).
set plog [expr {[info exists ::env(VTA_PLACE_LOG)] && $::env(VTA_PLACE_LOG) ne "" ? $::env(VTA_PLACE_LOG) : "$out.log"}]
for {set k 0} {$k < 10} {incr k} {
  if {![catch {place_design -directive $pdir}]} break
  set f [open $plog]; set txt [read $f]; close $f
  set sites [lsort -unique [regexp -all -inline {SLICE_X\d+Y\d+} [string range $txt [string last "Failed to commit" $txt] end]]]
  if {![llength $sites]} { puts "CHK place_design failed, no sites in the log"; exit 1 }
  #### the slices around them too, wider at every try (the failing slice can be empty already: a neighbour blocks it)
  set win {}
  foreach st $sites {
    regexp {SLICE_X(\d+)Y(\d+)} $st - x y
    for {set dx -$k} {$dx <= $k} {incr dx} { for {set dy [expr {-2 * $k}]} {$dy <= 2 * $k} {incr dy} { lappend win "SLICE_X[expr {$x + $dx}]Y[expr {$y + $dy}]" } }
  }
  set cs [get_cells -quiet -of [get_sites -quiet [lsort -unique $win]]]
  puts "CHK place try $k failed: unplacing [llength $cs] cells on [llength [lsort -unique $win]] sites around [llength $sites]"
  if {[llength $cs]} { unplace_cell $cs }
}
phys_opt_design -directive AggressiveExplore
route_design -directive AggressiveExplore
foreach d {AggressiveExplore AlternateFlowWithRetiming AggressiveExplore} {
  if {[get_property SLACK [get_timing_paths -max_paths 1 -setup]] >= 0} break
  phys_opt_design -directive $d
  puts "CHK after $d WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold]]"
}
foreach c {clk_out1_vta_pll_clk_0 clk_out2_vta_pll_clk_0 clk_out1_vta_hp_pll_0 clk_out1_vta_hp_pll_0_1} {
  if {![llength [get_clocks -quiet $c]]} continue
  puts "CHK $c WNS [get_property SLACK [get_timing_paths -max_paths 1 -setup -group $c]] WHS [get_property SLACK [get_timing_paths -max_paths 1 -hold -group $c]]"
}
write_checkpoint -force $out.dcp
report_timing_summary -file $out.timing.rpt
report_route_status -file $out.route.rpt
