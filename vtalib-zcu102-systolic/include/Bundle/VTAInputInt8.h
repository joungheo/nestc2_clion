#ifndef VTALIB_SYSTOLIC_VTAINPUTINT8_H
#define VTALIB_SYSTOLIC_VTAINPUTINT8_H
#include <cstdint>
//#### JO added (2026-11-25, docs/evta_dpu_compare.md 6.10): int8 input. The bundle takes a float image and quantizes it in
//#### preprocess_conv0pack_stream (scale / offset / table from the compiler); a main can instead quantize the image once
//#### (VTAInputQuantize, the same bytes) and pass the int8 bytes in the float input's place, the pack then only moves bytes.
//#### VTA_INPUT_INT8 tells a main that this vtalib has it (vta/vtalib does not).
#define VTA_INPUT_INT8 1
// the quantize of a preprocess_conv0pack_stream call; lutHash = FNV-1a of the C x 256 table bytes (0 = no table)
struct VTAInputInt8 {
  int32_t N, H, W, C, nchw;
  float scale;
  int32_t offset;
  uint32_t lutHash;
};
// the quantize of the first preprocess_conv0pack_stream call of the process (after one float run): 1, else 0
int VTAInputInt8Info(VTAInputInt8 *d);
// in (the float input) -> out (N C H W bytes in the input's layout) with that call's quantize; 0 = none recorded yet
int VTAInputQuantize(const float *in, int8_t *out);
// this thread's next preprocess_conv0pack_stream calls read the int8 input made with d (nullptr: float again) from data
// (nullptr: from the call's input, the bytes in the float's place). A call whose quantize differs from d prints both and
// uses its float input if hasFloat (once per process), else exits 6.
//#### JO changed (2026-11-25): + data, hasFloat (the main's default int8 input with the float image as the fallback)
void VTASetInputInt8(const VTAInputInt8 *d, const int8_t *data = nullptr, int hasFloat = 0);
void preprocess_conv0pack_rows_i8(const int8_t *input, int8_t *output, int N, int H, int W, int C, int nchw, int KH,
                                  int KW, int stride, int pad, int CO, int q0, int q1, int padEnd = -1, int rowsPer = 0);
//#### JO added (2026-12-16, docs/evta_dpu_compare.md 6.13): uint8 input. A camera / decoder gives uint8 pixels; the float image
//#### of a main is a function of the pixel byte and the channel, so the quantize (+ the bundle's table) of the 256 byte
//#### values per channel is a C x 256 table and the conv0 pack maps the bytes through it while it moves them (the range of
//#### the DPU's timed run(): uint8 pixels -> int8 input on the CPU). Same bytes as the float input.
//#### VTAInputU8Table: f = the float value of pixel byte v in channel c at f[c * 256 + v] -> tab (C x 256) with the recorded
//#### quantize (the code of the float pack); returns C, 0 = no quantize recorded yet.
//#### VTASetInputU8: as VTASetInputInt8, data = N C H W uint8 bytes in the input's layout, mapped through tab (kept by the
//#### caller while it is set). VTASetInputInt8 ends it.
#define VTA_INPUT_UINT8 1
int VTAInputU8Table(const float *f, int8_t *tab);
void VTASetInputU8(const VTAInputInt8 *d, const uint8_t *data, const int8_t *tab, int hasFloat = 0);
void preprocess_conv0pack_rows_u8(const uint8_t *input, int8_t *output, int N, int H, int W, int C, int nchw, int KH,
                                  int KW, int stride, int pad, int CO, int q0, int q1, const int8_t *tab,
                                  int padEnd = -1, int rowsPer = 0);
//#### JO added (2026-12-15, -vta-conv0-rows): the float pack with rowsPer, declared here for vtalib's own VTABundle.cpp (built
//#### with vta/vtalib's VTABundle.h, which has the 18-argument form: no default here, so a call is never ambiguous)
void preprocess_conv0pack_rows(const float *input, int8_t *output, int N, int H, int W, int C, int nchw, float scale,
                               int32_t offset, const int8_t *lut, int KH, int KW, int stride, int pad, int CO, int q0,
                               int q1, int padEnd, int rowsPer);
void preprocess_quantize_input(const float *input, int8_t *output, int N, int H, int W, int C, int nchw, float scale,
                               int32_t offset, const int8_t *lut);
//#### JO added (2026-11-27): INPUT_PIPELINE=2 of the generic main. Rows r0 .. r1 - 1 of the N x H input rows (returns N x H,
//#### 0 = nothing recorded yet), and work for this thread's EVTA waits: the pynq driver's run wait calls fn(arg) once per
//#### poll until it returns 0 (or VTASetWaitWork(nullptr) / another fn); the simulator never calls it.
int VTAInputQuantizeRows(const float *in, int8_t *out, int r0, int r1);
void preprocess_quantize_input_rows(const float *input, int8_t *output, int N, int H, int W, int C, int nchw, float scale,
                                    int32_t offset, const int8_t *lut, int r0, int r1);
void VTASetWaitWork(int (*fn)(void *), void *arg);
//#### JO added (2026-12-15, EVTA_INPUT_PRE): ready 1: the input of this thread's next inference is ready now and stays as it is
//#### until that inference has read it; src = where its preprocess_conv0pack_stream will read it (the int8 data of
//#### VTASetInputInt8, else the float input), nullptr = the same place as this inference. vtalib then packs the next conv0's
//#### first rows while this inference's last EVTA runs run. Call it before each inference it holds for (it is used once).
#define VTA_INPUT_NEXT 1
void VTAInputNextReady(int ready, const void *src = nullptr);
#endif // VTALIB_SYSTOLIC_VTAINPUTINT8_H
