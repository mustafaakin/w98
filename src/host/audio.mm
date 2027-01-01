// Audio output through the default output AudioUnit.
#import <AudioToolbox/AudioToolbox.h>
#include <TargetConditionals.h>
#include "hostint.h"
#include <atomic>


static std::atomic<AudioCb> g_cb;
static AudioUnit g_unit;
static bool g_mute;

static OSStatus render(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
    s16* out = (s16*)io->mBuffers[0].mData;
    memset(out, 0, frames * 4);
    if (AudioCb cb = g_cb.load()) cb(out, int(frames));
    if (g_mute) memset(out, 0, frames * 4);
    return noErr;
}

void host_audio_start(AudioCb cb) {
    if (cfg.headless) return;
    g_cb = cb;
    if (const char* m = getenv("W98_MUTE")) g_mute = *m && strcmp(m, "0");
    if (g_unit) return;
    hgfx::main_stack([] {
        #if TARGET_OS_IPHONE
        OSType sub = kAudioUnitSubType_RemoteIO;
#else
        OSType sub = kAudioUnitSubType_DefaultOutput;
#endif
        AudioComponentDescription d{kAudioUnitType_Output, sub, kAudioUnitManufacturer_Apple, 0, 0};
        AudioComponent c = AudioComponentFindNext(nullptr, &d);
        AudioUnit u = nullptr;
        if (!c || AudioComponentInstanceNew(c, &u) != noErr) { logf("host: no audio output"); return; }
        AudioStreamBasicDescription f{};
        f.mSampleRate = 44100;
        f.mFormatID = kAudioFormatLinearPCM;
        f.mFormatFlags = kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        f.mChannelsPerFrame = 2;
        f.mBitsPerChannel = 16;
        f.mBytesPerFrame = f.mBytesPerPacket = 4;
        f.mFramesPerPacket = 1;
        AURenderCallbackStruct rc{render, nullptr};
        OSStatus s = AudioUnitSetProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &f, sizeof f);
        if (!s) s = AudioUnitSetProperty(u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &rc, sizeof rc);
        if (!s) s = AudioUnitInitialize(u);
        if (!s) s = AudioOutputUnitStart(u);
        if (s) { logf("host: audio start failed (%d)", int(s)); AudioComponentInstanceDispose(u); return; }
        g_unit = u;
    });
}
