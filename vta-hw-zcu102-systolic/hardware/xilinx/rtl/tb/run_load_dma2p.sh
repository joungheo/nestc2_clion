#!/bin/bash
# #### JO added (2026-12-04, docs/evta_gemm_2clk.md §9): load_dma WP2 = 1 testbench in xsim (Vivado 2020.1 docker).
#   rtl/tb/run_load_dma2p.sh [seed ...]                  random instructions, SRAM contents against the HLS load model
#   PERF=1 ROWB=4096 ROWS=64 LAT=100 rtl/tb/run_load_dma2p.sh   cycles per row of one big LOAD
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_load2p
mkdir -p $W
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/load_dma.v $T/tb_load_dma2p.sv > xvlog.log 2>&1 || { grep -E 'ERROR|WARNING' xvlog.log | head -20; exit 1; }; \
  xelab -timescale 1ns/1ps -generic_top WCLIP=${WCLIP:-0} -generic_top IP2=${IP2:-0} tb_load_dma2p -s tb > xelab.log 2>&1 || { grep -E 'ERROR|WARNING: \[VRFC' xelab.log | head -20; exit 1; }"
if [ -n "$PERF" ]; then
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg perf=1 -testplusarg rowb=${ROWB:-4096} -testplusarg rows=${ROWS:-64} -testplusarg lat=${LAT:-100} > xsim_perf.log 2>&1"
  grep -E '^PERF|ERROR' $W/xsim_perf.log
  exit 0
fi
for s in "${@:-1}"; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg n=${N:-300} -testplusarg lat=${LAT:-60} -testplusarg jit=${JIT:-20} -testplusarg bp=${BP:-20} \
      -testplusarg lat1=${LAT1:--1} -testplusarg jit1=${JIT1:--1} -testplusarg bp1=${BP1:--1} -testplusarg dbg=${DBG:-0} > xsim_$s.log 2>&1"
  grep -E '^RESULT|^ERROR' $W/xsim_$s.log | head -12
done
