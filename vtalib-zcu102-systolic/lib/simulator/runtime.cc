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
 * \file runtime.cc
 * \brief Generic VTA runtime in C++11.
 *
 *  The runtime depends on specific instruction
 *  stream spec as specified in hw_spec.h
 */
#include <driver.h>
#include <hw_spec.h>
#include <dmlc/logging.h>
#include <c_runtime_api.h>

#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>
#include <memory>

#include <vta/runtime.h>

namespace vta {

// Avoid bad configurations.
static_assert(VTA_UOP_WIDTH == sizeof(VTAUop) * 8,
              "VTA_UOP_WIDTH do not match VTAUop size");

/*! \brief Enable coherent access of data buffers between VTA and CPU */
//static const bool kBufferCoherent = VTA_COHERENT_ACCESSES;
static const bool kBufferCoherent = true;
/*! \brief Always cache buffers (otherwise, write back to DRAM from CPU) */
static const bool kAlwaysCache = true;

/*!
 * \brief Data buffer represents data on CMA.
 */
struct DataBuffer {
  /*! \return Virtual address of the data. */
  void* virt_addr() const {
    return data_;
  }
  /*! \return Physical address of the data. */
  vta_phy_addr_t phy_addr() const {
    return phy_addr_;
  }
  /*!
   * \brief Invalidate the cache of given location in data buffer.
   * \param offset The offset to the data.
   * \param size The size of the data.
   */
  void InvalidateCache(size_t offset, size_t size) {
    if (!kBufferCoherent && kAlwaysCache) {
      VTAInvalidateCache(reinterpret_cast<char *>(data_) + offset,
                         phy_addr_ + offset,
                         size);
    }
  }
  /*!
   * \brief Invalidate the cache of certain location in data buffer.
   * \param offset The offset to the data.
   * \param size The size of the data.
   */
  void FlushCache(size_t offset, size_t size) {
    if (!kBufferCoherent && kAlwaysCache) {
      VTAFlushCache(reinterpret_cast<char *>(data_) + offset,
                    phy_addr_ + offset,
                    size);
    }
  }
  /*!
   * \brief Performs a copy operation from host memory to buffer allocated with VTAMemAlloc.
   * \param dst The desination buffer in FPGA-accessible memory. Has to be allocated with VTAMemAlloc().
   * \param src The source buffer in host memory.
   * \param size Size of the region in Bytes.
   */
  void MemCopyFromHost(void* dst, const void* src, size_t size) {
    VTAMemCopyFromHost(dst, src, size);
  }
  /*!
   * \brief Performs a copy operation from buffer allocated with VTAMemAlloc to host memory.
   * \param dst The desination buffer in host memory.
   * \param src The source buffer in FPGA-accessible memory. Has to be allocated with VTAMemAlloc().
   * \param size Size of the region in Bytes.
   */
  void MemCopyToHost(void* dst, const void* src, size_t size) {
    VTAMemCopyToHost(dst, src, size);
  }
  /*!
   * \brief Allocate a buffer of a given size.
   * \param size The size of the buffer.
   */
  static DataBuffer* Alloc(size_t size) {
    void* data = VTAMemAlloc(size, kAlwaysCache);
    CHECK(data != nullptr);
    DataBuffer* buffer = new DataBuffer();
    buffer->data_ = data;
    buffer->phy_addr_ = VTAMemGetPhyAddr(data);
    return buffer;
  }
  /*!
   * \brief Free the data buffer.
   * \param buffer The buffer to be freed.
   */
  static void Free(DataBuffer* buffer) {
    VTAMemFree(buffer->data_);
    delete buffer;
  }
  /*!
   * \brief Create data buffer header from buffer ptr.
   * \param buffer The buffer pointer.
   * \return The corresponding data buffer header.
   */
  //#### JO added (2026-11-10): a header for bytes [offset, ...) of buffer (the same memory; VTABufferView)
  static DataBuffer* View(const DataBuffer* buffer, size_t offset) {
    DataBuffer* v = new DataBuffer();
    v->data_ = static_cast<char*>(buffer->data_) + offset;
    v->phy_addr_ = buffer->phy_addr_ + offset;
    return v;
  }
  static DataBuffer* FromHandle(const void* buffer) {
    return const_cast<DataBuffer*>(
        reinterpret_cast<const DataBuffer*>(buffer));
  }

 private:
  /*! \brief The internal data. */
  void* data_;
  /*! \brief The physical address of the buffer, excluding header. */
  vta_phy_addr_t phy_addr_;
};

/*!
 * \brief Micro op kernel.
 *  Contains functions to construct the kernel with prefix Push.
 */
class UopKernel {
 public:
  /*! \brief Loop information. */
  struct LoopEntry {
    uint32_t extent;
    uint32_t dst_factor;
    uint32_t src_factor;
    uint32_t wgt_factor;
  };
  /*!
   * \brief Construct UopKernel with signature.
   * \param signature The pointer to signature.
   * \param nbytes Number of bytes.
   */
  UopKernel(const char* signature, int nbytes)
      : signature_(signature, signature + nbytes) {
  }
  /*!
   * \brief Verify if the signature is correct.
   * \param signature Signature ptr.
   * \param nbytes Number of bytes.
   */
  bool MatchSignature(void* signature, int nbytes) const {
    if (static_cast<size_t>(nbytes) != signature_.size()) return false;
    return memcmp(signature, signature_.data(), nbytes) == 0;
  }
  /*! \return Whether the kernel is cached in SRAM. */
  bool cached() const {
    return sram_begin_ != sram_end_;
  }
  /*! \return The length of the micro op sequence. */
  size_t size() const {
    return seq_.size();
  }
  /*! \return The micro-op data. */
  const VTAUop* data() const {
    return seq_.data();
  }
  /*! \return The loop structure. */
  const std::vector<LoopEntry>& loop() const {
    return loop_;
  }
  /*!
   * \brief Declare loop start.
   * \param extent The loop extent.
   * \param dst_factor Loop factor of accum index.
   * \param src_factor Loop factor of input index
   * \param wgt_factor Loop factor of weight index.
   */
  void PushLoopBegin(uint32_t extent,
                     uint32_t dst_factor,
                     uint32_t src_factor,
                     uint32_t wgt_factor) {
    LoopEntry le;
    le.extent = extent;
    le.dst_factor = dst_factor;
    le.src_factor = src_factor;
    le.wgt_factor = wgt_factor;
    CHECK_EQ(seq_.size(), 0U);
    CHECK_LT(loop_.size(), 2U);
    loop_.push_back(le);
    ++loop_ptr_;
  }
  /*!
   * \brief Declare loop end.
   */
  void PushLoopEnd() {
    --loop_ptr_;
  }
  /*!
   * \brief Push micro op into kernel.
   * \param mode Set to GEMM mode if set to 0, ALU mode is set to 1.
   * \param reset_out Resets the accum to 0.
   * \param dst_index The accum memory index.
   * \param src_index The input memory (gemm) / accum memory (alu) index.
   * \param wgt_index The weight memory index.
   * \param opcode The ALU opcode.
   * \param use_imm Use immediate in ALU mode if set to true.
   * \param imm_val Immediate value in ALU mode.
   */
  void Push(uint32_t mode,
            uint32_t reset_out,
            uint32_t dst_index,
            uint32_t src_index,
            uint32_t wgt_index,
            uint32_t opcode,
            uint32_t use_imm,
            int32_t imm_val) {
    // The loop nest structure
    VerifyDep(dst_index);
    VTAUop op;
    //#### JO added (2026-12-07): the unused bits zeroed as in the board's uop_kernel.h (bit 61 = K2 pair, 35.. = wgt2 on "_k2")
    memset(&op, 0, sizeof op);
    op.dst_idx = dst_index;
    op.src_idx = src_index;
    op.wgt_idx = wgt_index;
    seq_.push_back(op);
    assert(seq_.size()<=8192);
    // Ensure that mode is consistent if set
    if (mode_ == 0xFFFFFFFF) {
      mode_ = mode;
    } else {
      CHECK(mode_ == mode);
    }
    // Set reset_out field if unset
    if (reset_out_ == 0xFFFFFFFF) {
      reset_out_ = reset_out;
    } else {
      CHECK(reset_out_ == reset_out);
    }
    // Check kernel op and imm/imm_val in ALU mode
    if (mode == 1) {
      if (opcode_ == 0xFFFFFFFF) {
        opcode_ = opcode;
        use_imm_ = use_imm;
        imm_val_ = imm_val;
      } else {
        CHECK(opcode_ == opcode);
        CHECK(use_imm_ == use_imm);
        CHECK(imm_val_ == imm_val);
      }
    }
  }
  //#### JO added (2026-11-24, docs/evta_dw_unit.md 3): a step of a depthwise window GEMM (dw_win): uop bit VTA_UOP_DW_EMIT =
  //#### emit; no VerifyDep (the window-filling steps do not write acc)
  void PushDw(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, bool emit) {
    VTAUop op;
    memset(&op, 0, sizeof op);
    op.dst_idx = dst_index;
    op.src_idx = src_index;
    op.wgt_idx = wgt_index;
    if (emit) {
      uint64_t b;
      memcpy(&b, &op, sizeof b);
      b |= 1ull << VTA_UOP_DW_EMIT;
      memcpy(&op, &b, sizeof b);
    }
    seq_.push_back(op);
    if (mode_ == 0xFFFFFFFF) mode_ = 0; else CHECK(mode_ == 0);
    if (reset_out_ == 0xFFFFFFFF) reset_out_ = 0; else CHECK(reset_out_ == 0);
    dw_ = true;
  }
  bool dw_{false};
  //#### JO added (2026-12-09, 32-channel depthwise, docs/evta_gemm_32x32.md §6): a depthwise window step of two channel blocks
  //#### (bitstreams "_o2" with "_dw"): uop bit VTA_UOP_O2, wgt2; acc[dst] from the window of the lower inp half x wgt,
  //#### acc[dst | VTA_ACC_HALF] from the upper half x wgt2
  void PushDwO2(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, bool emit) {
    PushDw(dst_index, src_index, wgt_index, emit);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    const uint64_t m = (uint64_t)((1u << VTA_LOG_WGT_BUFF_DEPTH) - 1) << VTA_UOP_WGT2_0;
    b = (b & ~m) | (1ull << VTA_UOP_O2) | ((uint64_t)wgt2_index << VTA_UOP_WGT2_0 & m);
    memcpy(&seq_.back(), &b, sizeof b);
  }
  //#### JO added (2026-12-09, docs/evta_gemm_32x32.md §7): a reset (reset_out 1) or bias reset (2) step of both acc halves (bitstreams
  //#### "_o2"): uop bit VTA_UOP_O2; gemm_sa writes acc[dst] and acc[dst | VTA_ACC_HALF], a bias reset from src in each half
  void PushResetO2(uint32_t reset_out, uint32_t dst_index, uint32_t src_index) {
    Push(0, reset_out, dst_index, src_index, 0, 0, 0, 0);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    b |= 1ull << VTA_UOP_O2;
    memcpy(&seq_.back(), &b, sizeof b);
  }
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): a paired step of a 32 x 16 GEMM (bitstreams "_k2"): uop bit VTA_UOP_K2,
  //#### wgt2 in bits VTA_UOP_WGT2_0.. (the instruction's wgt offsets apply to both)
  void PushK2(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index) {
    Push(0, 0, dst_index, src_index, wgt_index, 0, 0, 0);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    const uint64_t m = (uint64_t)((1u << VTA_LOG_WGT_BUFF_DEPTH) - 1) << VTA_UOP_WGT2_0;
    b = (b & ~m) | (1ull << VTA_UOP_K2) | ((uint64_t)wgt2_index << VTA_UOP_WGT2_0 & m);
    memcpy(&seq_.back(), &b, sizeof b);
  }
  //#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9): an output-pair step (uop bit VTA_UOP_O2; with kp also the input pair)
  void PushO2(uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, bool kp) {
    if (kp) PushK2(dst_index, src_index, wgt_index, wgt2_index);
    else Push(0, 0, dst_index, src_index, wgt_index, 0, 0, 0);
    uint64_t b;
    memcpy(&b, &seq_.back(), sizeof b);
    b |= 1ull << VTA_UOP_O2;
    memcpy(&seq_.back(), &b, sizeof b);
  }
  /*! \brief Dump kernel micro ops to stdout. */
  void Dump() {
    uint32_t size = seq_.size();
    printf("There are %u uops\n", size);
    for (uint32_t i = 0; i < size; ++i) {
      printf("[%04u]\t acc=%u, inp=%u, wgt=%u\n",
             i,
             seq_[i].dst_idx,
             seq_[i].src_idx,
             seq_[i].wgt_idx);
    }
    printf("\n");
  }

