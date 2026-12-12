/*
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

/*!
 * \file vta.h
 * \brief Type definitions and prototype for VTA HLS design.
 */
#ifndef VTA_VTA_H_
#define VTA_VTA_H_

#include <ap_axi_sdata.h>
#include <ap_int.h>
#include <assert.h>
#include <hls_stream.h>

#include <vta/hw_spec.h>

/*!
* Define HLS stream depth
*/
#define PRAGMA_SUB(x) _Pragma (#x)
#define PRAGMA_HLS(x) PRAGMA_SUB(x)
#define STREAM_IN_DEPTH 8

/* \typedef bus_T memory bus datatype*/
typedef ap_uint<VTA_BUS_WIDTH> bus_T;

#ifdef VTA_SYSTOLIC
//#### JO added (2026-10-27, systolic Phase D, docs/evta_systolic_design.md §3, §4): one GEMM step for the RTL unit
//#### gemm_sa (rtl/gemm_sa.v): {first, last, reset, wgt, src, dst}, final addresses, dst in the low bits.
//#### first (Phase D board fix): first step of a GEMM instruction; gemm_sa refills the weight even if the address is
//#### unchanged, since a LOAD may have written new weights at the same address between two GEMM instructions.
//#### g2l, g2s (Phase D, speed): the GEMM instruction's dependence pushes, on its last step; gemm_sa pushes the tokens itself
//#### when that step is written, so a load waiting for its buffer does not wait for compute to see the done.
//#### Layout: {g2s, g2l, first, last, reset, wgt, src, dst}, bit VTA_SA_UOP_B = reset.
//#### bias (2026-11-04, bias reset): bit VTA_SA_UOP_B + 5, a reset step that writes acc[src] to acc[dst] (insn.bias_reset).
//#define VTA_SA_UOP_WIDTH (VTA_LOG_ACC_BUFF_DEPTH + VTA_LOG_INP_BUFF_DEPTH + VTA_LOG_WGT_BUFF_DEPTH + 2)
#define VTA_SA_UOP_B (VTA_LOG_ACC_BUFF_DEPTH + VTA_LOG_INP_BUFF_DEPTH + VTA_LOG_WGT_BUFF_DEPTH)
//#define VTA_SA_UOP_WIDTH (VTA_SA_UOP_B + 5)
//#### requantize (2026-11-04): bits VTA_SA_UOP_B + 6 .. + 29 = the instruction's {rq_hi, rq_lo, rq_shift, rq_round, rq_en}
//#### (VTA_SA_RQ), the int8 that sa_rmw.v writes to out
//#define VTA_SA_UOP_WIDTH (VTA_SA_UOP_B + 6)
#define VTA_SA_RQ (VTA_SA_UOP_B + 6)
//#### JO changed (2026-11-24, docs/evta_dw_unit.md 4): VTA_DWU (Makefile DWU=1): bit VTA_SA_DW = insn.dw_win, VTA_SA_DW + 1 = the
//#### uop's dw_emit (depthwise window mode, gemm_sa sa_dw.v); the TDATA width in bytes stays the same (72 single, 64 multi)
#ifdef VTA_SA_MX
//#### JO added (2026-12-01, docs/evta_fusion_gemm_design.md §10): Makefile GEMM=p2c2 (VTA_SA_MX): gemm_sa_mx (two pixels per DSP x
//#### two arrays). Bits VTA_SA_UOP_B + 30 / 31 (dw / emit) are 0, + 32 = pair (pixels (src, dst) and (src+1, dst+1)), + 33 = c1
//#### (array 0 only), then KS (acc entries from array 0's dst to array 1's) and WKO (wgt entries), per step.
#define VTA_SA_DW (VTA_SA_UOP_B + 30)
#define VTA_SA_PAIR (VTA_SA_UOP_B + 32)
#define VTA_SA_C1 (VTA_SA_UOP_B + 33)
#define VTA_SA_KS (VTA_SA_UOP_B + 34)
#define VTA_SA_WKO (VTA_SA_KS + VTA_LOG_ACC_BUFF_DEPTH)
#define VTA_SA_UOP_WIDTH (VTA_SA_WKO + VTA_LOG_WGT_BUFF_DEPTH)
#elif defined(VTA_DWU)
#define VTA_SA_DW (VTA_SA_UOP_B + 30)
#define VTA_SA_UOP_WIDTH (VTA_SA_UOP_B + 32)
#else
#define VTA_SA_UOP_WIDTH (VTA_SA_UOP_B + 30)
#endif
//#### JO changed (2026-12-03, docs/evta_gemm_2clk.md §6): sa_step_T = one gemm_sa step (was sa_uop_T); sa_uop_T = what compute
//#### sends on gemm_uop: a step, or with VTA_GEMM_2CLK (Makefile GEMM=2clk) one GEMM instruction for rtl/sa_uexp.v (the uop
//#### loops are expanded in RTL on the GEMM clock): the fields (vta.cc gemm_2clk_issue) {wfi, wfo, sfi, sfo, dfi, dfo, iter_in,
//#### iter_out, uop_end, uop_bgn} (uop_bgn in the low bits), then {g2s, g2l, dw, rq[23:0], bias_reset, reset}.
//#### JO changed (2026-12-12, docs/resnet50_optimization.md §5.17): VTA_OPG (Makefile OPG=1): + bit VTA_SA_PG = insn.out_page (the C
//#### model's out write at dst + VTA_ACC_BUFF_DEPTH); the out buffer is VTA_OUT_BUFF_DEPTH = 2 x VTA_ACC_BUFF_DEPTH entries
#ifdef VTA_OPG
#define VTA_SA_PG VTA_SA_UOP_WIDTH
#define VTA_OUT_BUFF_DEPTH (2 * VTA_ACC_BUFF_DEPTH)
#define VTA_OPG_BIT 1
#else
#define VTA_OUT_BUFF_DEPTH VTA_ACC_BUFF_DEPTH
#define VTA_OPG_BIT 0
#endif
//#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): VTA_BFOLD (Makefile BFOLD=1): + step bit VTA_SA_BF = insn.bias_add and
//#### VTA_SA_BADDR = bias_base + it_out (the C model reads acc there, in the half of dst, instead of acc[dst]); the instruction word
//#### to gemm_2clk carries {bias_base, bias_add} above the page
#ifdef VTA_BFOLD
#define VTA_SA_BF (VTA_SA_UOP_WIDTH + VTA_OPG_BIT)
#define VTA_SA_BADDR (VTA_SA_BF + 1)
#define VTA_BF_BITS (VTA_LOG_ACC_BUFF_DEPTH + 1)
#else
#define VTA_BF_BITS 0
#endif
typedef ap_uint<VTA_SA_UOP_WIDTH + VTA_OPG_BIT + VTA_BF_BITS> sa_step_T;
#ifdef VTA_GEMM_2CLK
#ifdef VTA_SA_MX
#error "VTA_GEMM_2CLK (GEMM=2clk) is for gemm_sa, not gemm_sa_mx"
#endif
#define VTA_SA_INSN_LOOPS (2 * VTA_LOG_UOP_BUFF_DEPTH + 1 + 2 * VTA_LOOP_ITER_WIDTH + 2 * VTA_LOG_ACC_BUFF_DEPTH + \
                           2 * VTA_LOG_INP_BUFF_DEPTH + 2 * VTA_LOG_WGT_BUFF_DEPTH)
