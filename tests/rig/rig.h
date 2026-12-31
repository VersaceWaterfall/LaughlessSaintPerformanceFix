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
void SlowFirstUse(int ms);
void PlayFrame(ue::Object* world, ue::Object* pc, ue::Object* pawn, int worldNo, double dt);  // play.cpp: the rig's player
bool PlayDo(const char* cmd, const char* arg, double secs, double dt, int& step, bool& done);
const char* PlayLive();
void EndScript(const char* why);     // rig.cpp: the script cannot go on; its last "quit" comes next
}
