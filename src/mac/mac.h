// Shared bits of the Mac frontend.
#pragma once
#import <Cocoa/Cocoa.h>
#include <string>
#include <vector>

namespace mac {

inline NSString* S(const std::string& s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: [NSString stringWithCString:s.c_str() encoding:NSWindowsCP1252StringEncoding] ?: @"";
}
inline std::string C(NSString* s) { return s.UTF8String ?: ""; }

// One preferences domain for the CLI binary, the app bundle and the in-game host.
NSUserDefaults* prefs();

struct RunResult {
    bool crashed = false;
    std::string reason, tail, log;
    double seconds = 0;
};
// Runs `<self> argv...` as a child, pumping the run loop until it exits.
RunResult run_child(const std::vector<std::string>& argv, const std::string& root, NSWindow* hide);
void kill_child();
bool child_running();
void focus_child();
NSString* log_dir();
NSString* log_path(const std::string& id);

// Test driver (W98_LAUNCHER_TEST); see launcher.mm.
bool testing();

}  // namespace mac
