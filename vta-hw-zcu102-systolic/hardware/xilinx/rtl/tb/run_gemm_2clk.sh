#!/bin/bash
# #### JO added (2026-12-02, docs/evta_gemm_2clk.md §5): xsim of gemm_2clk (clk_f = 2 x clk_s) against sa_uexp + gemm_sa on
# one clock (tb_gemm_2clk.sv). usage: rtl/tb/run_gemm_2clk.sh [seeds...] (default 1 2 3); B=<batches> N=<insns> GAP=<% idle> RSTALL=<% reference step stalls>
# Work dir: build/rtl_sim_2clk
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_2clk
mkdir -p $W
SEEDS=${@:-1 2 3}
export PATH=$HOME/bin_sudo_docker:$PATH
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_dw.v $R/gemm_sa.v $R/sa_uexp.v $R/gemm_2clk.v \
    $R/syn/ooc_gemm_2clk_sync.v $T/tb_gemm_2clk.sv \$XILINX_VIVADO/data/verilog/src/glbl.v > xvlog.log 2>&1 || { grep -E 'ERROR' xvlog.log | head -20; exit 1; }; \
  xelab -L unisims_ver -timescale 1ns/1ps tb_gemm_2clk glbl -s tb > xelab.log 2>&1 || { grep -E 'ERROR' xelab.log | head -20; exit 1; }"
for s in $SEEDS; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg b=${B:-4} -testplusarg n=${N:-40} -testplusarg gap=${GAP:-30} -testplusarg rstall=${RSTALL:-0} > xsim_s$s.log 2>&1"
  grep -E '^RESULT|^ERR|TIMEOUT' $W/xsim_s$s.log | head -12
done