//#define VTA_SA_INSN_WIDTH (VTA_SA_INSN_LOOPS + 29)
#define VTA_SA_INSN_WIDTH (VTA_SA_INSN_LOOPS + 29 + VTA_OPG_BIT + VTA_BF_BITS)   //#### JO (2026-12-12): + out_page (VTA_OPG), {bias_base, bias_add} (VTA_BFOLD)
typedef ap_uint<VTA_SA_INSN_WIDTH> sa_uop_T;
#else
typedef sa_step_T sa_uop_T;
#endif
#endif

/* \typedef uop_T Micro-op datatype*/
typedef ap_uint<VTA_UOP_WIDTH> uop_T;

/* \typedef inp_T Input datatype*/
typedef ap_int<VTA_INP_WIDTH> inp_T;

/* \typedef wgt_T Weight datatype*/
typedef ap_int<VTA_WGT_WIDTH> wgt_T;

/* \typedef out_T Output datatype*/
typedef ap_int<VTA_OUT_WIDTH> out_T;

/* \typedef acc_T Accumulator datatype*/
typedef ap_int<VTA_ACC_WIDTH> acc_T;

/* \typedef mul_T Multiplier output datatype*/
typedef ap_int<VTA_WGT_WIDTH+VTA_INP_WIDTH+1> mul_T;

/* \typedef sum_T GEMM accumulator datatype*/
typedef ap_int<VTA_WGT_WIDTH+VTA_INP_WIDTH+VTA_LOG_BLOCK_IN+1> sum_T;

/* \typedef uop_idx_T Micro-op SRAM index datatype*/
typedef ap_uint<VTA_LOG_UOP_BUFF_DEPTH+1> uop_idx_T;

/* \typedef inp_idx_T Input SRAM index datatype*/
typedef ap_uint<VTA_LOG_INP_BUFF_DEPTH+1> inp_idx_T;

