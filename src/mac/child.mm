// Runs a game chosen in the library as a child process and collects its log.
#include "mac.h"
#include "package.h"
#include <crt_externs.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

namespace mac {

bool testing() { return getenv("W98_LAUNCHER_TEST") || getenv("W98_LAUNCHER_SHOT"); }

NSUserDefaults* prefs() {
    static NSUserDefaults* d;
    if (!d) {
        const char* s = getenv("W98_PREFS");
        d = [[NSUserDefaults alloc] initWithSuiteName:s ? @(s) : testing() ? @"com.w98.prefs.test" : @"com.w98.prefs"];
    }
    return d;
}

NSString* log_dir() {
    if (const char* d = getenv("W98_LOGS")) return @(d);
    return [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs/w98"];
}
NSString* log_path(const std::string& id) { return [log_dir() stringByAppendingPathComponent:[S(id) stringByAppendingString:@".log"]]; }

static pid_t g_child;
bool child_running() { return g_child > 0; }
void focus_child() {
    if (g_child <= 0) return;
    NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier:g_child];
    if (!app) return;
    [NSApp yieldActivationToApplication:app];
    [app activateFromApplication:NSRunningApplication.currentApplication options:NSApplicationActivateAllWindows];
}
void kill_child() {
    if (g_child <= 0) return;
    kill(g_child, SIGTERM);
    for (int i = 0; i < 50; i++) {
        if (waitpid(g_child, nullptr, WNOHANG) != 0) { g_child = 0; return; }
        usleep(10000);
    }
    kill(g_child, SIGKILL);
    waitpid(g_child, nullptr, 0);
    g_child = 0;
}

static std::string self_path() {
    char b[4096], r[PATH_MAX]; uint32_t n = sizeof b;
    if (_NSGetExecutablePath(b, &n)) return "";
    return realpath(b, r) ? r : b;
}

static std::vector<std::string> lines_of(const std::string& s) {
    std::vector<std::string> v; std::istringstream in(s); std::string l;
    while (std::getline(in, l)) { if (l.size() > 400) l = l.substr(0, 400) + "…"; v.push_back(l); }
    return v;
}

RunResult run_child(const std::vector<std::string>& argv, const std::string& root, NSWindow* hide) {
    RunResult res;
    [NSFileManager.defaultManager createDirectoryAtPath:log_dir() withIntermediateDirectories:YES attributes:nil error:nil];
    res.log = C(log_path(pkg_log_id(argv[0])));
    std::string exe = self_path();
    std::vector<std::string> args{exe};
    args.insert(args.end(), argv.begin(), argv.end());
    if (const char* x = getenv("W98_CHILD_ARGS")) {  // test hook
        std::istringstream in(x); std::string a;
        while (in >> a) args.push_back(a);
    }
    std::vector<char*> av;
    for (auto& a : args) av.push_back(a.data());
    av.push_back(nullptr);

    std::vector<std::string> env{"W98_LAUNCHER=1", "W98_ROOT=" + root};
    for (char** e = *_NSGetEnviron(); *e; e++)
        if (strncmp(*e, "W98_LAUNCHER", 12) && strncmp(*e, "W98_ROOT=", 9) && strncmp(*e, "W98_CHILD_ARGS=", 15)) env.push_back(*e);
    std::vector<char*> ev;
    for (auto& e : env) ev.push_back(e.data());
    ev.push_back(nullptr);

    int fd = open(res.log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        std::string head = "$ w98";
        for (size_t i = 1; i < args.size(); i++) head += " " + args[i];
        head += "\n";
        write(fd, head.data(), head.size());
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    if (fd >= 0) { posix_spawn_file_actions_adddup2(&fa, fd, 1); posix_spawn_file_actions_adddup2(&fa, fd, 2); }
    posix_spawnattr_t at;
    posix_spawnattr_init(&at);
    posix_spawnattr_setflags(&at, POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
    sigset_t none, def; sigemptyset(&none); sigemptyset(&def);
    sigaddset(&def, SIGINT); sigaddset(&def, SIGTERM); sigaddset(&def, SIGPIPE);
    posix_spawnattr_setsigmask(&at, &none);
    posix_spawnattr_setsigdefault(&at, &def);
    pid_t pid = 0;
    int err = posix_spawn(&pid, exe.c_str(), &fa, &at, av.data(), ev.data());
    posix_spawn_file_actions_destroy(&fa);
    posix_spawnattr_destroy(&at);
    if (fd >= 0) close(fd);
    if (err) { res.crashed = true; res.reason = std::string("Could not start the game: ") + strerror(err); return res; }
    g_child = pid;
    NSDate* t0 = [NSDate date];
    int status = 0;
    int tries = 0; double next = 0; bool handed = false;
    while (g_child > 0) {
        @autoreleasepool {
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid || (r < 0 && errno != EINTR)) break;
            double t = -t0.timeIntervalSinceNow;
            if (!handed && t >= next) {
                // Keep the library up until the game can take focus, so activation isn't lost to another app.
                NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
                if (app.active) handed = true;
                else if (app.finishedLaunching) {
                    focus_child();
                    next = t + 0.4;
                    if (++tries > 5) handed = true;
                }
                if (handed || tries > 1 || t > 5) [hide orderOut:nil];
                if (t > 8) handed = true;
            }
            NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]
                                               inMode:NSDefaultRunLoopMode dequeue:YES];
            if (e) [NSApp sendEvent:e];
        }
    }
    if (g_child <= 0) return res;  // killed by us
    g_child = 0;
    res.seconds = -t0.timeIntervalSinceNow;

    // Read the end of the log.
    std::string text;
    if (FILE* f = fopen(res.log.c_str(), "r")) {
        fseek(f, 0, SEEK_END); long n = ftell(f), keep = 256 * 1024;
        fseek(f, n > keep ? n - keep : 0, SEEK_SET);
        text.resize(n > keep ? keep : n);
        text.resize(fread(text.data(), 1, text.size(), f));
        fclose(f);
    }
    auto lines = lines_of(text);
    int fatal = -1; bool clean = false;
    for (int i = 0; i < int(lines.size()); i++) {
        if (fatal < 0 && lines[i].starts_with("FATAL:")) fatal = i;
        if (lines[i].find("] exit ") != std::string::npos && lines[i].find(" after ") != std::string::npos) clean = true;
    }
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 0;
    if (WIFSIGNALED(status)) {
        int sig = WTERMSIG(status);
        res.crashed = true;
        res.reason = std::string("The game was terminated by a signal (") + strsignal(sig) + ").";
    } else if (fatal >= 0 && code != 0) {
        res.crashed = true;
        res.reason = lines[fatal].substr(std::min<size_t>(7, lines[fatal].size()));
    } else if (code != 0 && code != 130 && (!clean || res.seconds < 3)) {
        // Games often pass arbitrary codes to ExitProcess; only early or abnormal exits count.
        res.crashed = true;
        res.reason = "The game exited with code " + std::to_string(code) + ".";
    }
    if (res.crashed) {
        // Keep the context before a FATAL line plus the start of its dump; the rest is a call trace.
        int n = int(lines.size()), from = std::max(0, n - 40), to = n;
        if (fatal >= 0 && n - fatal > 30) { from = std::max(0, fatal - 15); to = fatal + 25; }
        for (int i = from; i < to; i++) res.tail += lines[i] + "\n";
        if (to < n) res.tail += "…\n";
    }
    return res;
}

}  // namespace mac
