// Dependency tracing: W98_DEPS=<file> records the registry keys and files a game touches.
// One tab-separated line per distinct access; see docs/PACKAGES.md.
#pragma once
#include <string>

extern bool g_deps;
void deps_init();
// op: read, load, write, create, stat, dir, list, missing, delete
void deps_file(const char* op, const std::string& full);
void deps_reg(const char* op, const std::string& key, const std::string& name = "", unsigned type = 0, const std::string& data = "");
void deps_ini(const std::string& file, const std::string& sec, const std::string& key, bool found);
struct DepsQuiet { DepsQuiet(); ~DepsQuiet(); };  // suppress tracing of internal lookups
#define DEPS_FILE(op, f) do { if (g_deps) deps_file(op, f); } while (0)
#define DEPS_REG(...) do { if (g_deps) deps_reg(__VA_ARGS__); } while (0)
#define DEPS_INI(...) do { if (g_deps) deps_ini(__VA_ARGS__); } while (0)
