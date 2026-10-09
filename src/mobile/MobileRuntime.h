// Plain C boundary for native phone UI/audio. The realtime reader only consumes
// a bounded ring; parsing, scheduling and DSP run on one dedicated producer.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef struct GVMobile GVMobile;
typedef struct {
    int ready, playing, finished;
    double beat, endBeat;
    double trackBeat[2], seconds[2], bpm[2], level[2];
    unsigned long long underruns;
} GVMobileSnapshot;
void gv_mobile_initialize(void);
GVMobile* gv_mobile_create(void);
void gv_mobile_destroy(GVMobile*);
void gv_mobile_load(GVMobile*, const char* packageDirectory);
void gv_mobile_play(GVMobile*);
void gv_mobile_pause(GVMobile*);
void gv_mobile_rewind(GVMobile*);
void gv_mobile_jog(GVMobile*, int deck, double seconds);
void gv_mobile_read(GVMobile*, float* interleavedStereo, int frames);
void gv_mobile_read_planar(GVMobile*, float* left, float* right, int frames);
GVMobileSnapshot gv_mobile_snapshot(GVMobile*);
// UTF-8 JSON/status copies. Return required bytes including NUL; zero = empty.
int gv_mobile_info(GVMobile*, char* destination, int capacity);
int gv_mobile_status(GVMobile*, char* destination, int capacity);
#ifdef __cplusplus
}
#endif
