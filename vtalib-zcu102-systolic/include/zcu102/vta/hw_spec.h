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
 * \file hw_spec.h
 * \brief Preprocessor definitions for VTA HLS design and runtime.
 */

#ifndef VTA_HW_SPEC_H_
#define VTA_HW_SPEC_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#define VTA_BUFFER_NTIMES (1)

/*! Memory bus width */
#define VTA_BUS_WIDTH (1 << VTA_LOG_BUS_WIDTH)

/*! log2 of instruction data type width */
#define VTA_LOG_INS_WIDTH 8
/*! Instruction data type width */
#define VTA_INS_WIDTH (1 << VTA_LOG_INS_WIDTH)
/*! log2 of micro op data type width */
#define VTA_LOG_UOP_WIDTH 6
/*! Micro Op data type width */
#define VTA_UOP_WIDTH (1 << VTA_LOG_UOP_WIDTH)
/*! Weight data type width */
#define VTA_WGT_WIDTH (1 << VTA_LOG_WGT_WIDTH)
/*! Input data type width */
#define VTA_INP_WIDTH (1 << VTA_LOG_INP_WIDTH)
/*! Output data type width */
#define VTA_OUT_WIDTH (1 << VTA_LOG_OUT_WIDTH)
/*! Accumulator data type width */
#define VTA_ACC_WIDTH (1 << VTA_LOG_ACC_WIDTH)

/*! Batch size (corresponds to A in (A,B)x(B,C) mat mult)*/
#define VTA_BATCH (1 << VTA_LOG_BATCH)
/*! Blocking factor of inner most loop (corresponds to B in (A,B)x(B,C) mat mult) */
#define VTA_BLOCK_IN (1 << VTA_LOG_BLOCK_IN)
/*! Blocking factor of the outer loop (corresponds to C in (A,B)x(B,C) mat mult) */
#define VTA_BLOCK_OUT (1 << VTA_LOG_BLOCK_OUT)

/*! On-chip micro-op buffer size in B */
#define VTA_UOP_BUFF_SIZE (1 << VTA_LOG_UOP_BUFF_SIZE)
/*! On-chip weight buffer size in B */
#define VTA_WGT_BUFF_SIZE (1 << VTA_LOG_WGT_BUFF_SIZE)
/*! On-chip activation buffer size in B */
#define VTA_INP_BUFF_SIZE (1 << VTA_LOG_INP_BUFF_SIZE)
/*! On-chip accumulator buffer size in B */
#define VTA_ACC_BUFF_SIZE (1 << VTA_LOG_ACC_BUFF_SIZE)

/*! Input vector size in bits */
#define VTA_INP_MATRIX_WIDTH (VTA_INP_WIDTH * VTA_BATCH * VTA_BLOCK_IN)
/*! Weight vector size in bits */
#define VTA_WGT_MATRIX_WIDTH (VTA_WGT_WIDTH * VTA_BLOCK_OUT * VTA_BLOCK_IN)
/*! Accumulator vector size in bits */
#define VTA_ACC_MATRIX_WIDTH (VTA_ACC_WIDTH * VTA_BATCH * VTA_BLOCK_OUT)
/*! Output vector size in bits */
#define VTA_OUT_MATRIX_WIDTH (VTA_OUT_WIDTH * VTA_BATCH * VTA_BLOCK_OUT)

/*! Ratio between input matrix size and axi width */
#define INP_MAT_AXI_RATIO (VTA_INP_MATRIX_WIDTH / VTA_BUS_WIDTH)
/*! Ratio between weight matrix size and axi width */
#define WGT_MAT_AXI_RATIO (VTA_WGT_MATRIX_WIDTH / VTA_BUS_WIDTH)
/*! Ratio between accumulator matrix size and axi width */
#define ACC_MAT_AXI_RATIO (VTA_ACC_MATRIX_WIDTH / VTA_BUS_WIDTH)
/*! Ratio between output matrix size and axi width */
#define OUT_MAT_AXI_RATIO (VTA_OUT_MATRIX_WIDTH / VTA_BUS_WIDTH)

/*! Size of instruction buffer element in B */
#define VTA_INS_ELEM_BYTES (VTA_INS_WIDTH / 8)
/*! Size of uop buffer element in B*/
#define VTA_UOP_ELEM_BYTES (VTA_UOP_WIDTH / 8)
/*! Size of activation buffer element in B*/
#define VTA_INP_ELEM_BYTES (VTA_INP_MATRIX_WIDTH / 8)
/*! Size of weight buffer element in B*/
#define VTA_WGT_ELEM_BYTES (VTA_WGT_MATRIX_WIDTH / 8)
/*! Size of accumulator buffer element in B*/
#define VTA_ACC_ELEM_BYTES (VTA_ACC_MATRIX_WIDTH / 8)
/*! Size of output buffer element in B*/
#define VTA_OUT_ELEM_BYTES (VTA_OUT_MATRIX_WIDTH / 8)

