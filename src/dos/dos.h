// DOS PC machine. Shared contract between the CPU, the machine core, video, sound and DOS itself.
#pragma once
#include "core.h"
#include <functional>
#include <time.h>

namespace dos {

// localtime_r is slow on iOS and some games poll the clock in a tight loop.
inline void local_tm(const time_t* t, struct tm* m) {
    static time_t last = -1; static struct tm cache;
    if (*t != last) { localtime_r(t, &cache); last = *t; }
    *m = cache;
}

// ---------------- memory ----------------
// Guest physical memory. Plain RAM except [0xA0000, 0xC0000), which goes through the video hooks.
extern u8* RAM;
extern u32 RAM_SIZE;
static inline u8* P(u32 a) { return RAM + a; }
static inline u8 m8(u32 a) { return RAM[a]; }
static inline u16 m16(u32 a) { u16 v; memcpy(&v, RAM + a, 2); return v; }
static inline u32 m32(u32 a) { u32 v; memcpy(&v, RAM + a, 4); return v; }
static inline void s8w(u32 a, u8 v) { RAM[a] = v; }
static inline void s16w(u32 a, u16 v) { memcpy(RAM + a, &v, 2); }
static inline void s32w(u32 a, u32 v) { memcpy(RAM + a, &v, 4); }
static inline u32 lin(u16 seg, u16 off) { return (u32(seg) << 4) + off; }

// ---------------- CPU (dcpu*) ----------------
enum { ES, CS, SS, DS, FS, GS };
enum { CF = 1, PF = 4, AF = 0x10, ZF = 0x40, SF = 0x80, TF = 0x100, IF = 0x200, DF = 0x400, OF = 0x800 };
struct DSeg { u16 sel = 0; u32 base = 0, limit = 0xffff; u16 attr = 0x93; bool big = false; };
struct DCpu {
    u32 r[8] = {};
    u32 eip = 0, fl = 0x202;
    DSeg s[6];
    u32 cr0 = 0x10, cr2 = 0, cr3 = 0, cr4 = 0, dr[8] = {};
    u32 gdt = 0, idt = 0; u16 gdtl = 0, idtl = 0x3ff, ldt = 0, tr = 0;
    u32 ldtb = 0, ldtl = 0, trb = 0, trl = 0;
    int cpl = 0; bool halted = false;
    Cpu* fpu = nullptr;
    u16 ax() const { return r[EAX]; } u16 bx() const { return r[EBX]; } u16 cx() const { return r[ECX]; } u16 dx() const { return r[EDX]; }
    u16 si() const { return r[ESI]; } u16 di() const { return r[EDI]; } u16 bp() const { return r[EBP]; } u16 sp() const { return r[ESP]; }
    u8 lo(int i) const { return r[i]; } u8 hi(int i) const { return r[i] >> 8; }
    u8 ah() const { return hi(EAX); } u8 al() const { return lo(EAX); } u8 bh() const { return hi(EBX); } u8 bl() const { return lo(EBX); }
    u8 ch() const { return hi(ECX); } u8 cl() const { return lo(ECX); } u8 dh() const { return hi(EDX); } u8 dl() const { return lo(EDX); }
    void w(int i, u32 v) { r[i] = (r[i] & 0xffff0000u) | (v & 0xffff); }
    void l(int i, u32 v) { r[i] = (r[i] & ~0xffu) | (v & 0xff); }
    void h(int i, u32 v) { r[i] = (r[i] & ~0xff00u) | ((v & 0xff) << 8); }
    void flag(u32 f, bool on) { fl = on ? fl | f : fl & ~f; }
    u32 at(int seg, u32 off) const { return s[seg].base + off; }
};
extern DCpu C;
void cpu_reset();
void cpu_set_seg(int seg, u16 sel);     // loads base/limit for the current mode
void cpu_set_real_seg(int seg, u16 sel);
// Execute up to n instructions. Returns early after HLT, STI with a pending IRQ, or a callback that asks to stop.
s64 cpu_exec(s64 n);
bool cpu_irq(u8 vec);                   // deliver if interrupts are enabled
void cpu_int(u8 vec);                   // software interrupt in the current mode
void cpu_stop();                        // make cpu_exec return after the current instruction
// Linear access honoring paging and video hooks.
u8 cpu_rd8(u32 lin); u16 cpu_rd16(u32 lin); u32 cpu_rd32(u32 lin);
void cpu_wr8(u32 lin, u8 v); void cpu_wr16(u32 lin, u16 v); void cpu_wr32(u32 lin, u32 v);
void cpu_a20(bool on);                  // A20 gate; enabled after cpu_reset()
bool cpu_a20_on();
void cpu_tlb_flush();                   // call after editing guest page tables from the host
// DPMI host hook for protected-mode interrupts. kind: 0 software, 1 hardware (also int3/into), 2 exception.
// C.eip holds the return address. Return true when handled; C then holds the new state.
extern bool (*cpu_int_hook)(u8 vec, int kind, u32 err, bool haserr);
extern bool (*cpu_irq_hold)();          // true defers hardware interrupts (DPMI host return stubs)
extern u32 cpu_msw_or;                  // bits ORed into SMSW results (dpmi=force reports PE in real mode)
void cpu_prefetch(int bytes);           // emulate a prefetch queue of this size (0 = off) for self-modifying code tricks

// ---------------- machine core (dmach*) ----------------
// The CPU calls these.
u32 io_in(u16 port, int size);
void io_out(u16 port, u32 v, int size);
u32 vga_rd(u32 addr, int size);          // provided by video
void vga_wr(u32 addr, u32 v, int size);  // provided by video
// Opcode 0F FF imm16 is a host callback. The CPU calls host_cb(id) with eip past the instruction.
void host_cb(u16 id);

void io_reg(u16 port, u16 count, std::function<u32(u16, int)> in, std::function<void(u16, u32, int)> out);
u16 cb_new(const char* name, std::function<void()> fn);
u32 cb_code(u32 at, u16 id);             // writes the 4-byte callback at physical `at`, returns at+4
// Install a real-mode interrupt handler in ROM: callback followed by IRET (flags set by fn reach the caller).
void int_hook(u8 vec, const char* name, std::function<void()> fn);
u32 rom_alloc(u32 n);                    // physical address in F000 segment
void irq_raise(int n);
void irq_lower(int n);
u64 emu_ns();                            // emulated time
// Run fn after `ns` of emulated time. Returns an id for cancel.
u32 sched(u64 ns, std::function<void()> fn);
void sched_cancel(u32 id);
// Run guest code from inside a callback until it returns (real mode far call / interrupt).
void call_far(u16 seg, u16 off);
void call_int(u8 vec);
// DMA
struct Dma { u32 addr, count, base, basecount; u8 mode; bool masked, tc; };
Dma& dma(int ch);
u32 dma_read(int ch, u8* out, u32 bytes);  // advances; raises tc

// ---------------- devices ----------------
void vga_init();
void vga_frame();                        // present the current screen through host_present
void vga_int10();                        // BIOS video services on C
void snd_init();                         // speaker, OPL, Sound Blaster, MPU-401
void snd_speaker(u8 port61);             // port 0x61 changed
double pit_freq(int ch);                 // current PIT channel frequency
void kbd_init();
void mouse_init();

// ---------------- DOS (dkern*, dpmi*) ----------------
void dos_init();
[[noreturn]] void dos_boot();            // load and run the configured program
void xms_init();
void ems_init();
void dpmi_init();
void mscdex_init();

// ---------------- extended memory, DPMI, MSCDEX (dmem*, dpmi*, dcd*) ----------------
// Physical layout agreed with the core. Call the four *_init above after dos_init(), once the
// BIOS and DOS vectors are installed; they chain themselves in front of int 15h/2Fh/21h.
//   0x000000-0x09FFFF  conventional memory (core)
//   0x0A0000-0x0BFFFF  video
//   0x0C0000-0x0C7FFF  video BIOS
//   0x0C8000-0x0CFFFF  private low memory of dmem/dpmi/dcd (device headers, stubs, real-mode stacks)
//   0x0D0000-0x0DFFFF  upper memory blocks (XMS fn 10h)
//   0x0E0000-0x0EFFFF  EMS page frame (plain RAM; dmem copies pages in and out)
//   0x0F0000-0x0FFFFF  system ROM (core)
//   0x100000-0x10FFFF  HMA (XMS). A20 is assumed always on.
//   0x110000-RAM_SIZE  extended memory pool shared by XMS, DPMI and int 15h. Use ext_alloc().
constexpr u32 DMEM_PRIV_BASE = 0xC8000, DMEM_PRIV_END = 0xD0000;
constexpr u32 DMEM_UMB_BASE = 0xD0000, DMEM_UMB_END = 0xE0000;
constexpr u32 DMEM_EMS_FRAME = 0xE0000;
constexpr u32 DMEM_EXT_BASE = 0x110000;
u32 ext_alloc(u32 bytes);                // page-aligned physical block above 1 MB, 0 if none
void ext_free(u32 addr);
u32 ext_largest();                       // bytes in the largest free block
// Character devices served by these modules ("EMMXXXX0", "MSCD001"). Returns the real-mode
// seg:off of the device header, or 0. The kernel may use it for int 21h AH=3Dh / 4400h / 4407h.
u32 dmem_device(const char* name);
// IOCTL read/write (int 21h AX=4402h/4403h) on such a device. Returns false on a device error.
bool dmem_ioctl(u32 hdr, bool write, u32 buf, u16 n);
// Run a real-mode far call with C's registers while a DPMI client is in protected mode. False if not applicable.
bool dpmi_rm_farcall(u32 target);
// Core: call when a DOS process terminates (int 21h AH=4Ch/00h, int 20h), before switching to the parent.
void dpmi_proc_exit(u16 psp);
bool dpmi_active();
// Optional core hook: run the machine (CPU, IRQs, timers, presentation) from inside a callback
// until `done` is set by a nested callback. dmem supplies a weak default.
void mach_run_until(const bool& done);
// Optional CPU hook: RAM contents in [addr, addr+len) were replaced by the host. Weak default is a no-op.
void cpu_mem_changed(u32 addr, u32 len);
// MSCDEX: mscdex_init() mounts `doscd=` through the VFS disc reader and installs an ISO 9660 DDrive
// (cdrom, read-only) with drive_mount(). cd_drive() is that DOS drive number (0=A, 3=D) or -1 if no disc.
int cd_drive();
// CD audio gain from the Sound Blaster mixer (0..1). Optional for dsnd to call.
void cd_audio_gain(float l, float r);

// ---------------- extensions (dmach*, dkern*, dmouse*) ----------------
// Init order: machine (RAM, ROM, PIC, PIT, DMA, CMOS, BIOS, int 10h -> vga_int10), vga_init, kbd_init, mouse_init,
// snd_init, dos_init, xms_init, ems_init, dpmi_init, mscdex_init, dos_boot.
// io_reg: `size` is in bytes (1, 2, 4). A handler gets the access unchanged unless the following port belongs to
// another handler. Unclaimed ports read as all ones.
// Dma: addr/base are physical byte addresses (page included); count/basecount are in bytes remaining (actual, not n-1).
// mode is the raw 8237 mode byte (0x10 = auto-init). dma_read sets tc at terminal count; the caller clears it.
// Without auto-init the channel is masked after tc.

// Run fn before the current handler of `vec`; return true when handled, false to fall through.
// Works for real-mode interrupts and for int_call().
void int_chain(u8 vec, const char* name, std::function<bool()> fn);
// Invoke the host handler of `vec` directly on C (for DPMI reflection). Flags stay in C.fl. False if none.
bool int_call(u8 vec);
void int_raw(u8 vec, u32 far, std::function<void()> fn);  // custom real-mode stub at seg:off plus its int_call() handler
u32 int_default(u8 vec);                 // seg:off (seg in the high half) of the ROM handler installed for vec
// Inside an int_hook handler: the handler has redirected CS:IP itself; don't touch the stacked flags.
void int_redirected();
void irq_mask(int n, bool masked);
bool irq_pending(int n);
bool a20_get();
void a20_set(bool on);
u8 pit_out(int ch);                      // current OUT pin of a PIT channel
u8 port61();                             // last value written to port 0x61
u32 dma_write(int ch, const u8* in, u32 bytes);  // device -> memory
void dma_on_change(int ch, std::function<void()> fn);  // called when the channel is (un)masked or reprogrammed
void emu_idle(u64 ns);                   // burn emulated time from inside a callback (skips ahead)
void emu_wait(std::function<bool()> pred);  // inside a callback: run the machine with interrupts on until pred()
double emu_cycles();                     // current instructions per ms
extern int dos_trace;                    // W98_DOSTRACE level (0 off)
// Called once per presented frame, before vga_frame.
void on_frame(std::function<void()> fn);

// Mouse cursor for the video module to overlay. x, y are in int 33h virtual coordinates within [0, w) x [0, h).
// mask: 16 screen-mask words then 16 cursor-mask words; hot spot hx, hy.
struct MouseCursor { bool visible; int x, y, w, h, hx, hy; bool text; u16 tmask, tcur; const u16* mask; };
MouseCursor mouse_cursor();

// ---- DOS services for other modules ----
u16 dos_alloc(u16 paras, u16* largest = nullptr);  // segment, 0 on failure
bool dos_free(u16 seg);
bool dos_resize(u16 seg, u16 paras, u16* largest = nullptr);
u16 dos_psp();
u32 dos_data_alloc(u32 bytes);           // permanent zeroed storage in conventional memory; returns linear address
void dos_on_exit(std::function<void(u16 psp)> fn);  // a process is terminating (not for TSRs)
u32 dos_device_add(const char* name, u16 attr);     // link a device header into the chain; returns linear address

// ---- drives ----
// Paths are canonical, uppercase, relative to the drive root, backslash separated, no leading backslash ("" = root).
enum { DA_RO = 1, DA_HIDDEN = 2, DA_SYS = 4, DA_LABEL = 8, DA_DIR = 0x10, DA_ARCH = 0x20 };
struct DEntry { std::string name; u8 attr = DA_ARCH; u32 size = 0; u16 time = 0, date = 0x2821; };  // DOS date/time
struct DFile {
    virtual ~DFile() {}
    virtual s32 read(void* buf, u32 n) = 0;
    virtual s32 write(const void* buf, u32 n) { return -1; }
    virtual s64 seek(s64 off, int whence) = 0;   // returns the new position
    virtual u32 size() = 0;
    virtual bool trunc() { return false; }       // cut at the current position
    u16 time = 0, date = 0x2821;
};
struct DDrive {
    virtual ~DDrive() {}
    bool cdrom = false, removable = false, readonly = false;
    virtual bool stat(const std::string& path, DEntry& e) = 0;
    virtual std::vector<DEntry> list(const std::string& dir) = 0;  // without "." and ".."
    virtual std::shared_ptr<DFile> open(const std::string& path, bool write, bool create, bool trunc) = 0;
    virtual bool remove(const std::string& path) { return false; }
    virtual bool mkdir(const std::string& path) { return false; }
    virtual bool rmdir(const std::string& path) { return false; }
    virtual bool rename(const std::string& a, const std::string& b) { return false; }
    virtual bool setattr(const std::string& path, u8 attr) { return false; }
    virtual std::string label() { return ""; }
    virtual u32 serial() { return 0x1234abcd; }
    // Sectors per cluster, free clusters, bytes per sector, total clusters.
    virtual void space(u16& spc, u16& freec, u16& bps, u16& total) { spc = 64; freec = 0; bps = 512; total = 0xffff; }
};
void drive_mount(int d, std::shared_ptr<DDrive> drv);  // 0 = A:, 2 = C:, 3 = D:; null unmounts
DDrive* drive_get(int d);
std::string drive_cwd(int d);            // canonical, no leading backslash
bool drive_chdir(int d, const std::string& path);
// A host directory as a drive. With `overlay` nonempty, `dir` stays untouched and writes go to overlay.
std::shared_ptr<DDrive> drive_host(const std::string& dir, const std::string& overlay, bool readonly = false);
void dos_datetime(s64 unix_time, u16& date, u16& time);
bool dos_load(const std::string& path, std::vector<u8>& out);  // read a whole file by DOS path

// ---- video (dvga*) ----
// VESA linear framebuffer. Optional core hook: return the physical base of `bytes` of plain, zeroed RAM reachable as
// RAM[base .. base+bytes) that lies outside the extended memory pool. Return 0 if unsupported; video then carves the
// buffer out of ext_alloc(). The core keeps it just above RAM_SIZE and sets cpu_ram_extra so the CPU reaches it.
u32 mach_lfb(u32 bytes);
extern u32 cpu_ram_extra;                // bytes of plain memory mapped after RAM_SIZE
// Refresh rate of the current video mode in Hz (about 70 for 320x200, 60 for 640x480).
double vga_refresh();

}  // namespace dos

bool dos_main();  // runs the game when g_game has dos=1; does not return in that case
