// Remaining winmm exports: absent wave input, task helpers, driver callbacks, MCI driver glue.
#include "audio.h"

using namespace aud;
#define W(n, c) API("winmm.dll", n, c)

W(waveInGetNumDevs, 0) { return 0; }
W(waveInGetDevCapsA, 3) { return MM_BADDEVICEID; }
W(waveInOpen, 6) { put32(a[0], 0); return MM_BADDEVICEID; }
W(waveInGetErrorTextA, 3) { return call_api("winmm.dll", "waveOutGetErrorTextA", {a[0], a[1], a[2]}); }
W(waveInClose, 1) { return MM_INVALHANDLE; }
W(waveInAddBuffer, 3) { return MM_INVALHANDLE; }
W(waveInPrepareHeader, 3) { return MM_INVALHANDLE; }
W(waveInUnprepareHeader, 3) { return MM_INVALHANDLE; }
W(waveInReset, 1) { return MM_INVALHANDLE; }
W(waveInStart, 1) { return MM_INVALHANDLE; }
W(waveInStop, 1) { return MM_INVALHANDLE; }
W(waveInGetID, 2) { return MM_INVALHANDLE; }
W(waveInGetPosition, 3) { return MM_INVALHANDLE; }
W(waveInMessage, 4) { return MM_INVALHANDLE; }

W(mmsystemGetVersion, 0) { return 0x0400; }

static u32 task_id() { bool ok; u32 t = call_api("kernel32.dll", "GetCurrentThreadId", {}, &ok); return ok ? t : 0x100; }
static std::map<u32, int> signals;
W(mmGetCurrentTask, 0) { return task_id(); }
W(mmTaskCreate, 3) {
    u32 fn = a[0], out = a[1], inst = a[2];
    thread_create_host([fn, out, inst] { put32(out, task_id()); guest_call(fn, {inst}); });
    return 0;
}
W(mmTaskBlock, 1) { u32 t = a[0]; sched_wait([t] { return signals[t] > 0; }, 0xFFFFFFFF); signals[t]--; return 0; }
W(mmTaskSignal, 1) { signals[a[0]]++; return 1; }
W(mmTaskYield, 0) { sched_yield(); return 0; }

W(DriverCallback, 7) {
    Cb c; c.type = a[1] & 7; c.cb = a[0]; c.h = a[2]; c.inst = a[4];
    if (c.type == 3) guest_call(c.cb, {a[2], a[3], a[4], a[5], a[6]});
    else c.send(a[3], a[5]);
    return 1;
}

static std::map<u32, u32> drvdata;
W(mciGetDriverData, 1) { auto it = drvdata.find(a[0]); return it == drvdata.end() ? 0 : it->second; }
W(mciSetDriverData, 2) { drvdata[a[0]] = a[1]; return 1; }
W(mciDriverNotify, 3) { post_message(a[0], 0x3B9, a[2], a[1]); return 1; }
W(mciDriverYield, 1) { sched_yield(); return 0; }
W(mciGetYieldProc, 2) { put32(a[1], 0); return 0; }
W(mciGetCreatorTask, 1) { return task_id(); }
W(mciGetDeviceIDFromElementIDA, 2) { return 0; }
W(mciLoadCommandResource, 3) { return 0; }
W(mciFreeCommandResource, 1) { return 1; }
