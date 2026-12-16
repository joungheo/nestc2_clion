#!/bin/bash
# #### JO added (2026-12-16): sda_rjoin (two read masters on one AXI read channel, store_dma_alt.v) testbench in xsim.
#   [N=2000] [BP=30] rtl/tb/run_sda_rjoin.sh [seed ...]
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_rjoin
mkdir -p $W
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/store_dma_alt.v $T/tb_sda_rjoin.sv > xvlog.log 2>&1 || { grep -E 'ERROR|WARNING' xvlog.log | head -20; exit 1; }; \
  xelab -timescale 1ns/1ps tb_sda_rjoin -s tbj > xelab.log 2>&1 || { grep -E 'ERROR|WARNING: \[VRFC' xelab.log | head -20; exit 1; }"
for s in "${@:-1}"; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tbj -R -sv_seed $s -testplusarg seed=$s -testplusarg n=${N:-2000} -testplusarg bp=${BP:-30} > xsim_$s.log 2>&1"
  grep -E '^RESULT|^ERROR' $W/xsim_$s.log | head -12
done