 public:
  // The kernel's mode, opcode, immediate setting and value
  uint32_t mode_{0xFFFFFFFF};  // UOP type: 0xFFFFFFFF - unset, 0 - GEMM, 1 - ALU
  uint32_t opcode_{0xFFFFFFFF};
  uint32_t reset_out_{0xFFFFFFFF};
  bool use_imm_{false};
  int16_t imm_val_{0};

 private:
  // Verify that we don't write to the same acc_mem index two cycles in a row
  void VerifyDep(uint32_t dst_index) {
    size_t step = std::min(static_cast<size_t>(2U), seq_.size());
    for (size_t i = seq_.size() - step; i < seq_.size(); ++i) {
      CHECK(seq_[i].dst_idx != dst_index);
    }
  }
  // The uop buffer
  template<int, bool, bool>
  friend class UopQueue;
  friend class CommandQueue;
  // SRAM location if begin != end
  uint32_t sram_begin_{0};
  uint32_t sram_end_{0};
  // The signature used for verification
  std::vector<char> signature_;
  // Internal sequence
  std::vector<VTAUop> seq_;
  // The loop nest structure specific to ALU instructions
  std::vector<LoopEntry> loop_;
  // The loop pointer
  size_t loop_ptr_{0};
};

/*!
 * \brief Base class of all queues to send and recv serial data.
 */
template <class T>
class BaseQueue {
 public:
  virtual ~BaseQueue() {
    if (fpga_buff_ != nullptr) {
      VTAMemFree(fpga_buff_);
    }
  }
  /*! \return Content of DRAM buffer. */
  char* dram_buffer() const {
    return dram_buffer_;
  }
  /*! \return Physical address of DRAM. */
  vta_phy_addr_t dram_phy_addr() const {
    CHECK(fpga_buff_phy_);
    return fpga_buff_phy_;
  }
  /*! \return Whether there is pending information. */
  bool pending() const {
    return sram_begin_ != sram_end_;
  }
  /*! \brief Initialize the space of the buffer. */
  void InitSpace(uint32_t elem_bytes, uint32_t max_bytes, bool coherent, bool always_cache) {
    coherent_ = coherent;
    always_cache_ = always_cache;
    elem_bytes_ = elem_bytes;
    // Allocate buffer ahead of time
    fpga_buff_ = static_cast<char*>(VTAMemAlloc(
        max_bytes, coherent_ || always_cache_));
    CHECK(fpga_buff_ != nullptr);
    fpga_buff_phy_ = VTAMemGetPhyAddr(fpga_buff_);
  }
  /*!
   * \brief Reset the pointer of the buffer.
   *  Set SRAM pointer to be the current end.
   */
  virtual void Reset() {
    dram_buffer_.clear();
    sram_begin_ = sram_end_;
  }

 protected:
  // Cache coherence access (shared memory only)
  bool coherent_{false};
  // Make the buffer cacheable
  bool always_cache_{false};
  // Element bytes
  uint32_t elem_bytes_{0};
  // Begin location of current SRAM read in FIFO mode
  uint32_t sram_begin_{0};
  // End location of current SRAM write in FIFO mode
  uint32_t sram_end_{0};
  // The buffer in DRAM
  std::vector<T> dram_buffer_;
  // FPGA accessible buffer
  void* fpga_buff_{NULL};
  // Physical address of the FPGA buffer
  vta_phy_addr_t fpga_buff_phy_{0};
};

/*!
 * \brief Micro op buffer that manages the micro op cache.
 */
template<int kMaxBytes, bool kCoherent, bool kAlwaysCache>
class UopQueue : public BaseQueue<VTAUop> {
 public:
  void InitSpace() {
    BaseQueue::InitSpace(kElemBytes, kMaxBytes, kCoherent, kAlwaysCache);
  }
  //#### JO: the old Push .. ReadBarrier (copy loop), replaced below
//  // Push data to the queue
//  template<typename FAutoSync>
//  void Push(UopKernel* kernel, FAutoSync fautosync) {
//    // if the micro-op is cached in VTA SRAM, skip
//    if (kernel->cached()) return;
//    // check if we've exceeded the size of the allocated FPGA readable buffer
//    size_t num_op = kernel->size();
//    if (dram_buffer_.size() + num_op > kMaxElems) {
//      fautosync();
//      CHECK(dram_buffer_.size() <= kMaxElems);
//    }
//    // Cannot have a micro-op kernel larger than SRAM buffer
//    CHECK(num_op <= kMaxNumUop);
//    uint32_t uop_begin = 0;
//    if (sram_end_ + num_op > kMaxNumUop) {
//      // Need to evict
//      printf("warning: EVTA uop buffer overflowed. No longer uop instruction can be reused.\n");
//      cache_idx_ = 0;
//      sram_begin_ = 0;
//      sram_end_ = num_op;
//    } else {
//      uop_begin = sram_end_;
//      sram_end_ += num_op;
//    }
//    // Simple eviction policy
//    uint32_t evict_begin = cache_idx_;
//    for (; cache_idx_ < cache_.size(); ++cache_idx_) {
//      if (cache_[cache_idx_]->sram_begin_ >= sram_end_) break;
//      // Mark the kernel as "invalid"
//      cache_[cache_idx_]->sram_begin_ = 0;
//      cache_[cache_idx_]->sram_end_ = 0;
//    }
//    // Increase size of buffer
//    kernel->sram_begin_ = uop_begin;
//    kernel->sram_end_ = sram_end_;
//    CHECK(kernel->cached());
//    cache_.insert(cache_.begin() + cache_idx_, kernel);
//    cache_.erase(cache_.begin() + evict_begin, cache_.begin() + cache_idx_);
//    cache_idx_ = evict_begin + 1;
//  }
//  // Flush micro op load instruction
//  void FlushUopLoad(VTAMemInsn* insn) {
//    if (sram_begin_ != sram_end_) {
//      // Derive offset in FPGA-readable buffer
//      int32_t offset = 0;
//      for (uint32_t i = 0; i < cache_idx_ - 1; ++i) {
//        offset += cache_[i]->size() * kElemBytes;
//      }
//      insn->memory_type = VTA_MEM_ID_UOP;
//      insn->sram_base = sram_begin_;
//      // Update cache idx to physical address map
//      insn->dram_base = (fpga_buff_phy_ + offset) / kElemBytes;
//      insn->y_size = 1;
//      insn->x_size = (sram_end_ - sram_begin_);
//      insn->x_stride = (sram_end_ - sram_begin_);
//      insn->y_pad_0 = 0;
//      insn->y_pad_1 = 0;
//      insn->x_pad_0 = 0;
//      insn->x_pad_1 = 0;
//      // Reset indices
//      sram_begin_ = sram_end_;
//    }
//  }
//  /*! \brief clear cache and reset base queue buffer.*/
//  void Reset() {
//    cache_.clear();
//    cache_idx_ = 0;
//    BaseQueue<VTAUop>::Reset();
//  }
//  void UopReset() {
//    cache_idx_ = 0;
//    sram_begin_ = 0;
//    sram_end_ = 0;
//  }
//  void AutoReadBarrier() {
//    ReadBarrier();
//  }
//  /*! \brief Writer barrier to make sure that data written by CPU is visible to VTA. */
//  void ReadBarrier() {
//    CHECK(fpga_buff_ != nullptr);
//    CHECK(fpga_buff_phy_);
//    // Iterate over caches; allocate buffer in FPGA-readable memory
//    uint32_t buff_size = 0;
//    for (uint32_t i = 0; i < cache_.size(); ++i) {
//      buff_size += cache_[i]->size() * kElemBytes;
//    }
//    CHECK(buff_size <= kMaxBytes);
//    // Move kernel contents to FPGA readable buffer
//    uint32_t offset = 0;
//    for (uint32_t i = 0; i < cache_.size(); ++i) {
//      uint32_t ksize = cache_[i]->size() * kElemBytes;
//      VTAMemCopyFromHost(static_cast<char*>(fpga_buff_) + offset,
//                         cache_[i]->data(),
//                         ksize);
//      // Update offset
//      offset += ksize;
//    }
  //#### JO changed (2026-10-27, systolic GEMM): two bugs of the old (TVM) uop cache, hit once uop kernels fill
  //#### the uop SRAM (weight-stationary gemmop_mxn: Resnet18/50 gave wrong classes on the board):
  //####   1. the DRAM offset of a kernel's uop LOAD was the sum of the kernels before it in cache_, and ReadBarrier
  //####      copied cache_ in order; an eviction erased kernels from cache_, so LOADs issued earlier in the same
  //####      batch read the wrong DRAM words
  //####   2. Reset() (every Synchronize) cleared cache_ but left the kernels marked cached; a later wrap of the SRAM
  //####      did not invalidate them and they ran over uops that had been overwritten
  //#### Now: batch_ = kernels to copy for this batch (append-only, the offset is fixed at Push, cleared by Reset);
  //#### cache_ = kernels resident in uop SRAM (kept across batches, all invalidated when the SRAM wraps to 0).
  //#### The old code is kept below in comments.
  // Push data to the queue
  template<typename FAutoSync>
  void Push(UopKernel* kernel, FAutoSync fautosync) {
    // if the micro-op is cached in VTA SRAM, skip
    if (kernel->cached()) return;
    // check if we've exceeded the size of the allocated FPGA readable buffer
    size_t num_op = kernel->size();
    if (batch_elems_ + num_op > kMaxElems) {
      fautosync();
      CHECK(batch_elems_ == 0);
    }
    // Cannot have a micro-op kernel larger than SRAM buffer
    CHECK(num_op <= kMaxNumUop);
    uint32_t uop_begin = 0;
    if (sram_end_ + num_op > kMaxNumUop) {
      // Wrap to the start of the uop SRAM: every resident kernel will be overwritten
      printf("warning: EVTA uop buffer overflowed. No longer uop instruction can be reused.\n");
      InvalidateResident();
      sram_begin_ = 0;
      sram_end_ = num_op;
    } else {
      uop_begin = sram_end_;
      sram_end_ += num_op;
    }
    kernel->sram_begin_ = uop_begin;
    kernel->sram_end_ = sram_end_;
    CHECK(kernel->cached());
    cache_.push_back(kernel);
    last_offset_ = batch_elems_ * kElemBytes;
    batch_.push_back(kernel);
    batch_elems_ += num_op;
  }
  // Flush micro op load instruction
  void FlushUopLoad(VTAMemInsn* insn) {
    if (sram_begin_ != sram_end_) {
      // Offset in FPGA-readable buffer of the kernel just pushed
      int32_t offset = last_offset_;
      insn->memory_type = VTA_MEM_ID_UOP;
      insn->sram_base = sram_begin_;
      // Update cache idx to physical address map
      insn->dram_base = (fpga_buff_phy_ + offset) / kElemBytes;
      insn->y_size = 1;
      insn->x_size = (sram_end_ - sram_begin_);
      insn->x_stride = (sram_end_ - sram_begin_);
      insn->y_pad_0 = 0;
      insn->y_pad_1 = 0;
      insn->x_pad_0 = 0;
      insn->x_pad_1 = 0;
      // Reset indices
      sram_begin_ = sram_end_;
    }
  }
  /*! \brief start a new batch: the resident kernels stay cached. */
  void Reset() {
    batch_.clear();
    batch_elems_ = 0;
    last_offset_ = 0;
    BaseQueue<VTAUop>::Reset();
  }
  void UopReset() {
    InvalidateResident();
    sram_begin_ = 0;
    sram_end_ = 0;
  }
  void AutoReadBarrier() {
    ReadBarrier();
  }
  /*! \brief Writer barrier to make sure that data written by CPU is visible to VTA. */
  void ReadBarrier() {
    CHECK(fpga_buff_ != nullptr);
    CHECK(fpga_buff_phy_);
    // Move the kernels of this batch to the FPGA readable buffer, at the offsets given to their LOADs
    uint32_t offset = 0;
    for (uint32_t i = 0; i < batch_.size(); ++i) {
      uint32_t ksize = batch_[i]->size() * kElemBytes;
      VTAMemCopyFromHost(static_cast<char*>(fpga_buff_) + offset,
                         batch_[i]->data(),
                         ksize);
      // Update offset
      offset += ksize;
    }
    CHECK(offset <= kMaxBytes);
    // Flush if we're using a shared memory system
    // and if interface is non-coherent
    if (!coherent_ && always_cache_) {
      VTAFlushCache(fpga_buff_,
                    fpga_buff_phy_,
                    offset);
    }
  }

