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
 *  Copyright (c) 2018 by Contributors
 * \file runtime.h
 * \brief VTA runtime library.
 */

#ifndef VTA_RUNTIME_H_
#define VTA_RUNTIME_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "tvm_comp.h"   // for tvm compatability
#include "driver.h"

#define VTA_MEMCPY_H2D 1
#define VTA_MEMCPY_D2H 2
#define VTA_MEMCPY_D2D 3

#define VTA_DEBUG_DUMP_INSN (1 << 1)
#define VTA_DEBUG_DUMP_UOP (1 << 2)
#define VTA_DEBUG_SKIP_READ_BARRIER (1 << 3)
#define VTA_DEBUG_SKIP_WRITE_BARRIER (1 << 4)
#define VTA_DEBUG_FORCE_SERIAL (1 << 5)

/*!
 * \brief Allocate data buffer.
 * \param size Buffer size.
 * \return A pointer to the allocated buffer.
 */
TVM_DLL void* VTABufferAlloc(size_t size);

/*!
 * \brief Free data buffer.
 * \param buffer The data buffer to be freed.
 */
TVM_DLL void VTABufferFree(void* buffer);

/*!
 * \brief Copy data buffer from one location to another.
 * \param from The source buffer base address.
 * \param from_offset The offset of the source buffer.
 * \param to The target buffer base address.
 * \param to_offset The offset of the target buffer.
 * \param size Size of copy.
 * \param kind_mask The memory copy kind.
 */
TVM_DLL void VTABufferCopy(const void* from,
                           size_t from_offset,
                           void* to,
                           size_t to_offset,
                           size_t size,
                           int kind_mask);
//#### JO added (2026-11-10): a handle for bytes [offset, ...) of buffer (the same memory), freed by VTABufferViewFree
TVM_DLL void* VTABufferView(void* buffer, size_t offset);
TVM_DLL void VTABufferViewFree(void* view);
TVM_DLL void* VTABufferGetVirtAddr(const void* buffer);

//#### JO added: explicit cache maintenance for code that accesses a buffer through
//#### VTABufferGetVirtAddr() instead of VTABufferCopy() (needed when the EVTA is not
//#### cache-coherent, i.e. VTA_COHERENT_ACCESSES=false). No-op for coherent builds.
/*!
 * \brief Write back CPU cache lines of a data buffer so the accelerator sees CPU writes.
 * \param buffer The data buffer (from VTABufferAlloc).
 * \param offset Byte offset into the buffer.
 * \param size Number of bytes.
 */
TVM_DLL void VTABufferFlush(void* buffer, size_t offset, size_t size);
/*!
 * \brief Invalidate CPU cache lines of a data buffer so the CPU sees accelerator writes.
 * \param buffer The data buffer (from VTABufferAlloc).
 * \param offset Byte offset into the buffer.
 * \param size Number of bytes.
 */
TVM_DLL void VTABufferInvalidate(void* buffer, size_t offset, size_t size);

/*! \brief VTA command handle */
typedef void* VTACommandHandle;

/*! \brief Shutdown hook of VTA to cleanup resources */
TVM_DLL void VTARuntimeShutdown(uint32_t index=0);

/*!
 * \brief Get thread local command handle.
 * \return A thread local command handle.
 */
TVM_DLL VTACommandHandle VTATLSCommandHandle(uint32_t index=0);

/*!
 * \brief Get the buffer access pointer on CPU.
 * \param cmd The VTA command handle.
 * \param buffer The data buffer.
 * \return The pointer that can be accessed by the CPU.
 */
TVM_DLL void* VTABufferCPUPtr(VTACommandHandle cmd, void* buffer);

/*!
 * \brief Perform a write barrier to make a memory region visible to the CPU.
 * \param cmd The VTA command handle.
 * \param buffer The head buffer pointer.
 * \param elem_bits The size in bits of each element.
 * \param start The start of the region (in elements).
 * \param extent The end of the region (in elements).
 */
