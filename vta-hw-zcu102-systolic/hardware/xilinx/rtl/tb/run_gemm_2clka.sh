#!/bin/bash
# #### JO added (2026-12-05, docs/evta_gemm_2clk.md §10): xsim of gemm_2clka (acc / out through the bridge, any clock ratio) against
# sa_uexp + gemm_sa on one clock (tb_gemm_2clka.sv). usage: rtl/tb/run_gemm_2clka.sh [seeds...] (default 1 2 3); B=<batches> N=<insns>
# GAP=<% idle> RSTALL=<% reference step stalls>, TF / TS=<clk_f / clk_s period ns> (default 1.798 / 2.5), PH=<clk_s phase ns> (default
# seed-dependent), LH=<HLS acc latency> (default 9), K2=1 (2026-12-07) the 32 x 16 GEMM, O2=1 (with K2=1) the 32 x 32 GEMM, PK=1 (with O2=1) the DUT packed (2b) against the 2a reference
# Work dir: build/rtl_sim_2clka
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_2clka
mkdir -p $W
SEEDS=${@:-1 2 3}
export PATH=$HOME/bin_sudo_docker:$PATH
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_dw.v $R/sa_pe_pk.v $R/sa_array_pk.v $R/gemm_sa.v $R/sa_uexp.v $R/gemm_2clka.v \
    $R/syn/ooc_gemm_2clk_sync.v $T/tb_gemm_2clka.sv \$XILINX_VIVADO/data/verilog/src/glbl.v > xvlog.log 2>&1 || { grep -E 'ERROR' xvlog.log | head -20; exit 1; }; \
  xelab -L unisims_ver -timescale 1ns/1ps -generic_top LH=${LH:-9} -generic_top K2=${K2:-0} -generic_top O2=${O2:-0} -generic_top PK=${PK:-0} tb_gemm_2clka glbl -s tb > xelab.log 2>&1 || { grep -E 'ERROR' xelab.log | head -20; exit 1; }"
for s in $SEEDS; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg b=${B:-4} -testplusarg n=${N:-40} -testplusarg gap=${GAP:-30} -testplusarg rstall=${RSTALL:-0} -testplusarg tf=${TF:-1.798} -testplusarg ts=${TS:-2.5} -testplusarg ph=${PH:-0.$((s * 37 % 100))} > xsim_s$s.log 2>&1"
  grep -E '^RESULT|^ERR|TIMEOUT' $W/xsim_s$s.log | head -12
done
