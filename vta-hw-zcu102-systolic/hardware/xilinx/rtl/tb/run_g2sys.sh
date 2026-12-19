#!/bin/bash
# #### JO added (2026-12-03, docs/evta_gemm_2clk.md §6): the HLS compute RTL of a GEMM=2clk IP with gemm_2clk_bd (tb_g2sys.sv) against the
# C model (sim/g2sys_gen.cc). usage: rtl/tb/run_g2sys.sh [seeds...] (default 1); NG=<GEMM instructions> (default 60),
# IP=<HLS IP dir name> (default zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clk), UHALF=1 (uop LOADs mostly beside the GEMMs' uops,
# sim/g2sys_gen.cc). Work dir: build/g2sys. ASYNC=1 (2026-12-05): gemm_2clka and the IP zcu102_..._2clka<LH> (LH default 9), clocks
# TF / TS / PH (ns, default 1.798 / 2.5 / seed-dependent phase); work dir build/g2sysa; BN=1 (2026-12-07) gemm_2clka with the narrow acc B
# write in the request ring; K2=1 / O2=1 (2026-12-07, ASYNC=1) gemm_2clk_bd with inp (K2) and acc / out halves (O2) inside, PK=1 the packed arrays (2b; the generator then makes no weight -128)
set -e
T=$(cd "$(dirname "$0")" && pwd); R=$(cd $T/.. && pwd); X=$(cd $R/.. && pwd); B=$(cd $X/../.. && pwd)/build
A=${ASYNC:-0}; LH=${LH:-9}; O2V=${O2:-0}   # O2=1: NOBIAS=1 by default (bias rows read src in the dst half)
#### JO added (2026-12-12, docs/resnet50_optimization.md §5.17): OPG=1 (with O2=1): two out pages; the IP zcu102_..._sa_amul_dw_rqa_2clka<LH>_opg,
#### the generator picks each GEMM's page at random (-DVTA_OPG), the store port reads both pages; work dir build/g2sysa_opg
OPGD=; [ "${OPG:-0}" = 1 ] && OPGD=-DVTA_OPG
#### JO added (2026-12-12, §5.18): BF=1 (with OPG=1): bias fold; the IP ..._opg_bf, the generator gives random GEMMs bias_add (-DVTA_BFOLD),
#### work dir build/g2sysa_opg_bf
[ "${BF:-0}" = 1 ] && OPGD="$OPGD -DVTA_BFOLD"
if [ "${BF:-0}" = 1 ]; then W=$B/g2sysa_opg_bf; IP=${IP:-zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka${LH}_opg_bf};
elif [ "${OPG:-0}" = 1 ]; then W=$B/g2sysa_opg; IP=${IP:-zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_rqa_2clka${LH}_opg};
elif [ "$A" = 1 ]; then W=$B/g2sysa; IP=${IP:-zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clka$LH}; else W=$B/g2sys; fi
mkdir -p $W
IP=${IP:-zcu102_1x16_i8w8a32_16_16_19_18_sa_amul_dw_2clk}
HV=$B/hardware/xilinx/hls/$IP/vta_compute/soln/impl/verilog
SEEDS=${@:-1}
export PATH=$HOME/bin_sudo_docker:$PATH
CF=$(cd $X && python3 ../../config/vta_config.py --cflags)
S="source /tools/Xilinx/v2020.1/Vivado/2020.1/settings64.sh >/dev/null"
#### JO added (2026-12-18, docs/evta_resource_shrink.md 10): RTLC=1: rtl/compute_rtl.v + alu_lane.v in place of the HLS compute (work dir
#### <dir>_rtlc; SHARE=0|1 (default 0 since 2026-12-19, as the bitstream) the lanes' shifter); ALU=1: ALU instructions in the program (also for the HLS compute; the
#### C model then has -DVTA_RQ_ACC), HZ=<steps> their reuse distance (default 17), POP=1 pop tokens (RTLC only), PADS=1 acc LOADs
#### with rows and pads
#RTLC=${RTLC:-0}; SHARE=${SHARE:-1}
#### JO changed (2026-12-19): SHARE default 0 = what the bitstream uses (compute_rtl_bd.v)
RTLC=${RTLC:-0}; SHARE=${SHARE:-0}
if [ "$RTLC" = 1 ]; then W=${W}_rtlc$SHARE${WTAG:+_$WTAG}; mkdir -p $W; CV="$R/compute_rtl.v $R/alu_lane.v"; XD="-d RTLC -d RTLC_SHARE=$SHARE"; CPD=true
else CV="$HV/*.v"; XD=; CPD="cp $HV/*.dat ."; SHARE=0; [ -n "$WTAG" ] && { W=${W}_$WTAG; mkdir -p $W; }; fi
[ "${ALU:-0}" = 1 ] && OPGD="$OPGD -DVTA_RQ_ACC"
docker exec -u ubuntu -w $W vivado2020-build bash -c "$S; cd $X && g++ -std=c++11 -O1 -w -I/tools/Xilinx/v2020.1/Vivado/2020.1/include $CF \
    -DVTA_SYSTOLIC -DVTA_ALU_MUL -DVTA_DWU -DVTA_GEMM_2CLK ${OPGD} src/vta.cc sim/g2sys_gen.cc -o $W/gen && cd $W && $CPD && \
  xvlog -sv $XD $CV $R/sa_pe.v $R/sa_array.v $R/sa_ctrl.v $R/sa_rmw.v $R/sa_dw.v $R/sa_pe_pk.v $R/sa_array_pk.v $R/gemm_sa.v $R/sa_uexp.v $R/gemm_2clk.v $R/gemm_2clka.v $R/gemm_2clk_bd.v \
    $T/tb_g2sys.sv \$XILINX_VIVADO/data/verilog/src/glbl.v > xvlog.log 2>&1 || { grep -E 'ERROR' xvlog.log | head -20; exit 1; }; \
  xelab -L unisims_ver -timescale 1ns/1ps -generic_top ASYNC=$A -generic_top LH=$LH -generic_top BN=${BN:-0} -generic_top K2=${K2:-0} -generic_top O2=${O2:-0} -generic_top PK=${PK:-0} -generic_top OPG=${OPG:-0} -generic_top BF=${BF:-0} tb_g2sys glbl -s tb > xelab.log 2>&1 || { grep -E 'ERROR' xelab.log | head -20; exit 1; }"