/* \typedef wgt_idx_T Weight SRAM index datatype*/
typedef ap_uint<VTA_LOG_WGT_BUFF_DEPTH+1> wgt_idx_T;

/* \typedef acc_idx_T Accumulator SRAM index datatype*/
typedef ap_uint<VTA_LOG_ACC_BUFF_DEPTH+1> acc_idx_T;

/* \typedef opcode_T Opcode datatype*/
typedef ap_uint<VTA_OPCODE_BIT_WIDTH> opcode_T;

/* \typedef insn_T Instruction datatype*/
typedef ap_uint<VTA_INS_WIDTH> insn_T;

/* \typedef loop_T Loop bound datatype*/
typedef ap_uint<VTA_LOOP_ITER_WIDTH> loop_T;

/* \typedef memop_id_T Memory operation ID datatype*/
typedef ap_uint<VTA_MEMOP_ID_BIT_WIDTH> memop_id_T;

/* \typedef memop_sram_T Memory operation SRAM index datatype*/
typedef ap_uint<VTA_MEMOP_SRAM_ADDR_BIT_WIDTH> memop_sram_T;

/* \typedef memop_dram_T Memory operation DRAM index datatype*/
typedef ap_uint<VTA_MEMOP_DRAM_ADDR_BIT_WIDTH> memop_dram_T;

/* \typedef memop_size_T Memory operation range datatype*/
typedef ap_uint<VTA_MEMOP_SIZE_BIT_WIDTH> memop_size_T;

/* \typedef memop_stride_T Memory operation stride datatype*/
typedef ap_uint<VTA_MEMOP_STRIDE_BIT_WIDTH> memop_stride_T;

/* \typedef memop_pad_T Memory operation pad width datatype*/
typedef ap_uint<VTA_MEMOP_PAD_BIT_WIDTH> memop_pad_T;

/* \typedef aluop_opcode_T ALU operation opcode datatype*/
typedef ap_uint<VTA_ALU_OPCODE_BIT_WIDTH> aluop_opcode_T;

/* \typedef aluop_imm_T ALU operation immediate datatype*/
typedef ap_int<VTA_ALUOP_IMM_BIT_WIDTH> aluop_imm_T;

/* \typedef aluop_shr_arg_T ALU operation shift right immediate datatype*/
typedef ap_int<VTA_SHR_ARG_BIT_WIDTH> aluop_shr_arg_T;

/* \typedef aluop_mul_arg_T ALU operation multiply datatype*/
typedef ap_int<VTA_MUL_ARG_BIT_WIDTH> aluop_mul_arg_T;

/*!
* \brief Fetch module.
*   Reads in \a insn_count instructions via DMA and pushes them to the
*   appropriate load, gemm or store queue.
* \param insns Instruction data base address in DRAM. AXI-4 master port.
* \param insn_count Total instruction count. AXI-lite memory mapped register.
* \param load_queue Load instruction queue. AXI-stream FIFO.
* \param gemm_queue GEMM instruction queue. AXI-stream FIFO.
* \param store_queue Store instruction queue. AXI-stream FIFO.
*/
void fetch(
  uint32_t insn_count,
  volatile insn_T *insns,
  hls::stream<insn_T> &load_queue,
  hls::stream<insn_T> &gemm_queue,
  hls::stream<insn_T> &store_queue);

/*!
* \brief Load module.
*   Reads in load instructions from the load queue, and performs appropriate
*   DMA load operation to the \a wgt_mem and \a inp_mem SRAM buffers from DRAM.
*   Updates dependence queues accordingly.
* \param inputs Input data base address in DRAM. AXI-4 master port.
* \param weights Weight data base address in DRAM. AXI-4 master port.
* \param load_queue Load instruction queue. AXI-stream FIFO.
* \param g2l_dep_queue Dependence queue from GEMM to load stage.
*   AXI-stream FIFO.
* \param l2g_dep_queue Dependence queue from load to GEMM stage.
*   AXI-stream FIFO.
* \param inp_mem Local input SRAM buffer. Write only single port BRAM.
* \param wgt_mem Local weight SRAM buffer. Write only single port BRAM.
*/
void load(
  volatile bus_T *inputs,
  volatile bus_T *weights,
  hls::stream<insn_T> &load_queue,
  hls::stream<bool> &g2l_dep_queue,
  hls::stream<bool> &l2g_dep_queue,
  bus_T inp_mem[VTA_INP_BUFF_DEPTH][INP_MAT_AXI_RATIO],
  bus_T wgt_mem[VTA_WGT_BUFF_DEPTH][WGT_MAT_AXI_RATIO]);