/*! On-chip micro-op buffer depth */
#define VTA_UOP_BUFF_DEPTH (VTA_UOP_BUFF_SIZE / VTA_UOP_ELEM_BYTES)
/*! log2 of on-chip micro-op buffer depth */
#define VTA_LOG_UOP_BUFF_DEPTH (VTA_LOG_UOP_BUFF_SIZE - VTA_LOG_UOP_WIDTH + 3)
// ! \brief On-chip weight buffer depth
#define VTA_WGT_BUFF_DEPTH (VTA_WGT_BUFF_SIZE / VTA_WGT_ELEM_BYTES * VTA_BUFFER_NTIMES)
/*! log2 of weight micro-op buffer depth */
#define VTA_LOG_WGT_BUFF_DEPTH \
    (VTA_LOG_WGT_BUFF_SIZE - VTA_LOG_BLOCK_OUT - VTA_LOG_BLOCK_IN - VTA_LOG_WGT_WIDTH + 3)
/*! On-chip activation buffer depth */
#define VTA_INP_BUFF_DEPTH (VTA_INP_BUFF_SIZE / VTA_INP_ELEM_BYTES * VTA_BUFFER_NTIMES)
/*! log2 of activation micro-op buffer depth */
#define VTA_LOG_INP_BUFF_DEPTH \
    (VTA_LOG_INP_BUFF_SIZE - VTA_LOG_BATCH - VTA_LOG_BLOCK_IN - VTA_LOG_INP_WIDTH + 3)
/*! On-chip accumulator buffer depth */
#define VTA_ACC_BUFF_DEPTH (VTA_ACC_BUFF_SIZE / VTA_ACC_ELEM_BYTES * VTA_BUFFER_NTIMES)
/*! log2 of on-chip accumulator buffer depth */
#define VTA_LOG_ACC_BUFF_DEPTH \
    (VTA_LOG_ACC_BUFF_SIZE - VTA_LOG_BATCH - VTA_LOG_BLOCK_OUT - VTA_LOG_ACC_WIDTH + 3)

/*! Instruction opcode field bitwidth */
#define VTA_OPCODE_BIT_WIDTH 3
/*! ALU opcode field bitwidth */
//#### JO changed to match EVTA bitstream zcu102_1x16_i8w8a32_16_16_19_18 (alu opcode 2bit)
//#define VTA_ALU_OPCODE_BIT_WIDTH 3
//#### JO changed: overridable per bitstream (-DVTA_ALU_OPCODE_BIT_WIDTH=3); default 2 = zcu102_1x16_*_16_16_19_18
#ifndef VTA_ALU_OPCODE_BIT_WIDTH
#define VTA_ALU_OPCODE_BIT_WIDTH 2
#endif

/*! Opcode: load encoding */
#define VTA_OPCODE_LOAD 0
/*! Opcode: store encoding */
#define VTA_OPCODE_STORE 1
/*! Opcode: GEMM encoding */
#define VTA_OPCODE_GEMM 2
/*! Opcode: finish encoding */
#define VTA_OPCODE_FINISH 3
/*! Opcode: ALU encoding */
#define VTA_OPCODE_ALU 4
/*! Opcode: XP GEMM encoding */
#define VTA_OPCODE_XP_GEMM 5