TVM_DLL void VTAWriteBarrier(VTACommandHandle cmd,
                             void* buffer,
                             uint32_t elem_bits,
                             uint32_t start,
                             uint32_t extent);

/*!
 * \brief Perform a read barrier to a memory region visible to VTA.
 * \param cmd The VTA command handle.
 * \param buffer The head buffer pointer.
 * \param elem_bits The unit bits of each elements.
 * \param start The start of the region (in elements).
 * \param extent The end of the region (in elements).
 */
TVM_DLL void VTAReadBarrier(VTACommandHandle cmd,
                            void* buffer,
                            uint32_t elem_bits,
                            uint32_t start,
                            uint32_t extent);

/*!
 * \brief Set debug mode on the command handle.
 * \param cmd The VTA command handle.
 * \param debug_flag The debug flag.
 */
TVM_DLL void VTASetDebugMode(VTACommandHandle cmd, int debug_flag);

/*!
 * \brief Perform a 2D data load from DRAM.
 *  Sizes are measured in units of vector elements.
 * \param cmd The VTA command handle.
 * \param src_dram_addr Source DRAM address.
 * \param src_elem_offset The source DRAM offset in number of unit elements.
 * \param x_size The lowest dimension (x axis) size in number of unit elements.
 * \param y_size The number of rows (y axis).
 * \param x_stride The x axis stride.
 * \param x_pad_before The start padding on x axis.
 * \param y_pad_before The start padding on y axis.
 * \param x_pad_after The end padding on x axis.
 * \param y_pad_after The end padding of y axis.
 * \param dst_sram_index Destination SRAM index.
 * \param dst_memory_type Destination memory type.
 */
TVM_DLL void VTALoadBuffer2D(VTACommandHandle cmd,
                             void* src_dram_addr,
                             uint32_t src_elem_offset,
                             uint32_t x_size,
                             uint32_t y_size,
                             uint32_t x_stride,
                             uint32_t x_pad_before,
                             uint32_t y_pad_before,
                             uint32_t x_pad_after,
                             uint32_t y_pad_after,
                             uint32_t dst_sram_index,
                             uint32_t dst_memory_type);

/*!
 * \brief Perform a 2D data store into DRAM
 *  Sizes are measured in units of vector elements.
 * \param cmd The VTA command handle.
 * \param src_sram_index Source SRAM index.
 * \param src_memory_type Source memory type.
 * \param dst_dram_addr Destination DRAM address.
 * \param dst_elem_offset The destination DRAM offset in number of unit elements.
 * \param x_size The lowest dimension (x axis) size in number of unit elements.
 * \param y_size The number of rows.
 * \param x_stride The x axis stride.
 */
TVM_DLL void VTAStoreBuffer2D(VTACommandHandle cmd,
                              uint32_t src_sram_index,
                              uint32_t src_memory_type,
                              void* dst_dram_addr,
                              uint32_t dst_elem_offset,
                              uint32_t x_size,
                              uint32_t y_size,
                              uint32_t x_stride);

/*!
 * \brief Push uop into kernel buffer.
 * In GEMM mode, do a blocked GEMM with 2d access pattern.
 * In ALU mode, do a vectorized ALU operation with 2d access pattern.
 *
 *  \code
 *
 *   DType accum[INP_BUFF_DEPTH][l][n];
 *   DType weight[WGT_BUFF_DEPTH][n][m];
 *   DType input[INP_BUFF_DEPTH][l][m];
 *   if reset_out == 1
 *    accum[dst_index] = 0
 *   elif mode == 0
 *    accum[dst_index] += GEMM(input[src_index], weight[wgt_index]);
 *   else
 *    if (use_imm)
 *      accum[dst_index] = opcode(accum[dst_index], imm_val);
 *    else
 *      accum[dst_index] = opcode(accum[dst_index], accum[src_index]);
 *
 *  \endcode
 *
 * \param mode Set to GEMM mode if set to 0, ALU mode is set to 1.
 * \param reset_out Resets the accum to 0.
 * \param dst_index The accum memory index.
 * \param src_index The input memory (gemm) / accum memory (alu) index.
 * \param wgt_index The weight memory index.
 * \param opcode The ALU opcode.
 * \param use_imm Use immediate in ALU mode if set to true.
 * \param imm_val Immediate value in ALU mode.
 */