 private:
  //#### JO changed (2026-10-27): resident kernels and the batch to copy, see Push
  // // Cache pointer
  // uint32_t cache_idx_{0};
  // // Cached ring, sorted by sram_begin
  // std::vector<UopKernel*> cache_;
  void InvalidateResident() {
    for (auto *k : cache_) { k->sram_begin_ = 0; k->sram_end_ = 0; }
    cache_.clear();
  }
  // Kernels in uop SRAM, in SRAM order
  std::vector<UopKernel*> cache_;
  // Kernels copied to the FPGA-readable buffer at the next ReadBarrier, in buffer order
  std::vector<UopKernel*> batch_;
  uint32_t batch_elems_{0};
  uint32_t last_offset_{0};
  // Constants
  static constexpr int kElemBytes = sizeof(VTAUop);
  static constexpr int kMaxNumUop = VTA_UOP_BUFF_DEPTH;
  static constexpr int kMaxElems = kMaxBytes / kElemBytes;
};

// Internal kernel structure
class UopKernelMap {
 public:
  // Simple hash map
  UopKernel** Get(void* signature,
                  int nbytes) {
    uint32_t key = 0;
    CHECK(nbytes == 0 || nbytes == sizeof(int));
    if (nbytes == sizeof(int)) {
      memcpy(&key, signature, sizeof(int));
      key = key + 1;
    }
    CHECK_LT(key, 100);
    if (kmap_.size() <= key) {
      kmap_.resize(key + 1, nullptr);
    }
    return &(kmap_[key]);
  }

 private:
  std::vector<UopKernel*> kmap_;
};

enum PipelineStage : int {
  kNoneStage = 0,
  kLoadStage = 1,
  kComputeStage = 2,
  kStoreStage = 3
};