/*! ALU opcode: unary min op */
#define VTA_ALU_OPCODE_MIN 0
/*! ALU opcode: unary max op */
#define VTA_ALU_OPCODE_MAX 1
/*! ALU opcode: binary add op */
#define VTA_ALU_OPCODE_ADD 2
/*! ALU opcode: shift right by immediate op */
#define VTA_ALU_OPCODE_SHR 3
/*! ALU opcode: binary mul op */
#define VTA_ALU_OPCODE_MUL 4
//#### JO added (2026-11-11, ALU extension, docs/evta_isa_ext.md 8.2): the extended operation numbers
//#### (alu_op_ext << 2 | alu_opcode, 4 bits); 0-3 are MIN / MAX / ADD / SHR as above. src = imm or acc[src].
#define VTA_ALU_OP_EXT_BIT_WIDTH 2
#define VTA_ALUX_MUL 4     /* dst = dst * (int16) src                                         */
#define VTA_ALUX_SUB 5     /* dst = dst - src                                                  */
#define VTA_ALUX_CPY 6     /* dst = src                                                        */
#define VTA_ALUX_LUT 7     /* dst = T[dst & 255], imm bit 0: 1 sign-extends the 8-bit entry    */
#define VTA_ALUX_LUTSET 8  /* T[16 * (imm + step) + lane] = src[lane] & 255                    */
#define VTA_ALUX_RSUM 9    /* dst[every lane] = sum of the lanes of src                        */
#define VTA_ALUX_RMAX 10   /* dst[every lane] = max of the lanes of src                        */
#define VTA_ALUX_CLZ 11    /* dst = leading zeros of (uint32) dst, 32 for 0                    */
//#### JO added (2026-11-15, docs/evta_isa_ext.md 8.14): fused operations (LayerNorm / softmax per-element chains)
#define VTA_ALUX_MADD 12   /* dst = dst * (int16) imm + acc[src] (src always read)             */
#define VTA_ALUX_MULSHR 13 /* dst = (dst * (int16) acc[src], low 32 bits) >> (imm & 31)        */
#define VTA_ALUX_SHRV 14   /* dst = dst >> k, k = src clamped to -32..31 (negative = left)     */
#define VTA_ALUX_SHRR 15   /* as SHRV, rounding: k > 0: (dst + 2^(k-1)) >> k                   */
//#### JO added (2026-11-15, docs/evta_isa_ext.md 8.15): operations 16-31 set alu_op_ext2 (a pad bit; bitstreams "_alux3")
#define VTA_ALUX_SQACC 16  /* dst = dst + (int16) acc[src] * (int16) acc[src] (src always read)   */
#define VTA_ALUX_LUTC 17   /* dst = T[dst clamped to 0..255], imm bit 0 sign-extends            */
//#define VTA_ALU_FULL_OP(insn) ((int)((insn).alu_op_ext << VTA_ALU_OPCODE_BIT_WIDTH | (insn).alu_opcode))
#define VTA_ALU_FULL_OP(insn) \
  ((int)((insn).alu_op_ext2 << 4 | (insn).alu_op_ext << VTA_ALU_OPCODE_BIT_WIDTH | (insn).alu_opcode))


/*! Memory type field bitwidth */
//#### JO changed to match EVTA bitstream zcu102_1x16_i8w8a32_16_16_19_18 (memop id 2bit)
//#define VTA_MEMOP_ID_BIT_WIDTH 3
//#### JO changed: overridable per bitstream (-DVTA_MEMOP_ID_BIT_WIDTH=3); default 2 = zcu102_1x16_*_16_16_19_18
#ifndef VTA_MEMOP_ID_BIT_WIDTH
#define VTA_MEMOP_ID_BIT_WIDTH 2
#endif
/*! Load/Store Instruction: DRAM address width*/
#define VTA_MEMOP_SRAM_ADDR_BIT_WIDTH 16
/*! Load/Store Instruction: DRAM address width*/
#define VTA_MEMOP_DRAM_ADDR_BIT_WIDTH 32
/*! Load/Store Instruction: transfer size width*/
#define VTA_MEMOP_SIZE_BIT_WIDTH 16
/*! Load/Store Instruction: stride size width*/
#define VTA_MEMOP_STRIDE_BIT_WIDTH 16
/*! Load/Store Instruction: padding width*/
#define VTA_MEMOP_PAD_BIT_WIDTH 4
/*! Load/Store Instruction: padding value encoding width*/
#define VTA_MEMOP_PAD_VAL_BIT_WIDTH 2
/*! GEMM/ALU Instruction: loop max iter bits */
#define VTA_LOOP_ITER_WIDTH 14
/*! ALU Instruction: immediate bitwidth*/
#define VTA_ALUOP_IMM_BIT_WIDTH 16
/*! ALU Instruction: shift arg bitwidth*/
#define VTA_SHR_ARG_BIT_WIDTH (VTA_LOG_ACC_WIDTH)
/*! ALU Instruction: multiply arg bitwidth*/
#define VTA_MUL_ARG_BIT_WIDTH 8

/*! Mem ID constant: uop memory */
#define VTA_MEM_ID_UOP 0
/*! Mem ID constant: weight memory */
#define VTA_MEM_ID_WGT 1
/*! Mem ID constant: input memory */
#define VTA_MEM_ID_INP 2
/*! Mem ID constant: accumulator/bias memory */
#define VTA_MEM_ID_ACC 3
/*! Mem ID constant: output store buffer */
#define VTA_MEM_ID_OUT 4
/*! Mem ID constant: sram move */
#define VTA_MEM_ID_MOVE 5