TVM_DLL void VTAUopPush(VTACommandHandle cmdH,
                        uint32_t mode,
                        uint32_t reset_out,
                        uint32_t dst_index,
                        uint32_t src_index,
                        uint32_t wgt_index,
                        uint32_t opcode,
                        uint32_t use_imm,
                        int32_t imm_val);
//#### JO added (2026-11-24, docs/evta_dw_unit.md 3): a step of a depthwise window GEMM (dw_win; bitstreams "_dw"): the step
//#### shifts inp[src] into the window, emit = 1 adds sum_k w[wgt][j][k] * win_k[j] to acc[dst][j]
TVM_DLL void VTAUopPushK2(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index);   //#### JO added (2026-12-07)
TVM_DLL void VTAUopPushO2(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t kp);   //#### JO added (2026-12-07)
TVM_DLL void VTAMarkWgtClipped(const void *buf);   //#### JO added (2026-12-08): a whole wgt buffer already clipped (-128 -> -127)
TVM_DLL void VTAUopPushDw(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t emit);
TVM_DLL void VTAUopPushDwO2(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t emit);   //#### JO added (2026-12-09, DW2)
TVM_DLL void VTAUopPushResetO2(VTACommandHandle cmdH, uint32_t reset_out, uint32_t dst_index, uint32_t src_index);   //#### JO added (2026-12-09)


/*!
 * \brief Mark start of a micro op loop.
 * \param extent The extent of the loop.
 * \param dst_factor The accum factor.
 * \param src_factor The input factor.
 * \param wgt_factor The weight factor.
 */
TVM_DLL void VTAUopLoopBegin(VTACommandHandle cmdH,
                             uint32_t extent,
                             uint32_t dst_factor,
                             uint32_t src_factor,
                             uint32_t wgt_factor);

/*!
 * \brief Mark end of a micro op loop.
 */
TVM_DLL void VTAUopLoopEnd(VTACommandHandle cmdH);

/*!
 * \brief Push GEMM uop kernel into the command handle.
 * \param uop_handle The uop cache handle.
 * \param finit The initalization function to initialize uop.
 * \param signature The closure arguments of the finit.
 * \param nbytes Number of bytes to in the closure arguments.
 * \return 0 if success.
 */
TVM_DLL int VTAPushGEMMOp(VTACommandHandle cmdH,
                          void** uop_handle,
                           int (*finit)(void*,VTACommandHandle),
                          void* signature,
                          int nbytes,
                          bool from_outmem=false);

TVM_DLL int VTAPushXPGEMMOp(VTACommandHandle cmdH,
                          void** uop_handle,
                          int (*finit)(void*, VTACommandHandle cmdH),
                          void* signature,
                          int nbytes, bool from_outmem=false);

/*!
 * \brief Push ALU uop kernel into the command handle.
 * \param uop_handle The uop cache handle.
 * \param finit The initalization function to initialize uop.
 * \param signature The closure arguments of the finit.
 * \param nbytes Number of bytes to in the closure arguments.
 * \return 0 if success.
 */
TVM_DLL int VTAPushALUOp(VTACommandHandle cmdH,
                         void** uop_handle,
                         int (*finit)(void*,VTACommandHandle),
                         void* signature,
                         int nbytes);

/*!
 * \brief Push dependence token.
 * \param cmd The VTA command handle.
 * \param from_qid The source queue.
 * \param to_qid The destination queue.
 * \return 0 if success.
 */
