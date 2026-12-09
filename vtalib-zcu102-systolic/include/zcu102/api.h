#include <cassert>
#include <cstring>
#include <vector>
#include <memory>

#include "vta/data_buf.h"
#include "dat_queue.h"
#include "cmd_queue.h"


void* VTABufferAlloc(size_t size);

void VTABufferFree(void* buffer) ;

void VTABufferCopy(const void* from,
                   size_t from_offset,
                   void* to,
                   size_t to_offset,
                   size_t size,
                   int kind_mask);

void* VTABufferGetVirtAddr(const void* buffer);

void VTASetDebugMode(VTACommandHandle cmd, int debug_flag) ;

void* VTABufferCPUPtr(VTACommandHandle cmd, void* buffer) ;

void VTAWriteBarrier(VTACommandHandle cmd,
                     void* buffer,
                     uint32_t elem_bits,
                     uint32_t start,
                     uint32_t extent) ;
void VTAReadBarrier(VTACommandHandle cmd,
                    void* buffer,
                    uint32_t elem_bits,
                    uint32_t start,
                    uint32_t extent) ;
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
                     uint32_t dst_memory_type) ;

void VTAStoreBuffer2D(VTACommandHandle cmd,
                      uint32_t src_sram_index,
                      uint32_t src_memory_type,
                      void* dst_dram_addr,
                      uint32_t dst_elem_offset,
                      uint32_t x_size,
                      uint32_t y_size,
                      uint32_t x_stride) ;

void VTAUopPush(VTACommandHandle cmd,
		uint32_t mode,
                uint32_t reset_out,
                uint32_t dst_index,
                uint32_t src_index,
                uint32_t wgt_index,
                uint32_t opcode,
                uint32_t use_imm,
                int32_t imm_val) ;
void VTAUopPushK2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index);   //#### JO added (2026-12-07)
void VTAUopPushO2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t kp);   //#### JO added (2026-12-07)
void VTAMarkWgtClipped(const void *buf);   //#### JO added (2026-12-08): a whole wgt buffer already clipped (-128 -> -127)
void VTAUopPushDw(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t emit);   //#### JO added (2026-11-24)
void VTAUopPushDwO2(VTACommandHandle cmd, uint32_t dst_index, uint32_t src_index, uint32_t wgt_index, uint32_t wgt2_index, uint32_t emit);   //#### JO added (2026-12-09, DW2)
void VTAUopPushResetO2(VTACommandHandle cmd, uint32_t reset_out, uint32_t dst_index, uint32_t src_index);   //#### JO added (2026-12-09)

void VTAUopLoopBegin(uint32_t extent,
                     uint32_t dst_factor,
                     uint32_t src_factor,
                     uint32_t wgt_factor) ;

void VTAUopLoopEnd() ;

int VTAPushGEMMOp(VTACommandHandle cmdH,
                  void** uop_handle,
                  int (*finit)(void*,VTACommandHandle),
                  void* signature,
                  int nbytes,
                  bool from_outmem
                  ) ;
int VTAPushXPGEMMOp(VTACommandHandle cmdH,
                  void** uop_handle,
                  int (*finit)(void*,VTACommandHandle),
                  void* signature,
                  int nbytes,
                  bool from_outmem
                  ) ;
int VTAPushALUOp(VTACommandHandle cmdH,
                 void** uop_handle,
                 int (*finit)(void*,VTACommandHandle),
                 void* signature,
                 int nbytes) ;

int VTADepPush(VTACommandHandle cmd, int from_qid, int to_qid) ;

int VTADepPop(VTACommandHandle cmd, int from_qid, int to_qid) ;
void VTASynchronize(VTACommandHandle cmd, uint32_t wait_cycles);
int VTASynchronize_CNU(VTACommandHandle cmd, uint32_t wait_cycles, 
                 char* rec_cache, int buf_size, int num_cache, int record);
void VTAUopBufferReset(VTACommandHandle cmdH);
//#### JO added (2026-11-02): record / replay of an EVTA call (cmd_queue.h ReplayBegin): 1 = replayed (nothing to
//#### generate), 0 = generate it (and VTASynchronize) as usual, then VTAReplayEnd(ok)
int VTAReplayBegin(VTACommandHandle cmdH, const void* key, int key_bytes, void* const* bufs, int nbufs);
void VTAReplayEnd(VTACommandHandle cmdH, int ok);
//#### JO added (2026-11-05): CPU work while a replayed call runs (cmd_queue.h SetSegmentHook): runs recorded after
//#### VTASetSegmentTag(t) keep t; a replay calls hook(ctx, t) of run 0 before it and of run s + 1 while run s runs
void VTASetSegmentTag(VTACommandHandle cmdH, int tag);
void VTASetSegmentHook(VTACommandHandle cmdH, void (*hook)(void *ctx, int tag), void *ctx);
