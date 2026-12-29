#pragma once
#include "ue.h"
namespace rig {
extern char g_out[MAX_PATH];
extern volatile LONG g_frame;        // number of the frame being made (row in frames.csv)
void ProfilerStart(const char* options);  // "[period in us] [workers every n-th time]"
void ProfilerStop();
void ProfilerWrite();
bool ProfilerOn();
bool Stalled();                      // a pipeline creation is taking long (psodiag.cpp)
void KeepPipelinesNow();
void ProbeCreations(bool on);
}
