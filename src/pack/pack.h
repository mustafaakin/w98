// .w98 game packages: a zip that serves as the read-only lower layer of the VFS and as the disc source.
// Layout and tooling: docs/PACKAGES.md.
#pragma once
#include <cstdint>
#include <istream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <vector>

extern bool g_pack;  // a package is mounted

bool pack_is(const std::string& arg);  // does this command-line argument name a package?
// Mounts the package and fills g_game and cfg (disc, saves). Exits through fatal() if it is unusable.
void pack_mount(const std::string& path, const std::string& root, std::string& shotdir);
const std::string& pack_registry();    // contents of registry.tsv
void pack_close();                     // release file descriptors (iOS session teardown)

// Paths inside the mounted package look like "//w98pack/D/Game/file". The functions below accept
// both those and ordinary host paths; descriptors they return for package entries are distinct
// per open and only valid with the other pio_* functions.
std::string pack_path(const std::string& rel);
bool pack_inside(const std::string& p);
bool pio_stat(const std::string& p, struct stat& st);
int pio_open(const char* p, int flags, int mode = 0644);
ssize_t pio_pread(int fd, void* b, size_t n, off_t off);
ssize_t pio_read(int fd, void* b, size_t n);
off_t pio_seek(int fd, off_t off, int whence);
int pio_fstat(int fd, struct stat* st);
int pio_dup(int fd);
int pio_close(int fd);
std::vector<std::string> pio_list(const std::string& dir);  // names in a host or package directory
// Resolves a file named inside a .cue/.mds. Package discs never reach outside the package.
bool pack_disc_file(const std::string& dir, const std::string& name, std::string& out);

// Text or binary stream over a host file or a package entry.
class PioStream : public std::istream {
public:
    explicit PioStream(const std::string& path, std::ios::openmode m = std::ios::in);
private:
    std::stringbuf buf_;
};