// Instruction Queue
template<int kMaxBytes, bool kCoherent, bool kAlwaysCache>
class InsnQueue : public BaseQueue<VTAGenericInsn> {
 public:
  /*! \brief Initialize the space. */
  void InitSpace() {
    BaseQueue::InitSpace(kElemBytes, kMaxBytes, kCoherent, kAlwaysCache);
    // Initialize the stage
    std::fill(pending_pop_prev_, pending_pop_prev_ + 4, 0);
    std::fill(pending_pop_next_, pending_pop_next_ + 4, 0);
  }
  /*! \return The data pointer. */
  VTAGenericInsn* data() {
    return dram_buffer_.data();
  }
  /*! \return Number of instructions. */
  uint32_t count() {
    return dram_buffer_.size();
  }
  // Insert dependency push of load
  void DepPop(int from, int to) {
    // NOTE: This instruction executes on queue[to]
    if (from < to) {
      if (pending_pop_prev_[to]) {
        this->CommitPendingPop(to);
      }
      pending_pop_prev_[to] = 1;
    } else {
      if (pending_pop_next_[to]) {
        this->CommitPendingPop(to);
      }
      pending_pop_next_[to] = 1;
    }
    // Impossible condition
    CHECK(from != kLoadStage || to != kStoreStage);
    CHECK(from != kStoreStage || to != kLoadStage);
  }
  // Insert dependency push of load
  void DepPush(int from, int to) {
    // NOTE: this instruction executes on queue[from]
    this->CommitPendingPop(from);
    if (!dram_buffer_.empty()) {
      VTAMemInsn* mptr = reinterpret_cast<VTAMemInsn*>(&dram_buffer_.back());
      if (GetPipelineStage(mptr) == from) {
        if (from < to && !mptr->push_next_dep) {
          // push(LD->C) or push(C->ST)
          mptr->push_next_dep = true; return;
        } else if (from > to && !mptr->push_prev_dep) {
          // push(C->LD) or push(ST->C)
          mptr->push_prev_dep = true; return;
        }
      }
    }
    if (from < to) {
      // Push next dep
      PushNoop(from, false, true, false, false);
    } else {
      // Push prev dep
      PushNoop(from, true, false, false, false);
    }
  }
  // Create a new instruction for a GEMM stage
  VTAGemInsn* CreateGemInsn() {
    return reinterpret_cast<VTAGemInsn*>(
        Create(kComputeStage));
  }
  // Create a new instruction for a ALU stage
  VTAAluInsn* CreateAluInsn() {
    return reinterpret_cast<VTAAluInsn*>(
        Create(kComputeStage));
  }
  // Create a new instruction for a memory stage
  VTAMemInsn* CreateMemInsn(int memory_type) {
    return reinterpret_cast<VTAMemInsn*>(
        Create(GetMemPipelineStage(memory_type)));
  }
  // create a new instruction for a store stage
  VTAMemInsn* CreateStoreInsn() {
    return reinterpret_cast<VTAMemInsn*>(
        Create(kStoreStage));
  }
  // Rewrite instruction stream to force serial execution
  void RewriteForceSerial() {
    int insn_count = count();
    VTAMemInsn* mem_ptr = reinterpret_cast<VTAMemInsn*>(data());
    VTAMemInsn* mem_last_store_ptr = nullptr;
    VTAMemInsn* mem_last_ptr = nullptr;
    for (int i = 1; i < insn_count; ++i) {
      PipelineStage prev = GetPipelineStageAll(mem_ptr + i - 1);
      PipelineStage now = GetPipelineStageAll(mem_ptr + i);
      if (prev == kLoadStage && now == kComputeStage) {
        mem_ptr[i - 1].push_prev_dep = false;
        mem_ptr[i - 1].push_next_dep = true;
        mem_ptr[i].pop_prev_dep = true;
        mem_ptr[i].pop_next_dep = false;
      } else if (prev == kComputeStage && now == kLoadStage) {
        mem_ptr[i - 1].push_prev_dep = true;
        mem_ptr[i - 1].push_next_dep = false;
        mem_ptr[i].pop_prev_dep = false;
        mem_ptr[i].pop_next_dep = true;
      } else if (prev == kStoreStage && now == kComputeStage) {
        mem_ptr[i - 1].push_prev_dep = true;
        mem_ptr[i - 1].push_next_dep = false;
        mem_ptr[i].pop_prev_dep = false;
        mem_ptr[i].pop_next_dep = true;
      } else if (prev == kComputeStage && now == kStoreStage) {
        mem_ptr[i - 1].push_prev_dep = false;
        mem_ptr[i - 1].push_next_dep = true;
        mem_ptr[i].pop_prev_dep = true;
        mem_ptr[i].pop_next_dep = false;
      } else {
        mem_ptr[i - 1].push_prev_dep = false;
        mem_ptr[i - 1].push_next_dep = false;
        mem_ptr[i].pop_prev_dep = false;
        mem_ptr[i].pop_next_dep = false;
      }
      if (now == kStoreStage) {
        mem_last_store_ptr = &mem_ptr[i];
      }
      mem_last_ptr = &mem_ptr[i];
    }
    // set dependency to make sure all core instruction get excuted
    // before last FINISH instruction
    if (mem_last_store_ptr && mem_last_ptr == mem_last_store_ptr) {
      mem_last_store_ptr->push_prev_dep = true;
      if (!pending_pop_next_[kComputeStage]) {
        DepPop(kStoreStage, kComputeStage);
      }
      CommitPendingPop(kComputeStage);
    } else {
        pending_pop_next_[kComputeStage] = 0;
    }
    DepPush(kComputeStage, kLoadStage);
    DepPop(kLoadStage, kComputeStage);
    if (!pending_pop_next_[kLoadStage]) {
      DepPop(kComputeStage, kLoadStage);
    }
    CommitPendingPop(kLoadStage);
    DepPush(kLoadStage, kComputeStage);
    CommitPendingPop(kComputeStage);
  }
  // Helper function: Get Opcode string
  const char* getOpcodeString(int opcode, bool use_imm) {
      // The string name
      if (opcode == VTA_ALU_OPCODE_MIN) {
          if (use_imm) {
              return "min imm";
          } else {
              return "min";
          }
      } else if (opcode == VTA_ALU_OPCODE_MAX) {
          if (use_imm) {
              return "max imm";
          } else {
              return "max";
          }
      } else if (opcode == VTA_ALU_OPCODE_ADD) {
          if (use_imm) {
              return "add imm";
          } else {
              return "add";
          }
      } else if (opcode == VTA_ALU_OPCODE_SHR) {
          return "shr";
      }

      return "unknown op";
  }
  // Dump instructions in the queue
  void DumpInsn() {
    // Keep tabs on dependence queues
    int l2g_queue = 0;
    int g2l_queue = 0;
    int s2g_queue = 0;
    int g2s_queue = 0;
    // Converter
    union VTAInsn c;
    // Iterate over all instructions
    int insn_count = count();
    const VTAGenericInsn* insn = data();
    printf("There are %u instructions\n", insn_count);
    for (int i = 0; i < insn_count; ++i) {
      // Fetch instruction and decode opcode
      c.generic = insn[i];
      printf("INSTRUCTION %u: ", i);
      if (c.mem.opcode == VTA_OPCODE_LOAD || c.mem.opcode == VTA_OPCODE_STORE) {
        if (c.mem.x_size == 0) {
          if (c.mem.opcode == VTA_OPCODE_STORE) {
            printf("NOP-STORE-STAGE\n");
          } else if (GetMemPipelineStage(c.mem.memory_type) == kComputeStage) {
            printf("NOP-COMPUTE-STAGE\n");
          } else {
            printf("NOP-MEMORY-STAGE\n");
          }
          printf("\tdep - pop prev: %d, pop next: %d, push prev: %d, push next: %d\n",
                 static_cast<int>(c.mem.pop_prev_dep),
                 static_cast<int>(c.mem.pop_next_dep),
                 static_cast<int>(c.mem.push_prev_dep),
                 static_cast<int>(c.mem.push_next_dep));
          // Count status in queues
          if (c.mem.opcode == VTA_OPCODE_STORE) {
            CHECK(c.mem.pop_next_dep == false);
            CHECK(c.mem.push_next_dep == false);
            if (c.mem.pop_prev_dep) g2s_queue--;
            if (c.mem.push_prev_dep) s2g_queue++;
          } else if (c.mem.opcode == VTA_OPCODE_LOAD &&
                     (c.mem.memory_type == VTA_MEM_ID_INP ||
                      c.mem.memory_type == VTA_MEM_ID_WGT) ) {
            CHECK(c.mem.pop_prev_dep == false);
            CHECK(c.mem.push_prev_dep == false);
            if (c.mem.pop_next_dep) g2l_queue--;
            if (c.mem.push_next_dep) l2g_queue++;
          } else {
            if (c.mem.pop_prev_dep) l2g_queue--;
            if (c.mem.push_prev_dep) g2l_queue++;
            if (c.mem.pop_next_dep) s2g_queue--;
            if (c.mem.push_next_dep) g2s_queue++;
          }
          printf("\tl2g_queue = %d, g2l_queue = %d\n", l2g_queue, g2l_queue);
          printf("\ts2g_queue = %d, g2s_queue = %d\n", s2g_queue, g2s_queue);
          continue;
        }
        // Print instruction field information
        if (c.mem.opcode == VTA_OPCODE_LOAD) {
          printf("LOAD ");
          if (c.mem.memory_type == VTA_MEM_ID_UOP) printf("UOP\n");
          if (c.mem.memory_type == VTA_MEM_ID_WGT) printf("WGT\n");
          if (c.mem.memory_type == VTA_MEM_ID_INP) printf("INP\n");
          if (c.mem.memory_type == VTA_MEM_ID_ACC) printf("ACC\n");
        }
        if (c.mem.opcode == VTA_OPCODE_STORE) {
          printf("STORE:\n");
        }
        printf("\tdep - pop prev: %d, pop next: %d, push prev: %d, push next: %d\n",
               static_cast<int>(c.mem.pop_prev_dep),
               static_cast<int>(c.mem.pop_next_dep),
               static_cast<int>(c.mem.push_prev_dep),
               static_cast<int>(c.mem.push_next_dep));
        printf("\tDRAM: 0x%08x, SRAM:0x%04x\n",
               static_cast<int>(c.mem.dram_base),
               static_cast<int>(c.mem.sram_base));
        printf("\ty: size=%d, pad=[%d, %d]\n",
               static_cast<int>(c.mem.y_size),
               static_cast<int>(c.mem.y_pad_0),
               static_cast<int>(c.mem.y_pad_1));
        printf("\tx: size=%d, stride=%d, pad=[%d, %d]\n",
               static_cast<int>(c.mem.x_size),
               static_cast<int>(c.mem.x_stride),
               static_cast<int>(c.mem.x_pad_0),
               static_cast<int>(c.mem.x_pad_1));
      } else if (c.mem.opcode == VTA_OPCODE_GEMM) {
        // Print instruction field information
        printf("GEMM\n");

        printf("\tdep - pop prev: %d, pop next: %d, push prev: %d, push next: %d\n",
               static_cast<int>(c.mem.pop_prev_dep),
               static_cast<int>(c.mem.pop_next_dep),
               static_cast<int>(c.mem.push_prev_dep),
               static_cast<int>(c.mem.push_next_dep));
        printf("\treset_out: %d\n", static_cast<int>(c.gemm.reset_reg));
        printf("\trange (%d, %d)\n",
               static_cast<int>(c.gemm.uop_bgn),
               static_cast<int>(c.gemm.uop_end));
        printf("\touter loop - iter: %d, wgt: %d, inp: %d, acc: %d\n",
               static_cast<int>(c.gemm.iter_out),
               static_cast<int>(c.gemm.wgt_factor_out),
               static_cast<int>(c.gemm.src_factor_out),
               static_cast<int>(c.gemm.dst_factor_out));
        printf("\tinner loop - iter: %d, wgt: %d, inp: %d, acc: %d\n",
               static_cast<int>(c.gemm.iter_in),
               static_cast<int>(c.gemm.wgt_factor_in),
               static_cast<int>(c.gemm.src_factor_in),
               static_cast<int>(c.gemm.dst_factor_in));
      } else if (c.mem.opcode == VTA_OPCODE_XP_GEMM) {
        // Print instruction field information
        printf("XP GEMM\n");

        printf("\tdep - pop prev: %d, pop next: %d, push prev: %d, push next: %d\n",
               static_cast<int>(c.mem.pop_prev_dep),
               static_cast<int>(c.mem.pop_next_dep),
               static_cast<int>(c.mem.push_prev_dep),
               static_cast<int>(c.mem.push_next_dep));
        printf("\treset_out: %d\n", static_cast<int>(c.gemm.reset_reg));
        printf("\trange (%d, %d)\n",
               static_cast<int>(c.gemm.uop_bgn),
               static_cast<int>(c.gemm.uop_end));
        printf("\touter loop - iter: %d, wgt: %d, inp: %d, acc: %d\n",
               static_cast<int>(c.gemm.iter_out),
               static_cast<int>(c.gemm.wgt_factor_out),
               static_cast<int>(c.gemm.src_factor_out),
               static_cast<int>(c.gemm.dst_factor_out));
        printf("\tinner loop - iter: %d, wgt: %d, inp: %d, acc: %d\n",
               static_cast<int>(c.gemm.iter_in),
               static_cast<int>(c.gemm.wgt_factor_in),
               static_cast<int>(c.gemm.src_factor_in),
               static_cast<int>(c.gemm.dst_factor_in));
      } else if (c.mem.opcode == VTA_OPCODE_ALU) {
        // Print instruction field information
        printf("ALU - %s\n", getOpcodeString(c.alu.alu_opcode, c.alu.use_imm));
        printf("\tdep - pop prev: %d, pop next: %d, push prev: %d, push next: %d\n",
               static_cast<int>(c.mem.pop_prev_dep),
               static_cast<int>(c.mem.pop_next_dep),
               static_cast<int>(c.mem.push_prev_dep),
               static_cast<int>(c.mem.push_next_dep));
        printf("\treset_out: %d\n", static_cast<int>(c.alu.reset_reg));
        printf("\trange (%d, %d)\n",
               static_cast<int>(c.alu.uop_bgn),
               static_cast<int>(c.alu.uop_end));
        printf("\touter loop - iter: %d, dst: %d, src: %d\n",
               static_cast<int>(c.alu.iter_out),
               static_cast<int>(c.alu.dst_factor_out),
               static_cast<int>(c.alu.src_factor_out));
        printf("\tinner loop - iter: %d, dst: %d, src: %d\n",
               static_cast<int>(c.alu.iter_in),
               static_cast<int>(c.alu.dst_factor_in),
               static_cast<int>(c.alu.src_factor_in));
      } else if (c.mem.opcode == VTA_OPCODE_FINISH) {
        printf("FINISH\n");
      }

      // Count status in queues
      if (c.mem.opcode == VTA_OPCODE_LOAD || c.mem.opcode == VTA_OPCODE_STORE) {
        if (c.mem.opcode == VTA_OPCODE_STORE) {
            CHECK(c.mem.pop_next_dep == false);
            CHECK(c.mem.push_next_dep == false);
            if (c.mem.pop_prev_dep) g2s_queue--;
            if (c.mem.push_prev_dep) s2g_queue++;
        } else if (c.mem.opcode == VTA_OPCODE_LOAD &&
                   (c.mem.memory_type == VTA_MEM_ID_INP ||
                    c.mem.memory_type == VTA_MEM_ID_WGT) ) {
            CHECK(c.mem.pop_prev_dep == false);
            CHECK(c.mem.push_prev_dep == false);
            if (c.mem.pop_next_dep) g2l_queue--;
            if (c.mem.push_next_dep) l2g_queue++;
        } else {
            if (c.mem.pop_prev_dep) l2g_queue--;
            if (c.mem.push_prev_dep) g2l_queue++;
            if (c.mem.pop_next_dep) s2g_queue--;
            if (c.mem.push_next_dep) g2s_queue++;
        }
      } else if (c.mem.opcode == VTA_OPCODE_GEMM ||
                c.mem.opcode == VTA_OPCODE_XP_GEMM ||
                 c.mem.opcode == VTA_OPCODE_ALU) {
        // Print instruction field information
        if (c.gemm.pop_prev_dep) l2g_queue--;
        if (c.gemm.push_prev_dep) g2l_queue++;
        if (c.gemm.pop_next_dep) s2g_queue--;
        if (c.gemm.push_next_dep) g2s_queue++;
      }
      printf("\tl2g_queue = %d, g2l_queue = %d\n", l2g_queue, g2l_queue);
      printf("\ts2g_queue = %d, g2s_queue = %d\n", s2g_queue, g2s_queue);
    }
  }
  // Commit all pending pop of corresponding stage
  void CommitPendingPop(int stage) {
    // Handle the LD<->compute queue
    // NOTE: pop executes on target(stage)
    CHECK(stage > 0 && stage < 4);
    if (pending_pop_prev_[stage] ||
        pending_pop_next_[stage]) {
      PushNoop(stage, false, false,
               pending_pop_prev_[stage],
               pending_pop_next_[stage]);
      pending_pop_prev_[stage] = 0;
      pending_pop_next_[stage] = 0;
    }
  }
  void CommitPending() {
    for (int i = kLoadStage; i <= kStoreStage; ++i) {
      CommitPendingPop(i);
    }
  }
  bool PendingPop() {
    for (int i = kLoadStage; i <= kStoreStage; ++i) {
      if (pending_pop_prev_[i]) return true;
      if (pending_pop_next_[i]) return true;
    }
    return false;
  }
  void AutoReadBarrier() {
    ReadBarrier();
  }
  /*! \brief Writer barrier to make sure that data written by CPU is visible to VTA. */
  void ReadBarrier() {
    CHECK(fpga_buff_ != nullptr);
    CHECK(fpga_buff_phy_);
    uint32_t buff_size = dram_buffer_.size() * elem_bytes_;
    CHECK(buff_size <= kMaxBytes);
    // Copy contents of DRAM buffer to FPGA buff
    VTAMemCopyFromHost(fpga_buff_,
                       dram_buffer_.data(),
                       buff_size);
    // Flush if we're using a shared memory system
    // and if interface is non-coherent
    if (!coherent_ && always_cache_) {
      VTAFlushCache(fpga_buff_,
                    fpga_buff_phy_,
                    buff_size);
    }
  }