/*! GEMM Micro-op start position of the acc_idx field */
#define VTA_UOP_GEM_0_0 0
/*! GEMM Micro-op end position of the acc_idx field */
#define VTA_UOP_GEM_0_1 (VTA_UOP_GEM_0_0 + VTA_LOG_ACC_BUFF_DEPTH - 1)
/*! GEMM Micro-op start position of the inp_idx field */
#define VTA_UOP_GEM_1_0 (VTA_UOP_GEM_0_1 + 1)
/*! GEMM Micro-op end position of the inp_idx field */
#define VTA_UOP_GEM_1_1 (VTA_UOP_GEM_1_0 + VTA_LOG_INP_BUFF_DEPTH - 1)
/*! GEMM Micro-op start position of the wgt_idx field */
#define VTA_UOP_GEM_2_0 (VTA_UOP_GEM_1_1 + 1)
/*! GEMM Micro-op end position of the wgt_idx field */
#define VTA_UOP_GEM_2_1 (VTA_UOP_GEM_2_0 + VTA_LOG_WGT_BUFF_DEPTH - 1)

/*! GEMM Micro-op start position of the acc_idx field */
#define VTA_UOP_ALU_0_0 0
/*! GEMM Micro-op end position of the acc_idx field */
#define VTA_UOP_ALU_0_1 (VTA_UOP_ALU_0_0 + VTA_LOG_ACC_BUFF_DEPTH - 1)
/*! GEMM Micro-op start position of the inp_idx field */
#define VTA_UOP_ALU_1_0 (VTA_UOP_ALU_0_1 + 1)
/*! GEMM Micro-op end position of the inp_idx field */
#define VTA_UOP_ALU_1_1 (VTA_UOP_ALU_1_0 + VTA_LOG_INP_BUFF_DEPTH - 1)

/*! \brief VTA generic instruction */
typedef struct {
  /*! \brief The instruction opcode */
  uint64_t opcode         : VTA_OPCODE_BIT_WIDTH;
  /*! \brief Unused in this instruction */
  uint64_t pop_prev_dep   : 1;
  /*! \brief Pop dependence token from GEMM stage */
  uint64_t pop_next_dep   : 1;
  /*! \brief Unused in this instruction */
  uint64_t push_prev_dep  : 1;
  /*! \brief Push dependence token to GEMM stage */
  uint64_t push_next_dep  : 1;
  /*! \brief Padding */
  uint64_t pad_0          : 64 - VTA_OPCODE_BIT_WIDTH - 4;
  /*! \brief Padding */
  uint64_t pad_1          : 64;
  uint64_t pad_2          : 64;
  uint64_t pad_3          : 64;
} VTAGenericInsn;

/*! \brief VTA load/store instruction
*   Load/store instruction can describe a 2D strided access pattern
*   with padding, which can be useful to perform spatial padding
*   on the fly on a tensor on which to perform 2D convolution.
*   For instance if we try to load a 4x4 spatial tile from a 16x16
*   matrix with padding of size 1 on all dimensions:
*   y_size = 4, x_size = 4, x_stride = 16, y_pad_0 = 1, y_pad_1 = 1,
*   x_pad_0 = 1, x_pad_1 = 1.
*/
typedef struct {
  /*! \brief The instruction opcode */
  uint64_t opcode         : VTA_OPCODE_BIT_WIDTH;
  /*! \brief Unused in this instruction */
  uint64_t pop_prev_dep   : 1;
  /*! \brief Pop dependence token from GEMM stage */
  uint64_t pop_next_dep   : 1;
  /*! \brief Unused in this instruction */
  uint64_t push_prev_dep  : 1;
  /*! \brief Push dependence token to GEMM stage */
  uint64_t push_next_dep  : 1;
  /*! \brief Source/destination SRAM for store/load instruction */
  uint64_t memory_type    : VTA_MEMOP_ID_BIT_WIDTH;
  /*! \brief SRAM base address (pointer to memory elem type) */
  uint64_t sram_base      : VTA_MEMOP_SRAM_ADDR_BIT_WIDTH;
  /*! \brief DRAM base address (pointer to memory elem type) */
  uint64_t dram_base      : VTA_MEMOP_DRAM_ADDR_BIT_WIDTH;
  /*! \brief 2D access pattern: y-size */
  uint64_t y_size         : VTA_MEMOP_SIZE_BIT_WIDTH;
  /*! \brief 2D access pattern: x-size (in terms of memory elements) */
  uint64_t x_size         : VTA_MEMOP_SIZE_BIT_WIDTH;
  /*! \brief 2D access pattern: x-stride (in terms of memory elements) */
  uint64_t x_stride       : VTA_MEMOP_STRIDE_BIT_WIDTH;
  /*! \brief 2D access pattern: start padding along y dimension */
  uint64_t y_pad_0        : VTA_MEMOP_PAD_BIT_WIDTH;
  /*! \brief 2D access pattern: end padding along y dimension */
  uint64_t y_pad_1        : VTA_MEMOP_PAD_BIT_WIDTH;
  /*! \brief 2D access pattern: start padding along x dimension */
  uint64_t x_pad_0        : VTA_MEMOP_PAD_BIT_WIDTH;
  /*! \brief 2D access pattern: end padding along x dimension */
  uint64_t x_pad_1        : VTA_MEMOP_PAD_BIT_WIDTH;
  uint64_t pad_0          : 32;
  //#### JO added (2026-12-13, "_sp", store_dma.v POOL): the max pool of a STORE (bits [191:160], the hole before pad_1):
  //#### tile width [7:0], height [15:8], k3 [16], halo column [17], halo row [18], enable [31] (VTASetStorePool)
  uint64_t spool          : 32;
  uint64_t pad_1          : 64;
} VTAMemInsn;

