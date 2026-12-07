#!/bin/bash
# #### JO added (2026-12-07, 32 x 16 GEMM, docs/evta_gemm_2clk.md §10.8): xsim of gemm_sa K2 = 1 (tb_gemm_sa_k2.sv, model in
# the bench). usage: rtl/tb/run_gemm_sa_k2.sh [seeds...] (default 1 2 3); NI=<instructions> GAP=<% idle> KPP=<% paired runs>
# MAXL=<longest run>. Work dir: build/rtl_sim_k2
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); W=$(cd $R/../../.. && pwd)/build/rtl_sim_k2
mkdir -p $W
SEEDS=${@:-1 2 3}
export PATH=$HOME/bin_sudo_docker:$PATH
docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
  xvlog -sv $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_dw.v $R/gemm_sa.v $T/tb_gemm_sa_k2.sv \
    \$XILINX_VIVADO/data/verilog/src/glbl.v > xvlog.log 2>&1 || { grep -E 'ERROR' xvlog.log | head -20; exit 1; }; \
  xelab -L unisims_ver -timescale 1ns/1ps tb_gemm_sa_k2 glbl -s tb > xelab.log 2>&1 || { grep -E 'ERROR' xelab.log | head -20; exit 1; }"
for s in $SEEDS; do
  docker exec -u ubuntu -w $W vivado2020-build bash -c "source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null; \
    xsim tb -R -testplusarg seed=$s -testplusarg ni=${NI:-30} -testplusarg gap=${GAP:-20} -testplusarg kpp=${KPP:-70} -testplusarg maxl=${MAXL:-40} > xsim_s$s.log 2>&1"
  grep -E '^RESULT|^acc\[|  got|  exp' $W/xsim_s$s.log | head -8
done