 protected:
  /*! \return Add new instruction to the buffer. */
  VTAGenericInsn* NextInsn() {
    //#### JO changed (2026-11-11): zeroed as the zcu102 queue (dat_queue.h, 2026-11-04): the pad bits now carry rq_*,
    //#### alu_op_ext and lut_en, and the simulator runs an instruction with any of them through the ALU reference model
    // VTAGenericInsn insn;
    VTAGenericInsn insn;
    memset(&insn, 0, sizeof(insn));
    dram_buffer_.push_back(insn);
    return &dram_buffer_.back();
  }
  // Create a new instruction for a given stage
  VTAGenericInsn* Create(PipelineStage stage) {
    VTAGenericInsn* gptr = NextInsn();
    VTAMemInsn* mptr = reinterpret_cast<VTAMemInsn*>(gptr);
    mptr->pop_prev_dep = pending_pop_prev_[stage];
    mptr->pop_next_dep = pending_pop_next_[stage];
    mptr->push_prev_dep = false;
    mptr->push_next_dep = false;
    pending_pop_prev_[stage] = 0;
    pending_pop_next_[stage] = 0;
    return gptr;
  }
  // Get stage of the memory
  static PipelineStage GetMemPipelineStage(int memory_type) {
    if (memory_type == VTA_MEM_ID_ACC) return kComputeStage;
    if (memory_type == VTA_MEM_ID_UOP) return kComputeStage;
    return kLoadStage;
  }
  // Get stage of the computation
  static PipelineStage GetPipelineStage(VTAMemInsn* insn) {
    if (insn->opcode == VTA_OPCODE_GEMM) return kComputeStage;
    if (insn->opcode == VTA_OPCODE_XP_GEMM) return kComputeStage;
    if (insn->opcode == VTA_OPCODE_ALU) return kComputeStage;
    if (insn->opcode == VTA_OPCODE_LOAD) {
      if (insn->x_size == 0) return kNoneStage;
      if (insn->memory_type == VTA_MEM_ID_ACC) return kComputeStage;
      if (insn->memory_type == VTA_MEM_ID_UOP) return kComputeStage;
      return kLoadStage;
    }
    if (insn->opcode == VTA_OPCODE_STORE) {
      // FIXME: Right now memory_type is a 2-bit field which means that
      //        VTA_MEM_ID_OUT will appear as 0. For now we'll refrain from
      //        checking the memory_type to avoid an CHECK error...
      return kStoreStage;
    }
    LOG(FATAL) << "not reached";
    return kNoneStage;
  }

  // Get stage of memory and computation
  static PipelineStage GetPipelineStageAll(VTAMemInsn* insn) {
      PipelineStage stage = GetPipelineStage(insn);
      if (stage != kNoneStage) return stage;
      return GetMemPipelineStage(insn->memory_type);
  }

  // Push no-op
  void PushNoop(int stage,
                bool push_prev_dep, bool push_next_dep,
                bool pop_prev_dep, bool pop_next_dep) {
    VTAMemInsn* insn = reinterpret_cast<VTAMemInsn*>(NextInsn());
    insn->opcode = (stage == kStoreStage ? VTA_OPCODE_STORE : VTA_OPCODE_LOAD);
    insn->push_prev_dep = push_prev_dep;
    insn->push_next_dep = push_next_dep;
    insn->pop_prev_dep = pop_prev_dep;
    insn->pop_next_dep = pop_next_dep;
    insn->sram_base = 0;
    insn->dram_base = 0;
    insn->y_size = 0;
    insn->x_size = 0;
    insn->x_stride = 0;
    insn->y_pad_0 = 0;
    insn->y_pad_1 = 0;
    insn->x_pad_0 = 0;
    insn->x_pad_1 = 0;
    insn->memory_type = (stage == kLoadStage ? VTA_MEM_ID_INP : VTA_MEM_ID_UOP);
  }

 private:
  // Pending pop of each isntruction queue, qid=0 is not used
  int pending_pop_prev_[4];
  int pending_pop_next_[4];
  static constexpr int kElemBytes = sizeof(VTAGenericInsn);
  static constexpr int kMaxElems = kMaxBytes / kElemBytes;
};

/*!
 * \brief The command queue object that handles the request.
 */
class CommandQueue {
 public:
  //#### JO added (2026-11-11, ALU extension): ALU rq_* / lut_en of the instructions pushed from now on.
  //#### JO changed (2026-11-14): GEMM rq_* too (sim_driver.cc keeps an out buffer as the hardware; was: not simulated)
  bool alu_lut_ = false, rq_en_ = false;
  int rq_round_ = 0, rq_shift_ = 0, rq_lo_ = 0, rq_hi_ = 0;
  void SetAluLut(int en) { alu_lut_ = en != 0; }
  //#### JO added (2026-12-12, "_opg"): out_page of the GEMM instructions pushed from now on (VTASetOutPage)
  int out_page_ = 0;
  void SetOutPage(int p) { out_page_ = p & 1; }
  //#### JO added (2026-12-12, "_bf"): bias_add / bias_base of the GEMM instructions pushed from now on (VTASetBiasAdd)
  int bias_add_ = 0; uint32_t bias_base_ = 0;
  void SetBiasAdd(int en, uint32_t base) { bias_add_ = en != 0; bias_base_ = en ? base : 0; }
  void SetRequant(int en, int round, int shift, int lo, int hi) {
    rq_en_ = en != 0; rq_round_ = round; rq_shift_ = shift; rq_lo_ = lo; rq_hi_ = hi;
  }
  //#### JO added (2026-12-10, "_rqa"): rq_acc of the ALU instructions (VTARequantAcc)
  bool rq_acc_ = false;
  void SetRequantAcc(int en) { rq_acc_ = en != 0; }
 public:
  CommandQueue(int index=0) {
    this->InitSpace(index);
  }
  void InitSpace(int index=0) {
    uop_queue_.InitSpace();
    insn_queue_.InitSpace();
    device_ = VTADeviceAlloc(index);
    CHECK(device_ != nullptr);
  }

  ~CommandQueue() {
    VTADeviceFree(device_);
  }

  uint32_t GetElemBytes(uint32_t memory_id) {
    uint32_t elem_bytes = 0;
    switch (memory_id) {
      case VTA_MEM_ID_UOP:
          elem_bytes = VTA_UOP_ELEM_BYTES;
          break;
      case VTA_MEM_ID_INP:
          elem_bytes = VTA_INP_ELEM_BYTES;
          break;
      case VTA_MEM_ID_WGT:
          elem_bytes = VTA_WGT_ELEM_BYTES;
          break;
      case VTA_MEM_ID_ACC:
          elem_bytes = VTA_ACC_ELEM_BYTES;
          break;
      case VTA_MEM_ID_OUT:
          elem_bytes = VTA_OUT_ELEM_BYTES;
          break;
      default:
          LOG(FATAL) << "Memory id not recognized:" << memory_id;
          break;
    }
    /*
     * elements size should not larger than VTA_PAGE_BYTES.
     *
     */
    CHECK_GE(VTA_PAGE_BYTES, elem_bytes);
    return elem_bytes;
  }

  void LoadBuffer2D(void* src_dram_addr,
                    uint32_t src_elem_offset,
                    uint32_t x_size,
                    uint32_t y_size,
                    uint32_t x_stride,
                    uint32_t x_pad_before,
                    uint32_t y_pad_before,
                    uint32_t x_pad_after,
                    uint32_t y_pad_after,
                    uint32_t dst_sram_index,
                    uint32_t dst_memory_type) {
    VTAMemInsn* insn = insn_queue_.CreateMemInsn(dst_memory_type);
    insn->opcode = VTA_OPCODE_LOAD;
    insn->memory_type = dst_memory_type;
    insn->sram_base = dst_sram_index;
    DataBuffer* src = DataBuffer::FromHandle(src_dram_addr);
    insn->dram_base = src->phy_addr() / GetElemBytes(dst_memory_type) + src_elem_offset;
    insn->y_size = y_size;
    insn->x_size = x_size;
    insn->x_stride = x_stride;
    insn->y_pad_0 = y_pad_before;
    insn->y_pad_1 = y_pad_after;
    insn->x_pad_0 = x_pad_before;
    insn->x_pad_1 = x_pad_after;
    this->CheckInsnOverFlow();
  }