/*! \brief VTA GEMM instruction
*   GEMM instruction is implemented by executing a sequence of micro-operations
*   that is read in the local micro-op memory, delimited by \a uop_bgn and
*   \a uop_end. For improved storage-efficiency, the micro-operations can be
*   executed in a 2-level nested loop as follows:
*   \code{.cpp}
*     for (i = 0; i < iter_out; i++) {
*       for (j = 0; j < iter_in; j++) {
*         for (k = uop_bgn; k < uop_end; k++) {
*           // Read micro op
*           uop_T uop = uop_mem[k];
*           // Read in memory indices
*           acc_idx_T acc_idx = uop.dst_idx;
*           inp_idx_T inp_idx = uop.inp_idx;
*           wgt_idx_T wgt_idx = uop.wgt_idx;
*           // Update those indices with the following affine functions
*           acc_idx += iter_in * dst_factor_in + iter_out * dst_factor_out;
*           inp_idx += iter_in * src_factor_in + iter_out * src_factor_out;
*           wgt_idx += iter_in * wgt_factor_in + iter_out * wgt_factor_out;
*           // Perform GEMM operation
*           acc_mem[acc_idx] += dot(inp_mem[inp_idx], wgt[wgt_idx]);
*         }
*       }
*     }
*   \endcode
*
*/
typedef struct {
  /*! \brief The instruction opcode */
  uint64_t opcode         : VTA_OPCODE_BIT_WIDTH;
  /*! \brief Pop dependence token from load stage */
  uint64_t pop_prev_dep   : 1;
  /*! \brief Pop dependence token from store stage */
  uint64_t pop_next_dep   : 1;
  /*! \brief Push dependence token to load stage */
  uint64_t push_prev_dep  : 1;
  /*! \brief Push dependence token to store stage */
  uint64_t push_next_dep  : 1;
  /*! \brief Reset register */
  uint64_t reset_reg      : 1;
  /*! \brief Micro-op begin address */
  uint64_t uop_bgn        : VTA_LOG_UOP_BUFF_DEPTH;
  /*! \brief Micro-op end address */
  uint64_t uop_end        : VTA_LOG_UOP_BUFF_DEPTH + 1;
  /*! \brief Iterations in the outer uop execution loop */
  uint64_t iter_out       : VTA_LOOP_ITER_WIDTH;
  /*! \brief Iterations in the inner uop execution loop */
  uint64_t iter_in        : VTA_LOOP_ITER_WIDTH;
  /*! \brief Outer loop accumulator memory index factor */
  uint64_t dst_factor_out : VTA_LOG_ACC_BUFF_DEPTH;
  /*! \brief Inner loop accumulator memory index factor */
  uint64_t dst_factor_in  : VTA_LOG_ACC_BUFF_DEPTH;
  /*! \brief Outer loop input memory index factor */
  uint64_t src_factor_out : VTA_LOG_INP_BUFF_DEPTH;
  /*! \brief Inner loop input memory index factor */
  uint64_t src_factor_in  : VTA_LOG_INP_BUFF_DEPTH;
  /*! \brief Outer loop weight memory index factor */
  uint64_t wgt_factor_out : VTA_LOG_WGT_BUFF_DEPTH;
  /*! \brief Inner loop weight memory index factor */
  uint64_t wgt_factor_in  : VTA_LOG_WGT_BUFF_DEPTH;
  uint64_t gemm_from_output : 1;
  //#### JO changed (2026-11-04, bias reset): with reset_reg, acc[dst] = acc[src] instead of 0 (the src operand addresses
  //#### acc, where the bias was LOADed); systolic bitstreams with "bias" in the name (gemm_sa sa_rmw.v)
  //uint64_t pad_0          : 32;
  uint64_t bias_reset     : 1;
  //#### JO changed (2026-11-04, requantize): the int8 written to out by every step of this instruction is
  //#### clip((acc + round) >> rq_shift, rq_lo, rq_hi) instead of the low 8 bits of acc (VTARequant, systolic bitstreams
  //#### with "rq" in the name: gemm_sa sa_rmw.v, vta.cc alu()); rq_round 0 none, 1 + 2^(shift-1), 2 + 2^(shift-1) - (acc < 0)
  //#### (half away from zero); acc itself is not changed
  //uint64_t pad_0          : 31;
  uint64_t rq_en          : 1;
  uint64_t rq_round       : 2;
  uint64_t rq_shift       : 5;
  int64_t  rq_lo          : 8;
  int64_t  rq_hi          : 8;
  //#### JO changed (2026-11-11, ALU extension): lut_en as VTAAluInsn (GELU on the GEMM output; "alux" bitstreams)
  //uint64_t pad_0          : 7;
  uint64_t lut_en         : 1;
  //#### JO changed (2026-11-24, docs/evta_dw_unit.md 3): dw_win: the steps run in depthwise window mode (bitstreams "_dw"):
  //#### win = {win1, win2, inp[src]}; a step whose uop has bit VTA_UOP_DW_EMIT adds sum_k w[wgt][j][k] * win_k[j] to acc[dst][j]
  //uint64_t pad_0          : 6;
  uint64_t dw_win         : 1;
  //#### JO changed (2026-12-12, docs/resnet50_optimization.md §5.17): out_page: the int8 of every step goes to out entry dst + out_page
  //#### x VTA_ACC_BUFF_DEPTH (bitstreams "_opg": the out halves have two pages; the STORE reads them at that entry); acc unchanged
  //uint64_t pad_0          : 5;
  uint64_t out_page       : 1;
  //#### JO changed (2026-12-12, docs/resnet50_optimization.md §5.18): bias_add: every step of this (not reset) instruction adds its
  //#### row to acc[bias_base + it_out] (in the acc half it writes) instead of acc[dst], i.e. starts from the bias (bitstreams "_bf");
  //#### the first input block's GEMM of a 1 x 1 conv takes the bias reset's place
  //uint64_t pad_0          : 4;
  //uint64_t pad_1          : 64;
  uint64_t bias_add       : 1;
  uint64_t pad_0          : 3;
  uint64_t bias_base      : VTA_LOG_ACC_BUFF_DEPTH;
  uint64_t pad_1          : 64 - VTA_LOG_ACC_BUFF_DEPTH;
} VTAGemInsn;

