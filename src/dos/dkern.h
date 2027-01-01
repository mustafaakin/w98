// DOS kernel internals.
#pragma once
#include "dos/dmach.h"
#include <set>

namespace dos {

// ---- paths ----
struct DPath { int d = -1; std::string p; std::string full() const { return std::string(1, char('A' + d)) + ":\\" + p; } };
extern int cur_drive;
bool canon(const std::string& in, DPath& out);  // false on invalid drive
std::string dir_of(const std::string& p);
std::string base_of(const std::string& p);
std::string join(const std::string& a, const std::string& b);
std::string to_fcb(const std::string& name, bool wild = false);  // 11 chars
std::string from_fcb(const std::string& f);
bool fcb_match(const std::string& pat, const std::string& name);
std::vector<DEntry> find_all(const DPath& pat, u8 attr);
int fs_stat(const DPath& p, DEntry& e);  // 0 or DOS error
int fs_remove(const DPath& p);
int fs_mkdir(const DPath& p);
int fs_rmdir(const DPath& p);
int fs_rename(const DPath& a, const DPath& b);
bool fs_save(const DPath& p, const std::vector<u8>& data, bool append = false);
bool fs_load(const DPath& p, std::vector<u8>& out);
void fs_init();
void fs_mount_cd();
void fs_note(const DPath& p);

// ---- files ----
enum Dev { D_FILE, D_CON, D_NUL, D_AUX, D_PRN, D_CLOCK, D_EXT };
struct OFile {
    Dev dev = D_FILE;
    std::shared_ptr<DFile> f;
    DPath path;
    int mode = 0; u16 psp = 0; int refs = 1;
    u32 devhdr = 0; bool raw = false;
    std::string name;
};
extern std::vector<std::shared_ptr<OFile>> sft;
int k_open(const std::string& path, int mode, bool create, bool excl, u8 attr, int& h);  // returns DOS error
int k_close(int h);
OFile* k_file(int h);
int k_read(OFile* f, u8* b, u32 n, u32& got);
int k_write(OFile* f, const u8* b, u32 n, u32& put);
int k_dup(int h, int to, int& out);
void k_inherit(u16 parent, u16 child);
void k_close_all(u16 psp);
void files_init();
bool int21_file(u8 fn);
void fcb_parse(u32 src, u32 fcb, u8 ctl, u32& end);
extern u32 dta;  // seg:off

// ---- console ----
void con_out(u8 c);
void con_cls();
void con_puts(const std::string& s);
int con_in(bool wait);  // -1 if none
bool con_avail();
std::string con_line(int max);

// ---- kernel ----
extern u16 psp;
extern u16 last_err;
void ok();
void err(u16 e);
u32 kdata(u32 n);  // linear
u32 kfar(u32 lin);
u16 mcb_alloc(u16 paras, u16 owner, u16* largest = nullptr);
void mcb_name(u16 seg, const std::string& n);
int k_exec(const std::string& path, const std::string& args);  // run to completion, returns exit code or -err
void cds_sync();
u32 dev_header(Dev d);
u32 lol_addr();
extern u8 dos_major, dos_minor;

// ---- shell ----
extern std::vector<std::pair<std::string, std::string>> env;
std::string env_get(const std::string& k);
void env_set(const std::string& k, const std::string& v);
std::string env_block();
void shell_line(const std::string& l);
int shell_errorlevel();

}  // namespace dos