  void StoreBuffer2D(uint32_t src_sram_index,
                     uint32_t src_memory_type,
                     void* dst_dram_addr,
                     uint32_t dst_elem_offset,
                     uint32_t x_size,
                     uint32_t y_size,
                     uint32_t x_stride) {
    VTAMemInsn* insn = insn_queue_.CreateStoreInsn();
    insn->opcode = VTA_OPCODE_STORE;
    insn->memory_type = src_memory_type;
    insn->sram_base = src_sram_index;
    DataBuffer* dst = DataBuffer::FromHandle(dst_dram_addr);
    insn->dram_base = dst->phy_addr() / GetElemBytes(src_memory_type) + dst_elem_offset;
    insn->y_size = y_size;
    insn->x_size = x_size;
    insn->x_stride = x_stride;
    insn->y_pad_0 = 0;
    insn->y_pad_1 = 0;
    insn->x_pad_0 = 0;
    insn->x_pad_1 = 0;
    //#### JO added (2026-12-11, VTASetStoreResidual, "_sr"): as the zcu102 runtime (sim_driver.cc RunStore adds the residual)
    if (sres_out_ && dst == sres_out_) {
      insn->pad_0 = (uint32_t)(sres_buf_->phy_addr() / GetElemBytes(src_memory_type) + dst_elem_offset);
      insn->pad_1 = sres_cfg_;
    } else {
      insn->pad_0 = 0;
      insn->pad_1 = 0;
    }
    insn->spool = spool_;   //#### JO added (2026-12-13, VTASetStorePool, "_sp")
    this->CheckInsnOverFlow();
  }
  uint32_t spool_ = 0;   //#### JO added (2026-12-13, "_sp")
  void SetStorePool(uint32_t cfg) { spool_ = cfg; }
  DataBuffer *sres_out_{nullptr}, *sres_buf_{nullptr};
  uint64_t sres_cfg_{0};
  void SetStoreResidual(void *out, void *res, uint64_t cfg) {
    sres_out_ = out && res ? DataBuffer::FromHandle(out) : nullptr;
    sres_buf_ = res ? DataBuffer::FromHandle(res) : nullptr;
    sres_cfg_ = cfg;
  }

  void DepPush(int from_qid, int to_qid) {
    insn_queue_.DepPush(from_qid, to_qid);
  }

  void DepPop(int from_qid, int to_qid) {
    insn_queue_.DepPop(from_qid, to_qid);
  }

  void ReadBarrier(void* buffer, uint32_t elem_bits, uint32_t start, uint32_t extent) {
    if (!(debug_flag_ & VTA_DEBUG_SKIP_READ_BARRIER)) {
      uint32_t elem_bytes = (elem_bits + 8 - 1) / 8;
      DataBuffer::FromHandle(buffer)->FlushCache(
          elem_bytes * start, elem_bytes * extent);
    }
  }

  void WriteBarrier(void* buffer, uint32_t elem_bits, uint32_t start, uint32_t extent) {
    if (!(debug_flag_ & VTA_DEBUG_SKIP_WRITE_BARRIER)) {
      uint32_t elem_bytes = (elem_bits + 8 - 1) / 8;
      DataBuffer::FromHandle(buffer)->InvalidateCache(
          elem_bytes * start, elem_bytes * extent);
    }
  }

  void Synchronize(uint32_t wait_cycles) {
    // Insert dependences to force serialization
    if (debug_flag_ & VTA_DEBUG_FORCE_SERIAL) {
      insn_queue_.RewriteForceSerial();
    } else {
      // This will issue finish after last store finishes
      insn_queue_.DepPush(kStoreStage, kComputeStage);
      insn_queue_.DepPush(kLoadStage, kComputeStage);
      insn_queue_.DepPop(kStoreStage, kComputeStage);
      insn_queue_.DepPop(kLoadStage, kComputeStage);
      insn_queue_.CommitPendingPop(kComputeStage);
    }
    // NOTE: FINISH cannot contain pop
    VTAGemInsn* insn = insn_queue_.CreateGemInsn();
    insn->opcode = VTA_OPCODE_FINISH;
    CHECK(!insn_queue_.PendingPop());
    // Check if there are no instruction to execute at all
    if (insn_queue_.count() == 0) return;
    // Synchronization for the queues
    uop_queue_.AutoReadBarrier();
    insn_queue_.AutoReadBarrier();
    // Dump instructions if debug enabled
    if (debug_flag_ & VTA_DEBUG_DUMP_INSN) {
      insn_queue_.DumpInsn();
    }
    // Make sure that the last instruction is a finish instruction
    CHECK(reinterpret_cast<VTAMemInsn*>(
        insn_queue_.data())[insn_queue_.count()-1].opcode == VTA_OPCODE_FINISH);

    // Make sure that we don't exceed contiguous physical memory limits
    CHECK(insn_queue_.count() * sizeof(VTAGenericInsn) < VTA_MAX_XFER);
    int timeout = VTADeviceRun(
        device_,
        insn_queue_.dram_phy_addr(),
        insn_queue_.count(),
        wait_cycles);
    CHECK_EQ(timeout, 0);
    // Reset buffers
    uop_queue_.Reset();
    insn_queue_.Reset();
  }

  // Get record kernel
  UopKernel* record_kernel() const {
    if(record_kernel_ == nullptr)
      printf("hihi");
    CHECK(record_kernel_ != nullptr);
    return record_kernel_;
  }

  // Set debug flag
  void SetDebugFlag(int debug_flag) {
    debug_flag_ = debug_flag;
  }

  void PushGEMMOp(void** uop_handle,
                  int (*finit)(void*,VTACommandHandle cmd),
                  void* signature,
                  int nbytes) {
    UopKernelMap** uptr = reinterpret_cast<UopKernelMap**>(uop_handle);
    if (uptr[0] == nullptr) {
      uptr[0] = new UopKernelMap();
    }
    UopKernel** kptr = uptr[0]->Get(signature, nbytes);
    if (kptr[0] == nullptr) {
      record_kernel_ = new UopKernel(static_cast<char*>(signature), nbytes);
      CHECK_EQ((*finit)(signature,this), 0);
      kptr[0] = static_cast<UopKernel*>(record_kernel_);
      if (debug_flag_ & VTA_DEBUG_DUMP_UOP) {
        record_kernel_->Dump();
      }
      record_kernel_ = nullptr;
    }
    this->PushGEMMOp(static_cast<UopKernel*>(kptr[0]));
    this->CheckInsnOverFlow();
  }

  void PushXPGEMMOp(void** uop_handle,
                  int (*finit)(void*,VTACommandHandle cmd),
                  void* signature,
                  int nbytes) {
    UopKernelMap** uptr = reinterpret_cast<UopKernelMap**>(uop_handle);
    if (uptr[0] == nullptr) {
      uptr[0] = new UopKernelMap();
    }
    UopKernel** kptr = uptr[0]->Get(signature, nbytes);
    if (kptr[0] == nullptr) {
      record_kernel_ = new UopKernel(static_cast<char*>(signature), nbytes);
      CHECK_EQ((*finit)(signature,this), 0);
      kptr[0] = static_cast<UopKernel*>(record_kernel_);
      if (debug_flag_ & VTA_DEBUG_DUMP_UOP) {
        record_kernel_->Dump();
      }
      record_kernel_ = nullptr;
    }
    this->PushXPGEMMOp(static_cast<UopKernel*>(kptr[0]));
    this->CheckInsnOverFlow();
  }

  void PushALUUop(void** uop_handle,
                  int (*finit)(void*,VTACommandHandle cmd),
                  void* signature,
                  int nbytes) {
    UopKernelMap** uptr = reinterpret_cast<UopKernelMap**>(uop_handle);
    if (uptr[0] == nullptr) {
      uptr[0] = new UopKernelMap();
    }
    UopKernel** kptr = uptr[0]->Get(signature, nbytes);
    if (kptr[0] == nullptr) {
      record_kernel_ = new UopKernel(static_cast<char*>(signature), nbytes);
      CHECK_EQ((*finit)(signature,this), 0);
      kptr[0] = static_cast<UopKernel*>(record_kernel_);
      if (debug_flag_ & VTA_DEBUG_DUMP_UOP) {
        record_kernel_->Dump();
      }
      record_kernel_ = nullptr;
    }
    this->PushALUUop(static_cast<UopKernel*>(kptr[0]));
    this->CheckInsnOverFlow();
  }

  static std::shared_ptr<CommandQueue>& ThreadLocal(uint32_t index) {
    static std::shared_ptr<CommandQueue> inst0 =
        std::make_shared<CommandQueue>(0);
    static std::shared_ptr<CommandQueue> inst1 =
        std::make_shared<CommandQueue>(1);
    static std::shared_ptr<CommandQueue> inst2 =
        std::make_shared<CommandQueue>(2);
    static std::shared_ptr<CommandQueue> inst3 =
        std::make_shared<CommandQueue>(3);

    if (inst0 == nullptr) {
      inst0 = std::make_shared<CommandQueue>(0);
    }
    if (inst1 == nullptr) {
      inst1 = std::make_shared<CommandQueue>(1);
    }
    if (inst2 == nullptr) {
      inst2 = std::make_shared<CommandQueue>(2);
    }
    if (inst3 == nullptr) {
      inst3 = std::make_shared<CommandQueue>(3);
    }

    if(index==0) return inst0;
    if(index==1) return inst1;
    if(index==2) return inst2;
    if(index==3) return inst3;
    return inst0;
  }

  static void Shutdown(uint32_t index) {
    ThreadLocal(index).reset();
  }

  void ResetUopQueue(){
    uop_queue_.UopReset();
  }