typedef struct {
  /*! \brief The instruction opcode */
  uint64_t opcode         : VTA_OPCODE_BIT_WIDTH;
  /*! \brief Pop dependence token from load stage */
  uint64_t pop_prev_dep   : 1;
  /*! \brief Pop dependence token from store stage */
  uint64_t pop_next_dep   : 1;
  /*! \brief Push dependence token to load stage */
  uint64_t push_prev_dep  : 1;
  /*! \brief Push dependence token to store stage */
  uint64_t push_next_dep  : 1;
  /*! \brief Reset register */
  uint64_t reset_reg      : 1;
  /*! \brief Micro-op begin address */
  uint64_t uop_bgn        : VTA_LOG_UOP_BUFF_DEPTH;
  /*! \brief Micro-op end address */
  uint64_t uop_end        : VTA_LOG_UOP_BUFF_DEPTH + 1;
  /*! \brief Iterations in the outer uop execution loop */
  uint64_t iter_out       : VTA_LOOP_ITER_WIDTH;
  /*! \brief Iterations in the inner uop execution loop */
  uint64_t iter_in        : VTA_LOOP_ITER_WIDTH;
  /*! \brief Outer loop accumulator memory index factor */
  uint64_t dst_factor_out : VTA_LOG_ACC_BUFF_DEPTH;
  /*! \brief Inner loop accumulator memory index factor */
  uint64_t dst_factor_in  : VTA_LOG_ACC_BUFF_DEPTH;
  /*! \brief Outer loop input memory index factor */
  uint64_t src_factor_out : VTA_LOG_INP_BUFF_DEPTH;
  /*! \brief Inner loop input memory index factor */
  uint64_t src_factor_in  : VTA_LOG_INP_BUFF_DEPTH;
  /*! \brief Outer loop weight memory index factor */
  uint64_t wgt_factor_out : VTA_LOG_WGT_BUFF_DEPTH;
  /*! \brief Inner loop weight memory index factor */
  uint64_t wgt_factor_in  : VTA_LOG_WGT_BUFF_DEPTH;
  uint64_t gemm_from_output : 1;
  uint64_t pad_0          : 32;
  uint64_t pad_1          : 64;
} VTAXPGemInsn;


