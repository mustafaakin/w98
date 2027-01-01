// Tests the zip reader and the VFS over a package. Usage: test <fixture dir> <case>
#include "core.h"
#include "games.h"
#include "pack/meta.h"
#include "pack/pack.h"
#include "pack/zip.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>

Config cfg;
u8* MEM;
Thread* cur;
bool g_verbose;
std::string lower(std::string s) { for (auto& c : s) c = tolower((u8)c); return s; }
void logf(const char*, ...) {}
void fatal(const char* f, ...) { va_list a; va_start(a, f); vfprintf(stderr, f, a); fputc('\n', stderr); exit(2); }
void cpu_invalidate(u32, u32) {}
const std::vector<Module*>& mod_list() { static std::vector<Module*> v; return v; }
bool mod_is_builtin(const std::string&) { return false; }
bool vfs_rmdir(const std::string&);

static int fails;
#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static std::string get(const std::string& p) { std::vector<u8> d; return vfs_load(p, d) ? std::string(d.begin(), d.end()) : "<none>"; }
static bool has(const std::string& d, const std::string& n) { for (auto& e : vfs_list(d)) if (lower(e.name) == lower(n)) return true; return false; }

int main(int argc, char** argv) {
    std::string dir = argv[1], c = argv[2], shots = dir + "/shots", small;
    for (int i = 0; i < 100; i++) small += "hello world ";
    cfg.root = dir + "/nowhere"; cfg.savedir = dir + "/saves-" + c;
    std::string file = dir + "/" + c + ".w98";

    if (c == "cut" || c == "noini") {
        PackMeta m; std::string err;
        CHECK(!pack_meta(file, m, err) && !err.empty());
        return fails != 0;
    }
    PackMeta m; std::string err;
    CHECK(pack_meta(file, m, err));
    CHECK(m.def.id == "test-game");
    MEM = (u8*)0x100000000000ull;
    CHECK(pack_is(file) && !pack_is("nfs2"));
    pack_mount(file, dir, shots);
    if (c == "dos") {
        CHECK(m.def.exe == "C:\\" && m.def.disc == "media/t.iso" && g_game.exe == "C:\\");
        int fd = pio_open(pack_path("dos/old.txt").c_str(), 0);
        char b[6] = {};
        CHECK(fd >= 0 && pio_seek(fd, -6, SEEK_END) == off_t(small.size() - 6) && pio_read(fd, b, 5) == 5 && !strcmp(b, "world"));
        CHECK(pio_seek(fd, 0, SEEK_CUR) == off_t(small.size() - 1));
        pio_close(fd);
        vfs_init();
        CHECK(cd_present() && cd_label() == "TESTDISC");
        pack_close();
        return fails != 0;
    }
    CHECK(g_game.id == "test-game" && g_game.status == "playable" && g_game.reg.size() == 1);
    vfs_init();
    VEntry e;

    if (c == "far") { CHECK(get("D:\\Game\\game.exe") == "MZfar"); return fails != 0; }
    if (c == "bad") { CHECK(get("D:\\Game\\small.txt") == "<none>"); CHECK(get("D:\\Game\\stored.bin") == small); return fails != 0; }

    CHECK(pack_registry().find("HKLM\\Software\\T") == 0);
    CHECK(get("d:\\GAME\\SMALL.TXT") == small);
    CHECK(get("D:\\Game\\stored.bin") == small);
    CHECK(get("D:\\Game\\empty.dat").empty());
    CHECK(get("D:\\Game\\caf\xe9.txt") == "x");
    CHECK(get("C:\\windows\\T.INI") == "[a]\r\nb=1\r\n");
    CHECK(vfs_stat("D:\\Game\\Saves", e) && e.dir);
    CHECK(has("D:\\Game", "Small.txt") && has("D:\\", "Game"));
    CHECK(!vfs_stat("D:\\evil", e));
    CHECK(cd_present() && cd_label() == "TESTDISC");
    CHECK(get("E:\\readme.txt") == "from the disc");

    // partial reads, seeks, duplicates
    for (const char* n : {"D:\\Game\\small.txt", "D:\\Game\\stored.bin"}) {
        VFile* f = vfs_open(n); char b[16] = {};
        CHECK(f && vfs_size(f) == (s64)small.size());
        CHECK(vfs_seek(f, -5, 2) == (s64)small.size() - 5);
        VFile* g = vfs_dup(f);
        CHECK(vfs_read(f, b, 16) == 5 && !memcmp(b, "orld ", 5));
        CHECK(vfs_read(f, b, 16) == 0);
        vfs_close(f);
        CHECK(vfs_read(g, b, 3) == 3);
        vfs_close(g);
    }
    // copy on write
    VFile* f = vfs_open("D:\\Game\\small.txt", true);
    CHECK(f && vfs_write(f, "J", 1) == 1); vfs_close(f);
    CHECK(get("D:\\Game\\small.txt") == "J" + small.substr(1));
    CHECK(vfs_move("D:\\Game\\stored.bin", "D:\\Game\\Saves\\moved.bin"));
    CHECK(get("D:\\Game\\Saves\\moved.bin") == small && !vfs_stat("D:\\Game\\stored.bin", e));
    CHECK(vfs_delete("D:\\Game\\empty.dat") && !has("D:\\Game", "empty.dat"));
    f = vfs_open("D:\\Game\\Saves\\new.sav", true, true); CHECK(f); vfs_close(f);
    CHECK(vfs_mkdir("D:\\Game\\Made") && vfs_rmdir("D:\\Game\\Made"));
    struct stat st; CHECK(stat(cfg.root.c_str(), &st) != 0);

    if (c == "cue") {
        u32 s, l; bool a; std::vector<u8> buf(2352 * 2);
        CHECK(cd_tracks() == 2 && cd_track(2, s, l, a) && a && l == 10);
        CHECK(cd_read_audio(s, 2, buf.data()) && buf[0] == 0x11 && buf[4000] == 0x11);
    }
    if (c == "big") {
        std::string d = get("D:\\Game\\big.bin");
        CHECK(d.size() == 256u * 18 * 4096 && (u8)d[12345678] == u8(12345678));
        VFile* w = vfs_open("D:\\Game\\big.bin", true);
        CHECK(w && vfs_write(w, "Z", 1) == 1); vfs_close(w);
        d = get("D:\\Game\\big.bin"); CHECK(d[0] == 'Z' && d[1] == 1);
    }
    pack_close();
    return fails != 0;
}