 private:
  // Push GEMM uop to the command buffer
  void PushGEMMOp(UopKernel* kernel) {
    uop_queue_.Push(kernel,
                    [this]() { this->AutoSync(); });
    if (uop_queue_.pending()) {
      VTAMemInsn* insn = insn_queue_.CreateMemInsn(VTA_MEM_ID_UOP);
      insn->opcode = VTA_OPCODE_LOAD;
      uop_queue_.FlushUopLoad(insn);
    }
    VTAGemInsn* insn = insn_queue_.CreateGemInsn();
    insn->opcode = VTA_OPCODE_GEMM;
    //#### JO changed (2026-12-09, docs/evta_gemm_32x32.md §7): reset_out 2 = bias reset, as the zcu102 queue
    //insn->reset_reg = kernel->reset_out_;
    insn->reset_reg = kernel->reset_out_ == 2 ? 1 : kernel->reset_out_;
    insn->bias_reset = kernel->reset_out_ == 2;
    insn->dw_win = kernel->dw_;   //#### JO added (2026-11-24)
    insn->out_page = out_page_;   //#### JO added (2026-12-12)
    insn->bias_add = bias_add_; insn->bias_base = bias_base_;   //#### JO added (2026-12-12, "_bf")
    //#### JO added (2026-11-14): rq_* (VTARequant) on the GEMM too, as the zcu102 queue
    insn->rq_en = rq_en_;
    insn->rq_round = rq_en_ ? rq_round_ : 0;
    insn->rq_shift = rq_en_ ? rq_shift_ : 0;
    insn->rq_lo = rq_en_ ? rq_lo_ : 0;
    insn->rq_hi = rq_en_ ? rq_hi_ : 0;
    insn->uop_bgn = kernel->sram_begin_;
    insn->uop_end = kernel->sram_end_;
    const std::vector<UopKernel::LoopEntry> &loop = kernel->loop();
    if (loop.size() > 0) {
      insn->iter_out = loop[0].extent;
      insn->wgt_factor_out = loop[0].wgt_factor;
      insn->src_factor_out = loop[0].src_factor;
      insn->dst_factor_out = loop[0].dst_factor;
    } else {
      insn->iter_out = 1;
      insn->wgt_factor_out = 0;
      insn->src_factor_out = 0;
      insn->dst_factor_out = 0;
    }
    if (loop.size() > 1) {
      insn->iter_in = loop[1].extent;
      insn->wgt_factor_in = loop[1].wgt_factor;
      insn->src_factor_in = loop[1].src_factor;
      insn->dst_factor_in = loop[1].dst_factor;
    } else {
      insn->iter_in = 1;
      insn->wgt_factor_in = 0;
      insn->src_factor_in = 0;
      insn->dst_factor_in = 0;
    }
  }

  void PushXPGEMMOp(UopKernel* kernel) {
    uop_queue_.Push(kernel,
                    [this]() { this->AutoSync(); });
    if (uop_queue_.pending()) {
      VTAMemInsn* insn = insn_queue_.CreateMemInsn(VTA_MEM_ID_UOP);
      insn->opcode = VTA_OPCODE_LOAD;
      uop_queue_.FlushUopLoad(insn);
    }
    VTAGemInsn* insn = insn_queue_.CreateGemInsn();
    insn->opcode = VTA_OPCODE_XP_GEMM;
    insn->reset_reg = kernel->reset_out_;
    insn->uop_bgn = kernel->sram_begin_;
    insn->uop_end = kernel->sram_end_;
    const std::vector<UopKernel::LoopEntry> &loop = kernel->loop();
    if (loop.size() > 0) {
      insn->iter_out = loop[0].extent;
      insn->wgt_factor_out = loop[0].wgt_factor;
      insn->src_factor_out = loop[0].src_factor;
      insn->dst_factor_out = loop[0].dst_factor;
    } else {
      insn->iter_out = 1;
      insn->wgt_factor_out = 0;
      insn->src_factor_out = 0;
      insn->dst_factor_out = 0;
    }
    if (loop.size() > 1) {
      insn->iter_in = loop[1].extent;
      insn->wgt_factor_in = loop[1].wgt_factor;
      insn->src_factor_in = loop[1].src_factor;
      insn->dst_factor_in = loop[1].dst_factor;
    } else {
      insn->iter_in = 1;
      insn->wgt_factor_in = 0;
      insn->src_factor_in = 0;
      insn->dst_factor_in = 0;
    }
  }

  // Push ALU uop to the command buffer
  void PushALUUop(UopKernel* kernel) {
    uop_queue_.Push(kernel,
                    [this]() { this->AutoSync(); });
    if (uop_queue_.pending()) {
      VTAMemInsn* insn = insn_queue_.CreateMemInsn(VTA_MEM_ID_UOP);
      insn->opcode = VTA_OPCODE_LOAD;
      uop_queue_.FlushUopLoad(insn);
    }
    VTAAluInsn* insn = insn_queue_.CreateAluInsn();
    insn->opcode = VTA_OPCODE_ALU;
    insn->reset_reg = kernel->reset_out_;
    insn->uop_bgn = kernel->sram_begin_;
    insn->uop_end = kernel->sram_end_;
    insn->alu_opcode = kernel->opcode_;
    //#### JO added (2026-11-11, ALU extension): operations 4-11, rq_* (VTARequant) and lut_en (VTAAluLut) as the zcu102 queue
    insn->alu_op_ext = kernel->opcode_ >> VTA_ALU_OPCODE_BIT_WIDTH;
    insn->alu_op_ext2 = (kernel->opcode_ >> 4) & 1;   //#### JO (2026-11-15): operations 16-31
    insn->lut_en = alu_lut_;
    //#### JO added (2026-12-12): the ALU writes out on page 0 only: no ALU instruction while out page 1 is set
    if (out_page_) { fprintf(stderr, "vtalib: ALU instruction with out page 1 (VTASetOutPage)\n"); abort(); }
    insn->rq_en = rq_en_;
    insn->rq_round = rq_en_ ? rq_round_ : 0;
    insn->rq_shift = rq_en_ ? rq_shift_ : 0;
    insn->rq_lo = rq_en_ ? rq_lo_ : 0;
    insn->rq_hi = rq_en_ ? rq_hi_ : 0;
    insn->rq_acc = rq_en_ && rq_acc_;   //#### JO added (2026-12-10)
    insn->use_imm = kernel->use_imm_;
    insn->imm = kernel->imm_val_;
    const std::vector<UopKernel::LoopEntry> &loop = kernel->loop();
    if (loop.size() == 0) {
      insn->iter_out = 1;
      insn->dst_factor_out = 0;
      insn->src_factor_out = 0;
      insn->iter_in = 1;
      insn->dst_factor_in = 0;
      insn->src_factor_in = 0;
    } else if (loop.size() == 1) {
      insn->iter_out = 1;
      insn->dst_factor_out = 0;
      insn->src_factor_out = 0;
      insn->iter_in = loop[0].extent;
      insn->dst_factor_in = loop[0].dst_factor;
      insn->src_factor_in = loop[0].src_factor;
    } else {
      insn->iter_out = loop[0].extent;
      insn->dst_factor_out = loop[0].dst_factor;
      insn->src_factor_out = loop[0].src_factor;
      insn->iter_in = loop[1].extent;
      insn->dst_factor_in = loop[1].dst_factor;
      insn->src_factor_in = loop[1].src_factor;
    }
  }

  void CheckInsnOverFlow() {
    // At each API call, we can at most commit:
    // one pending store, one pending load, and one uop
    if ((insn_queue_.count() + 4) * sizeof(VTAGenericInsn) >= VTA_MAX_XFER) {
      this->AutoSync();
    }
  }
  // Auto sync when instruction overflow
  void AutoSync() {
    this->Synchronize(1 << 31);
  }

  // Internal debug flag
  int debug_flag_{0};
  // The kernel we are currently recording
  UopKernel* record_kernel_{nullptr};
  // Micro op queue
  UopQueue<VTA_MAX_XFER, kBufferCoherent, kAlwaysCache> uop_queue_;
  // instruction queue
  InsnQueue<VTA_MAX_XFER, kBufferCoherent, kAlwaysCache> insn_queue_;
  // Device handle
  VTADeviceHandle device_{nullptr};
};

}  // namespace vta

void* VTABufferAlloc(size_t size) {
  void *p = vta::DataBuffer::Alloc(size);
  //printf("%p : VTABufferAlloc: %d\n",p,size);
  return p;
}

//#### JO added (2026-11-25, docs/evta_dw_unit.md 8): called with every buffer VTABufferFree gets (VTABundle.cpp's depthwise
//#### window-weight cache drops its entry for that address; the pool can hand the address out again with other contents).
extern "C" {
void (*VTABufferFreeHook)(void *) = nullptr;
}

void VTABufferFree(void* buffer) {
  if (VTABufferFreeHook) VTABufferFreeHook(buffer);
  vta::DataBuffer::Free(vta::DataBuffer::FromHandle(buffer));
}

void VTABufferCopy(const void* from,
                   size_t from_offset,
                   void* to,
                   size_t to_offset,
                   size_t size,
                   int kind_mask) {
  vta::DataBuffer* from_buffer = nullptr;
  vta::DataBuffer* to_buffer = nullptr;

  if (kind_mask & 2) {
    from_buffer = vta::DataBuffer::FromHandle(from);
    from = from_buffer->virt_addr();
  }
  if (kind_mask & 1) {
    to_buffer = vta::DataBuffer::FromHandle(to);
    to = to_buffer->virt_addr();
  }

  if (from_buffer) {
    // This is an FPGA to host mem transfer
    from_buffer->InvalidateCache(from_offset, size);
    from_buffer->MemCopyToHost(static_cast<char*>(to) + to_offset,
                                   static_cast<const char*>(from) + from_offset,
                                   size);
  } else if (to_buffer) {
    // This is a host to FPGA mem transfer
    to_buffer->MemCopyFromHost(static_cast<char*>(to) + to_offset,
                               static_cast<const char*>(from) + from_offset,
                               size);
    to_buffer->FlushCache(to_offset, size);
  }
}

//#### JO added (2026-11-10): a buffer handle for bytes [offset, ...) of buffer, the same memory (the EVTA reads a part of
//#### an activation in place: the DeiT query heads, matmul_evta_qk); free it with VTABufferViewFree, not VTABufferFree
void* VTABufferView(void* buffer, size_t offset) {
  return vta::DataBuffer::View(vta::DataBuffer::FromHandle(buffer), offset);
}
void VTABufferViewFree(void* view) {
  delete vta::DataBuffer::FromHandle(view);
}

void* VTABufferGetVirtAddr(const void* buffer) {
  vta::DataBuffer* from_buffer = nullptr;

  from_buffer = vta::DataBuffer::FromHandle(buffer);
  return from_buffer->virt_addr();
}

//#### JO added: explicit cache maintenance API (mirrors lib/zcu102/api.cc)
void VTABufferFlush(void* buffer, size_t offset, size_t size) {
  vta::DataBuffer::FromHandle(buffer)->FlushCache(offset, size);
}

void VTABufferInvalidate(void* buffer, size_t offset, size_t size) {
  vta::DataBuffer::FromHandle(buffer)->InvalidateCache(offset, size);
}