/*! \brief VTA ALU instruction
*   ALU instruction is implemented by executing a sequence of micro-operations
*   that is read in the local micro-op memory, delimited by \a uop_bgn and
*   \a uop_end. For improved storage-efficiency, the micro-operations can be
*   executed in a 2-level nested loop as follows:
*   \code{.cpp}
*     for (i = 0; i < iter_out; i++) {
*       for (j = 0; j < iter_in; j++) {
*         for (k = uop_bgn; k < uop_end; k++) {
*           // Read micro op
*           uop_T uop = uop_mem[k];
*           // Read in memory indices
*           acc_idx_T dst_idx = uop.dst_idx;
*           inp_idx_T src_idx = uop.inp_idx;
*           // Update those indices with the following affine functions
*           dst_idx += iter_in * dst_factor_in + iter_out * dst_factor_out;
*           src_idx += iter_in * src_factor_in + iter_out * src_factor_out;
*           // Perform ALU operation
*           if (use_imm) {
*             acc_mem[dst_idx] = alu_op(alu_opcode, acc_mem[dst_idx], imm);
*           } else {
*             acc_mem[dst_idx] = alu_op(alu_opcode, acc_mem[dst_idx], acc_mem[src_idx]);
*           }
*         }
*       }
*     }
*   \endcode
*
*/
typedef struct {
  /*! \brief The instruction opcode */
  uint64_t opcode         : VTA_OPCODE_BIT_WIDTH;
  /*! \brief Pop dependence token from load stage */
  uint64_t pop_prev_dep   : 1;
  /*! \brief Pop dependence token from store stage */
  uint64_t pop_next_dep   : 1;
  /*! \brief Push dependence token to load stage */
  uint64_t push_prev_dep  : 1;
  /*! \brief Push dependence token to store stage */
  uint64_t push_next_dep  : 1;
  /*! \brief Reset register */
  uint64_t reset_reg      : 1;
  /*! \brief Micro-op begin address */
  uint64_t uop_bgn        : VTA_LOG_UOP_BUFF_DEPTH;
  /*! \brief Micro-op end address */
  uint64_t uop_end        : VTA_LOG_UOP_BUFF_DEPTH + 1;
  /*! \brief Iterations in the outer uop execution loop */
  uint64_t iter_out       : VTA_LOOP_ITER_WIDTH;
  /*! \brief Iterations in the inner uop execution loop */
  uint64_t iter_in        : VTA_LOOP_ITER_WIDTH;
  /*! \brief Outer loop accumulator memory destination index factor */
  uint64_t dst_factor_out : VTA_LOG_ACC_BUFF_DEPTH;
  /*! \brief Inner loop accumulator memory destination index factor */
  uint64_t dst_factor_in  : VTA_LOG_ACC_BUFF_DEPTH;
  /*! \brief Outer loop accumulator memory source index factor */
  uint64_t src_factor_out : VTA_LOG_INP_BUFF_DEPTH;
  /*! \brief Inner loop accumulator memory source index factor */
  uint64_t src_factor_in  : VTA_LOG_INP_BUFF_DEPTH;
  /*! \brief ALU opcode */
  uint64_t alu_opcode     : VTA_ALU_OPCODE_BIT_WIDTH;
  /*! \brief Use immediate is true */
  uint64_t use_imm        : 1;
  /*! \brief Immediate value: allow negative value */
  int64_t imm            : VTA_ALUOP_IMM_BIT_WIDTH;
  //#### JO changed (2026-11-04, requantize): as VTAGemInsn rq_* (the int8 written to out)
  //uint64_t pad_0          : 32;
  uint64_t rq_en          : 1;
  uint64_t rq_round       : 2;
  uint64_t rq_shift       : 5;
  int64_t  rq_lo          : 8;
  int64_t  rq_hi          : 8;
  //#### JO changed (2026-11-11, ALU extension, docs/evta_isa_ext.md 8): the operation is alu_op_ext << 2 | alu_opcode
  //#### (VTA_ALUX_*; 0 = alu_opcode as before, so old instructions with zeroed pads are unchanged); lut_en: the int8
  //#### written to out goes through the LUT (after rq). Only bitstreams with "alux" in the name read these bits.
  //uint64_t pad_0          : 8;
  uint64_t alu_op_ext     : 2;
  uint64_t lut_en         : 1;
  //#### JO changed (2026-11-15): bit 4 of the operation (16-31; 0 on older bitstreams' instructions)
  //uint64_t pad_0          : 5;
  uint64_t alu_op_ext2    : 1;
  //#### JO added (2026-12-10, bitstreams "_rqa", Makefile RQACC=1): with rq_en and an immediate, the requantized int8 (the
  //#### value written to out) is also written to acc, sign-extended, instead of the 32-bit result: a conv's requantize in acc
  //#### (SHR, MAX, MIN) in one instruction (vtalib VTARequantAcc; docs/evta_alu_rqacc.md)
  //uint64_t pad_0          : 4;
  uint64_t rq_acc         : 1;
  uint64_t pad_0          : 3;
  uint64_t pad_1          : 64;
} VTAAluInsn;