/*!
* \brief Compute module.
*   Reads in GEMM instructions from the gemm queue, and performs appropriate
*   GEMM/ALU instructions. Reads in data from the \a wgt_mem and \a inp_mem,
*   and writes computation results into the \a out_mem. Updates dependence
*   queues accordingly.
* \param done Signal that indicates that VLA is done.  AXI-lite memory mapped
*   register.
* \param uops Micro-op data base address in DRAM. AXI-4 master port.
* \param biases Bias data base address in DRAM. AXI-4 master port.
* \param gemm_queue GEMM instruction queue. AXI-stream FIFO.
* \param l2g_dep_queue Dependence queue from load to gemm stage.
*   AXI-stream FIFO.
* \param s2g_dep_queue Dependence queue from store to gemm stage.
*   AXI-stream FIFO.
* \param g2l_dep_queue Dependence queue from gemm to load stage.
*   AXI-stream FIFO.
* \param g2s_dep_queue Dependence queue from gemm to store stage.
*   AXI-stream FIFO.
* \param inp_mem Local input SRAM buffer. Read only single port BRAM.
* \param wgt_mem Local weight SRAM buffer. Read only single port BRAM.
* \param out_mem Local output SRAM buffer. Write only single port BRAM.
*/
void compute(
  volatile uint32_t &done,
  volatile uop_T *uops,
  volatile bus_T *biases,
  hls::stream<insn_T> &gemm_queue,
  hls::stream<bool> &l2g_dep_queue,
  hls::stream<bool> &s2g_dep_queue,
  hls::stream<bool> &g2l_dep_queue,
  hls::stream<bool> &g2s_dep_queue,
  bus_T inp_mem[VTA_INP_BUFF_DEPTH][INP_MAT_AXI_RATIO],
  bus_T wgt_mem[VTA_WGT_BUFF_DEPTH][WGT_MAT_AXI_RATIO],
  bus_T out_mem[VTA_OUT_BUFF_DEPTH][OUT_MAT_AXI_RATIO]
//#### JO added (2026-10-27, systolic Phase D): acc_mem outside compute (BD BRAM shared with gemm_sa), uop / done streams
#ifdef VTA_SYSTOLIC
  , bus_T acc_mem[VTA_ACC_BUFF_DEPTH][ACC_MAT_AXI_RATIO],
  hls::stream<sa_uop_T> &gemm_uop,
  hls::stream<bool> &gemm_done
#endif
//#### JO added (2026-12-03, VTA_GEMM_2CLK): the uop memory in gemm_2clk (rtl/gemm_2clk.v), written by every uop LOAD as uop_mem
#ifdef VTA_GEMM_2CLK
  , uop_T uop_ext[VTA_UOP_BUFF_DEPTH]
#endif
//#### JO added: profiling counters (CONTROL_BUS 0x50/0x60/0x70), only with -DVTA_HW_PROFILE
#ifdef VTA_HW_PROFILE
  , uint32_t &load_count,
  uint32_t &gemm_count,
  uint32_t &alu_count
#endif
  );

/*!
* \brief Store module.
*   Reads in store instructions from the store queue, and performs appropriate
*   store instructions from the output buffer in SRAM to DRAM. Updates dependence
*   queues accordingly.
* \param outputs Output data base address in DRAM. AXI-4 master port.
* \param store_queue Store instruction queue. AXI-stream FIFO.
* \param g2s_dep_queue Dependence queue from gemm to store stage.
*   AXI-stream FIFO.
* \param s2g_dep_queue Dependence queue from store to gemm stage.
*   AXI-stream FIFO.
* \param out_mem Local output SRAM buffer. Read only single port BRAM.
*/
void store(
  volatile bus_T *outputs,
  hls::stream<insn_T> &store_queue,
  hls::stream<bool> &g2s_dep_queue,
  hls::stream<bool> &s2g_dep_queue,
  bus_T out_mem[VTA_OUT_BUFF_DEPTH][OUT_MAT_AXI_RATIO]);

/*!
* \brief VTA wrapper for simulation purpose only.
*   Orchestrates dataflow execution of the fetch, load, GEMM and store stages.
* \param insn_count Total instruction count. AXI-lite memory mapped register.
* \param insns Instruction data base address in DRAM. AXI-4 master port.
* \param uops Micro-op data base address in DRAM. AXI-4 master port.
* \param inputs Input data base address in DRAM. AXI-4 master port.
* \param weights Weight data base address in DRAM. AXI-4 master port.
* \param biases Bias data base address in DRAM. AXI-4 master port.
* \param outputs Output data base address in DRAM. AXI-4 master port.
*/
void vta(
  uint32_t insn_count,
  volatile insn_T *insns,
  volatile uop_T *uops,
  volatile bus_T *inputs,
  volatile bus_T *weights,
  volatile bus_T *biases,
  volatile bus_T *outputs);

#endif  // VTA_VTA_H_