VTACommandHandle VTATLSCommandHandle(uint32_t index) {
  return vta::CommandQueue::ThreadLocal(index).get();
}

void VTARuntimeShutdown(uint32_t index) {
  vta::CommandQueue::Shutdown(index);
}

void VTASetDebugMode(VTACommandHandle cmd, int debug_flag) {
  static_cast<vta::CommandQueue*>(cmd)->
      SetDebugFlag(debug_flag);
}

void* VTABufferCPUPtr(VTACommandHandle cmd, void* buffer) {
  return vta::DataBuffer::FromHandle(buffer)->virt_addr();
}

void VTAWriteBarrier(VTACommandHandle cmd,
                     void* buffer,
                     uint32_t elem_bits,
                     uint32_t start,
                     uint32_t extent) {
  static_cast<vta::CommandQueue*>(cmd)->
      WriteBarrier(buffer, elem_bits, start, extent);
}

void VTAReadBarrier(VTACommandHandle cmd,
                    void* buffer,
                    uint32_t elem_bits,
                    uint32_t start,
                    uint32_t extent) {
  static_cast<vta::CommandQueue*>(cmd)->
      ReadBarrier(buffer, elem_bits, start, extent);
}

void VTALoadBuffer2D(VTACommandHandle cmd,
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
                     uint32_t dst_memory_type) {
  static_cast<vta::CommandQueue*>(cmd)->
      LoadBuffer2D(src_dram_addr, src_elem_offset,
                   x_size, y_size, x_stride,
                   x_pad_before, y_pad_before,
                   x_pad_after, y_pad_after,
                   dst_sram_index, dst_memory_type);
}

void VTAStoreBuffer2D(VTACommandHandle cmd,
                      uint32_t src_sram_index,
                      uint32_t src_memory_type,
                      void* dst_dram_addr,
                      uint32_t dst_elem_offset,
                      uint32_t x_size,
                      uint32_t y_size,
                      uint32_t x_stride) {
  static_cast<vta::CommandQueue*>(cmd)->
      StoreBuffer2D(src_sram_index, src_memory_type,
                    dst_dram_addr, dst_elem_offset,
                    x_size, y_size, x_stride);
}

void VTAUopPush(VTACommandHandle cmdH,
                uint32_t mode,
                uint32_t reset_out,
                uint32_t dst_index,
                uint32_t src_index,
                uint32_t wgt_index,
                uint32_t opcode,
                uint32_t use_imm,
                int32_t imm_val) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()
      ->Push(mode, reset_out, dst_index, src_index,
             wgt_index, opcode, use_imm, imm_val);
}

//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.8): a paired 32 x 16 GEMM step (bitstreams "_k2")
void VTAUopPushK2(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()->PushK2(dst_index, src_index, wgt_index, wgt2_index);
}
//#### JO added (2026-12-07, docs/evta_gemm_2clk.md §10.9)
void VTAMarkWgtClipped(const void *buf) { (void)buf; }   //#### JO added (2026-12-08): the simulator has no weight clip

void VTAUopPushO2(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t kp) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()->PushO2(dst_index, src_index, wgt_index, wgt2_index, kp != 0);
}

//#### JO added (2026-12-09, docs/evta_gemm_32x32.md §6): a depthwise window step of two channel blocks (bitstreams "_o2" + "_dw")
void VTAUopPushDwO2(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t emit) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()->PushDwO2(dst_index, src_index, wgt_index, wgt2_index, emit != 0);
}

//#### JO added (2026-12-09, docs/evta_gemm_32x32.md §7): a reset / bias reset step of both acc halves (bitstreams "_o2")
void VTAUopPushResetO2(VTACommandHandle cmdH, uint32_t reset_out, uint32_t dst_index, uint32_t src_index) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()->PushResetO2(reset_out, dst_index, src_index);
}

//#### JO added (2026-11-24, docs/evta_dw_unit.md): a depthwise window step (bitstreams "_dw")
void VTAUopPushDw(VTACommandHandle cmdH, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t emit) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()->PushDw(dst_index, src_index, wgt_index, emit != 0);
}

void VTAUopLoopBegin(VTACommandHandle cmdH,
                     uint32_t extent,
                     uint32_t dst_factor,
                     uint32_t src_factor,
                     uint32_t wgt_factor) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()
      ->PushLoopBegin(extent, dst_factor, src_factor, wgt_factor);
}

void VTAUopLoopEnd(VTACommandHandle cmdH) {
  static_cast<vta::CommandQueue*>(cmdH)->record_kernel()
      ->PushLoopEnd();
}

int VTAPushGEMMOp(VTACommandHandle cmdH,
                  void** uop_handle,
                  int (*finit)(void*,VTACommandHandle cmdH),
                  void* signature,
                  int nbytes) {
  static_cast<vta::CommandQueue*>(cmdH)->
      PushGEMMOp(uop_handle, finit, signature, nbytes);
  return 0;
}

int VTAPushXPGEMMOp(VTACommandHandle cmdH,
                  void** uop_handle,
                  int (*finit)(void*,VTACommandHandle cmdH),
                  void* signature,
                  int nbytes) {
  static_cast<vta::CommandQueue*>(cmdH)->
      PushXPGEMMOp(uop_handle, finit, signature, nbytes);
  return 0;
}

int VTAPushALUOp(VTACommandHandle cmdH,
                 void** uop_handle,
                 int (*finit)(void*,VTACommandHandle cmd),
                 void* signature,
                 int nbytes) {
  static_cast<vta::CommandQueue*>(cmdH)->
      PushALUUop(uop_handle, finit, signature, nbytes);
  return 0;
}

//#### JO added (2026-11-11, ALU extension)
void VTARequant(VTACommandHandle cmd, int en, int round, int shift, int lo, int hi) {
  static_cast<vta::CommandQueue*>(cmd)->SetRequant(en, round, shift, lo, hi);
}
void VTAAluLut(VTACommandHandle cmd, int en) { static_cast<vta::CommandQueue*>(cmd)->SetAluLut(en); }
void VTARequantAcc(VTACommandHandle cmd, int en) { static_cast<vta::CommandQueue*>(cmd)->SetRequantAcc(en); }   //#### JO (2026-12-10)
void VTASetOutPage(VTACommandHandle cmd, int page) { static_cast<vta::CommandQueue*>(cmd)->SetOutPage(page); }   //#### JO (2026-12-12, "_opg")
//#### JO added (2026-12-15, EVTA_RUN_TAIL): board only (zcu102/cmd_queue.h): every run ends with its store barrier here
int VTATailOn(VTACommandHandle cmd) { return 0; }
uint32_t VTATailTake(VTACommandHandle cmd, uint64_t *info, int *from_prev) { return 0; }
void VTATailSet(VTACommandHandle cmd, uint32_t n, uint64_t info) {}
void VTASetBiasAdd(VTACommandHandle cmd, int en, uint32_t base) { static_cast<vta::CommandQueue*>(cmd)->SetBiasAdd(en, base); }   //#### JO (2026-12-12, "_bf")
void VTASetStorePool(VTACommandHandle cmd, uint32_t cfg) {   //#### JO (2026-12-13, "_sp")
  static_cast<vta::CommandQueue*>(cmd)->SetStorePool(cfg);
}
void VTASetStoreResidual(VTACommandHandle cmd, void *out, void *res, uint64_t cfg) {   //#### JO (2026-12-11, "_sr")
  static_cast<vta::CommandQueue*>(cmd)->SetStoreResidual(out, res, cfg);
}

int VTADepPush(VTACommandHandle cmd, int from_qid, int to_qid) {
  static_cast<vta::CommandQueue*>(cmd)->
      DepPush(from_qid, to_qid);
  return 0;
}

int VTADepPop(VTACommandHandle cmd, int from_qid, int to_qid) {
  static_cast<vta::CommandQueue*>(cmd)->
      DepPop(from_qid, to_qid);
  return 0;
}

void VTASynchronize(VTACommandHandle cmd, uint32_t wait_cycles) {
  static_cast<vta::CommandQueue*>(cmd)->
      Synchronize(wait_cycles);
}


void VTAPrintEnv() {

            printf("VTA_LOG_INP_WIDTH=%d\n",VTA_LOG_INP_WIDTH);
            printf("VTA_LOG_INP_BUFF_SIZE=%d\n",VTA_LOG_INP_BUFF_SIZE);

            printf("VTA_LOG_WGT_WIDTH=%d\n",VTA_LOG_WGT_WIDTH);
            printf("VTA_LOG_WGT_BUFF_SIZE=%d\n",VTA_LOG_WGT_BUFF_SIZE);
            printf("VTA_LOG_ACC_WIDTH=%d\n",VTA_LOG_ACC_WIDTH);
            printf("VTA_LOG_ACC_BUFF_SIZE=%d\n",VTA_LOG_ACC_BUFF_SIZE);
            printf("VTA_LOG_OUT_WIDTH=%d\n",VTA_LOG_OUT_WIDTH);
            //printf("VTA_LOG_OUT_BUFF_SIZE=%d\n",VTA_LOG_OUT_BUFF_SIZE);

            printf("VTA_LOG_UOP_BUFF_SIZE=%d\n",VTA_LOG_UOP_BUFF_SIZE);

            printf("VTA_LOG_BATCH=%d\n",VTA_LOG_BATCH);
            //printf("VTA_LOG_BLOCK=%d\n",VTA_LOG_BLOCK);

            printf("VTA_LOG_BLOCK_IN=%d\n",VTA_LOG_BLOCK_IN);
            printf("VTA_LOG_BLOCK_OUT=%d\n",VTA_LOG_BLOCK_OUT);

            //printf("VTA_LOG_BUS_WIDTH",VTA_LOG_BUS_WIDTH);
            printf("VTA_DEVICE_NUM=%d\n",VTA_DEVICE_NUM);
}

void VTAUopBufferReset(VTACommandHandle cmdH) {
  static_cast<vta::CommandQueue*>(cmdH)->ResetUopQueue();
}

//#### JO added (2026-11-02): record / replay is in the zcu102 runtime only; the simulator always generates
int VTAReplayBegin(VTACommandHandle cmdH, const void* key, int key_bytes, void* const* bufs, int nbufs) {
  return 0;
}

void VTAReplayEnd(VTACommandHandle cmdH, int ok) {}
//#### JO added (2026-11-25): EVTA_CALL_TIME is board only (zcu102/cmd_queue.h)
void VTACallTimeMark() {}

void VTASetSegmentTag(VTACommandHandle cmdH, int tag) {}

void VTASetSegmentHook(VTACommandHandle cmdH, void (*hook)(void *ctx, int tag), void *ctx) {}
int VTASetPreWaitHook(VTACommandHandle cmdH, void (*hook)(void *ctx), void *ctx) { return 0; }