TVM_DLL int VTADepPush(VTACommandHandle cmd, int from_qid, int to_qid);

/*!
 * \brief Pop dependence signal.
 * \param cmd The VTA command handle.
 * \param from_qid The source queue.
 * \param to_qid The destination queue.
 * \return 0 if success.
 */
TVM_DLL int VTADepPop(VTACommandHandle cmd, int from_qid, int to_qid);

//#### JO added (2026-11-04, requantize): the GEMM and ALU instructions pushed after this call write
//#### clip((acc + round) >> shift, lo, hi) to out instead of the low 8 bits of acc (VTAGemInsn / VTAAluInsn rq_*; only a
//#### systolic bitstream with "_rq" in the name does it, others ignore the fields). round 0: none, 1: + 2^(shift-1),
//#### 2: + 2^(shift-1) - (acc < 0) (half away from zero); shift 0..31. en 0 turns it off again.
TVM_DLL void VTARequant(VTACommandHandle cmd, int en, int round, int shift, int lo, int hi);
//#### JO added (2026-12-10, docs/evta_alu_rqacc.md): the ALU instructions with an immediate pushed after this call (and with
//#### VTARequant on) also write the requantized int8 into acc, sign-extended (rq_acc; only an "_rqa" bitstream does it).
TVM_DLL void VTARequantAcc(VTACommandHandle cmd, int en);
//#### JO added (2026-12-11, docs/resnet50_optimization.md §5.13): the STOREs into buffer out pushed from now on add the residual res at
//#### the same element offsets in the store module (store_dma.v RES, an "_sr" bitstream; the simulator always): per byte
//#### z = clip(m2 ? (y + 2^(q2-1)) >> q2 : y << q2, a2, b2), y = clip(((v << shlV) + (r << shlT) + round) >> shift, lo, hi);
//#### cfg = VTAStoreResCfg(...). out null: off
//#### JO added (2026-12-12, docs/resnet50_optimization.md §5.17): the GEMM instructions pushed from now on write their int8 to out page
//#### `page` (0 / 1): out entry dst + page x VTA_ACC_BUFF_DEPTH, where a STORE reads it ("_opg" bitstreams; the simulator always).
//#### The ALU writes page 0 only: no ALU instruction may be pushed while page 1 is set (abort).
TVM_DLL void VTASetOutPage(VTACommandHandle cmd, int page);
//#### JO added (2026-12-15, EVTA_RUN_TAIL, zcu102/cmd_queue.h TailTake): the store tokens a run leaves to the next run. On: 1 when
//#### the runtime keeps them (chained runs on the board; the simulator: 0). Take: the tokens set aside in this run (from_prev 0)
//#### or left by the last run (1; only before this run's first instruction), 0 if none; the caller pops them. Set: this run
//#### ends with n store tokens not popped (info: the caller's note of them)
TVM_DLL int VTATailOn(VTACommandHandle cmd);
TVM_DLL uint32_t VTATailTake(VTACommandHandle cmd, uint64_t *info, int *from_prev);
TVM_DLL void VTATailSet(VTACommandHandle cmd, uint32_t n, uint64_t info);
//#### JO added (2026-12-12, docs/resnet50_optimization.md §5.18): the GEMM instructions pushed from now on (en 1) start each step from
//#### acc[base + it_out] in the acc half of dst instead of acc[dst] (bias_add; "_bf" bitstreams, the simulator always): the bias row of
//#### the kernel when it_out counts the kernels. en 0 turns it off again.
TVM_DLL void VTASetBiasAdd(VTACommandHandle cmd, int en, uint32_t base);
TVM_DLL void VTASetStoreResidual(VTACommandHandle cmd, void *out, void *res, uint64_t cfg);
//#### JO added (2026-12-13, "_sp", store_dma.v POOL): the STOREs from now on read a conv tile of w x h out entries and write
//#### its max pool: cfg = w | h << 8 | k3 << 16 | haloW << 17 | haloH << 18 | 1u << 31 (0: off). 3 x 3 / 2 / pad 1 (k3; the
//#### halo: the tile has the window's extra column / row at the left / top) or 2 x 2 / 2 / pad 0; x_size <= 64
TVM_DLL void VTASetStorePool(VTACommandHandle cmd, uint32_t cfg);
static inline uint64_t VTAStoreResCfg(int shlV, int shlT, int round, int shift, int lo, int hi, int m2, int q2, int a2, int b2) {
  return 1ull | (uint64_t)(shlV & 7) << 1 | (uint64_t)(shlT & 7) << 4 | (uint64_t)(round & 3) << 7 | (uint64_t)(shift & 15) << 9 |
         (uint64_t)(lo & 255) << 13 | (uint64_t)(hi & 255) << 21 | (uint64_t)(m2 & 1) << 29 | (uint64_t)(q2 & 7) << 30 |
         (uint64_t)(a2 & 255) << 33 | (uint64_t)(b2 & 255) << 41;
}
//#### JO added (2026-11-11, ALU extension, docs/evta_isa_ext.md 8.8): the ALU instructions pushed after this call have lut_en
//#### (out = T[out], T set by an ALU LUTSET; only an "_alux" bitstream does it). en 0 turns it off again.
TVM_DLL void VTAAluLut(VTACommandHandle cmd, int en);