#### JO added (2026-12-18): PAR=1: the seeds at once (one xsim each in <dir>/s<seed> with its own copy of xsim.dir: two xsim -R of one
#### snapshot in one directory take each other's arguments), results printed at the end; WTAG=<tag>: work
#### dir <dir>_<tag> (several configurations at once)
if [ "${PAR:-0}" = 1 ]; then
  for s in $SEEDS; do
    mkdir -p $W/s$s
    docker exec -e UHALF=${UHALF:-0} -e NOBIAS=${NOBIAS:-$O2V} -e WCLIP=${PK:-0} -e ALU=${ALU:-0} -e HZ=${HZ:-17} -e SHARE=$SHARE -e POP=${POP:-0} -e PADS=${PADS:-0} -u ubuntu -w $W/s$s vivado2020-build bash -c "$S; rm -rf xsim.dir && cp -r ../xsim.dir . && ../gen . $s ${NG:-60} > ../gen_s$s.log && xsim tb -R -testplusarg dir=. -testplusarg tf=${TF:-1.798} -testplusarg ts=${TS:-2.5} -testplusarg ph=${PH:-0.$((s * 37 % 100))} > ../xsim_s$s.log 2>&1" &
  done
  wait
  for s in $SEEDS; do grep -E '^RESULT|^ERR|TIMEOUT' $W/xsim_s$s.log | head -6; done
  exit 0
fi
for s in $SEEDS; do
  mkdir -p $W/s$s
  docker exec -e UHALF=${UHALF:-0} -e NOBIAS=${NOBIAS:-$O2V} -e WCLIP=${PK:-0} -e ALU=${ALU:-0} -e HZ=${HZ:-17} -e SHARE=$SHARE -e POP=${POP:-0} -e PADS=${PADS:-0} -u ubuntu -w $W vivado2020-build bash -c "$S; ./gen s$s $s ${NG:-60} && xsim tb -R -testplusarg dir=s$s -testplusarg tf=${TF:-1.798} -testplusarg ts=${TS:-2.5} -testplusarg ph=${PH:-0.$((s * 37 % 100))} > xsim_s$s.log 2>&1"
  grep -E '^RESULT|^ERR|TIMEOUT' $W/xsim_s$s.log | head -12
done