/*! \brief VTA ALU instruction converter */
union VTAInsn {
  /*! \brief VTA generic instruction */
  VTAGenericInsn generic;
  /*! \brief VTA load/store instruction */
  VTAMemInsn mem;
  /*! \brief VTA GEMM instruction */
  VTAGemInsn gemm;
  /*! \brief VTA xnor popcount GEMM instruction */
  VTAXPGemInsn xp_gemm;
  /*! \brief VTA ALU instruction */
  VTAAluInsn alu;
};

/*! \brief VTA micro-op for GEMM/ALU instruction */
typedef struct {
  /*! \brief Destination index (indexes accum buffer) */
  uint64_t dst_idx    : VTA_LOG_ACC_BUFF_DEPTH;
  /*! \brief Source index (indexes input buffer for GEMM or accum buffer for ALU) */
  uint64_t src_idx    : VTA_LOG_INP_BUFF_DEPTH;
  /*! \brief Weight index (indexes weight buffer) */
  uint64_t wgt_idx    : VTA_LOG_WGT_BUFF_DEPTH;
} VTAUop;

//#### JO added (2026-11-24, docs/evta_dw_unit.md 3): bit 63 of a 64-bit uop of a dw_win GEMM: this step writes acc[dst]
#define VTA_UOP_DW_EMIT 63
//#### JO added (2026-12-02, docs/evta_fusion_gemm_design.md §10): uop bit 62 = pixel pair (GEMM=p2c2 bitstreams, gemm_sa_mx):
//#### this uop is the two pixels (src, dst) and (src + 1, dst + 1) with the same wgt; vtalib sets it, the next uop is not sent
#define VTA_UOP_PAIR 62
//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): 32 x 16 GEMM (bitstreams "_k2", gemm_sa K2): uop bit 61 = kp (input
//#### block pair: acc[dst] += inp[src].lo . wgt[wgt]^T + inp[src].hi . wgt[wgt2]^T), bits VTA_UOP_WGT2_0.. = wgt2. inp entries
//#### have an upper half: a LOAD of inp with sram index bit VTA_INP_HI_BIT writes the upper half of entry (index & ~that bit)
#define VTA_UOP_K2 61
#define VTA_UOP_WGT2_0 (VTA_UOP_GEM_2_1 + 1)
#define VTA_INP_HI_BIT 15
//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): 32 x 32 GEMM (bitstreams "_o2", gemm_sa O2): uop bit 60 = op (output
//#### block pair: acc[dst] as a K2 / plain step with wgt (and wgt2), and acc[dst | VTA_ACC_HALF] the same with wgt ^ VTA_WGT_HALF
//#### (and wgt2 ^ VTA_WGT_HALF); dst's bit VTA_ACC_HALF is ignored). acc / out are two halves on such a bitstream: a bias row
//#### (reset with bias) reads its src in the half of its dst
#define VTA_UOP_O2 60
#define VTA_ACC_HALF (1u << (VTA_LOG_ACC_BUFF_DEPTH - 1))
#define VTA_WGT_HALF (1u << (VTA_LOG_WGT_BUFF_DEPTH - 1))

#ifdef __cplusplus
}
#endif
#endif  // VTA_HW_SPEC_H_