/*!
 * \brief Synchronize the command handle.
 *  Commit all the instructions to VTA and wait until
 *  the accelerator finishes its job.
 *  Perform all of the out-of-order DRAM stores.
 * \param cmd The VTA command handle.
 * \param wait_cycles The limit of poll cycles.
 *
 */
TVM_DLL void VTASynchronize(VTACommandHandle cmd, uint32_t wait_cycles);

/*!
 * \brief Synchronize the command handle.
 *  Commit all the instructions to VTA and wait until
 *  the accelerator finishes its job.
 *  Perform all of the out-of-order DRAM stores.
 * \param cmd The VTA command handle.
 * \param wait_cycles The limit of poll cycles.
 * \param rec_cache 
 * \param buf_size
 * \param num_cache
 * \param record
 *
 */
TVM_DLL int VTASynchronize_CNU(VTACommandHandle cmd, uint32_t wait_cycles, 
                            char* rec_cache=NULL, int buf_size=0, int num_cache=0, int record=-1);

void VTAUopBufferReset(VTACommandHandle cmdH);
//#### JO added (2026-11-02): record / replay of an EVTA call (cmd_queue.h ReplayBegin): 1 = replayed (nothing to
//#### generate), 0 = generate it (and VTASynchronize) as usual, then VTAReplayEnd(ok)
int VTAReplayBegin(VTACommandHandle cmdH, const void* key, int key_bytes, void* const* bufs, int nbufs);
void VTAReplayEnd(VTACommandHandle cmdH, int ok);
//#### JO added (2026-11-05): CPU work while a replayed call runs (cmd_queue.h SetSegmentHook): runs recorded after
//#### VTASetSegmentTag(t) keep t; a replay calls hook(ctx, t) of run 0 before it and of run s + 1 while run s runs
void VTASetSegmentTag(VTACommandHandle cmdH, int tag);
void VTASetSegmentHook(VTACommandHandle cmdH, void (*hook)(void *ctx, int tag), void *ctx);
//#### JO added (2026-12-15, EVTA_INPUT_PRE): hook(ctx) once before the next wait for chained runs (the next image's first conv0
//#### rows packed meanwhile); 0 = no chained runs here (not set)
int VTASetPreWaitHook(VTACommandHandle cmdH, void (*hook)(void *ctx), void *ctx);

#ifdef __cplusplus
}
#endif
#endif  // VTA_RUNTIME_H_
