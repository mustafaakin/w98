#include "zip.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace zip {

static uint16_t u16_(const uint8_t* p) { return p[0] | p[1] << 8; }
static uint32_t u32_(const uint8_t* p) { return uint32_t(u16_(p)) | uint32_t(u16_(p + 2)) << 16; }
static uint64_t u64_(const uint8_t* p) { return uint64_t(u32_(p)) | uint64_t(u32_(p + 4)) << 32; }

bool pread_all(int fd, void* buf, uint64_t n, uint64_t off) {
    auto* b = (uint8_t*)buf;
    while (n) {
        ssize_t r = ::pread(fd, b, std::min<uint64_t>(n, 1 << 30), off);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return false;
        b += r; n -= r; off += r;
    }
    return true;
}

static int64_t dos_time(uint16_t d, uint16_t t) {
    if (!d) return 900000000;
    struct tm m{};
    m.tm_year = (d >> 9) + 80; m.tm_mon = std::max(0, ((d >> 5) & 15) - 1); m.tm_mday = std::max(1, d & 31);
    m.tm_hour = t >> 11; m.tm_min = (t >> 5) & 63; m.tm_sec = (t & 31) * 2;
    return timegm(&m);
}

void Archive::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1; fsize_ = 0; ents_.clear();
}

bool Archive::open(const std::string& path, std::string& err) {
    close();
    auto fail = [&](const char* m) { err = m; close(); return false; };
    fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd_ < 0) return fail("cannot open the file");
    struct stat st;
    if (fstat(fd_, &st) || !S_ISREG(st.st_mode)) return fail("not a file");
    fsize_ = st.st_size;
    if (fsize_ < 22) return fail("not a zip archive");

    uint64_t tail = std::min<uint64_t>(fsize_, 22 + 65535 + 20), tbase = fsize_ - tail;
    std::vector<uint8_t> t(tail);
    if (!pread_all(fd_, t.data(), tail, tbase)) return fail("read error");
    int64_t e = -1;
    for (int64_t i = int64_t(tail) - 22; i >= 0; i--)
        if (u32_(&t[i]) == 0x06054b50 && i + 22 + u16_(&t[i + 20]) <= int64_t(tail)) { e = i; break; }
    if (e < 0) return fail("not a zip archive");
    const uint8_t* h = &t[e];
    uint64_t count = u16_(h + 10), cdsize = u32_(h + 12), cdoff = u32_(h + 16);
    uint32_t disk = u16_(h + 4);
    uint64_t eocd = tbase + e;

    uint8_t loc[20];
    if (eocd >= 20 && pread_all(fd_, loc, 20, eocd - 20) && u32_(loc) == 0x07064b50) {
        uint64_t o = u64_(loc + 8); uint8_t z[56];
        if (o > eocd || eocd - o < 56 || !pread_all(fd_, z, 56, o) || u32_(z) != 0x06064b50) return fail("damaged zip64 directory");
        disk = u32_(z + 16); count = u64_(z + 32); cdsize = u64_(z + 40); cdoff = u64_(z + 48);
    } else if (cdsize == 0xffffffff || cdoff == 0xffffffff) return fail("missing zip64 directory");
    if (disk) return fail("split archives are not supported");
    if (cdoff > fsize_ || cdsize > fsize_ - cdoff || cdsize > (256u << 20) || count > cdsize / 46) return fail("damaged zip directory");
    std::vector<uint8_t> cd(cdsize);
    if (cdsize && !pread_all(fd_, cd.data(), cdsize, cdoff)) return fail("read error");

    ents_.reserve(count);
    uint64_t p = 0;
    for (uint64_t i = 0; i < count; i++) {
        if (cdsize - p < 46 || u32_(&cd[p]) != 0x02014b50) return fail("damaged zip directory");
        const uint8_t* c = &cd[p];
        uint32_t nl = u16_(c + 28), xl = u16_(c + 30), cl = u16_(c + 32);
        if (cdsize - p < 46 + uint64_t(nl) + xl + cl) return fail("damaged zip directory");
        Entry en;
        en.flags = u16_(c + 8); en.method = u16_(c + 10); en.mtime = dos_time(u16_(c + 14), u16_(c + 12));
        en.crc = u32_(c + 16); en.csize = u32_(c + 20); en.size = u32_(c + 24); en.header = u32_(c + 42);
        uint32_t attr = u32_(c + 38), dsk = u16_(c + 34);
        en.name.assign((const char*)c + 46, nl);
        for (const uint8_t *x = c + 46 + nl, *end = x + xl; end - x >= 4;) {
            uint16_t id = u16_(x), len = u16_(x + 2); x += 4;
            if (end - x < len) break;
            const uint8_t* v = x; int left = len;
            auto take = [&](uint64_t& f) { if (f == 0xffffffff && left >= 8) { f = u64_(v); v += 8; left -= 8; } };
            if (id == 1) { take(en.size); take(en.csize); take(en.header); if (dsk == 0xffff && left >= 4) dsk = u32_(v); }
            else if (id == 0x5455 && len >= 5 && (v[0] & 1)) en.mtime = u32_(v + 1);
            else if (id == 0x7075 && len > 5 && v[0] == 1 && u32_(v + 1) == crc32(0, c + 46, nl)) en.name.assign((const char*)v + 5, len - 5);
            x += len;
        }
        p += 46 + nl + xl + cl;
        if (dsk) return fail("split archives are not supported");
        std::replace(en.name.begin(), en.name.end(), '\\', '/');
        en.dir = (!en.name.empty() && en.name.back() == '/') || ((attr & 0x10) && !en.size);
        if (en.header >= fsize_ || en.csize > fsize_) return fail("damaged zip entry");
        if (en.method == 0 && en.csize != en.size && !en.dir) return fail("damaged zip entry");
        ents_.push_back(std::move(en));
    }
    return true;
}

const Entry* Archive::find(const std::string& name) const {
    for (auto& e : ents_) {
        if (e.name.size() != name.size()) continue;
        size_t i = 0;
        while (i < name.size() && tolower((unsigned char)e.name[i]) == tolower((unsigned char)name[i])) i++;
        if (i == name.size()) return &e;
    }
    return nullptr;
}

int64_t Archive::offset(const Entry& e) const {
    if (e.data >= 0) return e.data;
    uint8_t h[30];
    if (e.header > fsize_ || fsize_ - e.header < 30 || !pread_all(fd_, h, 30, e.header) || u32_(h) != 0x04034b50) return -1;
    uint64_t o = e.header + 30 + u16_(h + 26) + u16_(h + 28);
    if (o > fsize_ || e.csize > fsize_ - o) return -1;
    return e.data = int64_t(o);
}

int64_t Archive::read(const Entry& e, void* buf, uint64_t n, uint64_t off) const {
    if (e.method || (e.flags & 1)) return -1;
    int64_t base = offset(e);
    if (base < 0) return -1;
    if (off >= e.size) return 0;
    n = std::min(n, e.size - off);
    return pread_all(fd_, buf, n, base + off) ? int64_t(n) : -1;
}

bool Archive::extract_(const Entry& e, bool (*sink)(void*, const void*, size_t), void* ctx) const {
    if (e.flags & 1) return false;
    int64_t base = offset(e);
    if (base < 0) return false;
    constexpr size_t CH = 256 << 10;
    std::vector<uint8_t> in(std::min<uint64_t>(CH, std::max<uint64_t>(e.csize, 1)));
    uLong crc = crc32(0, nullptr, 0);
    uint64_t done = 0, outn = 0;
    auto put = [&](const uint8_t* b, size_t n) {
        if (n > e.size - outn) return false;
        crc = crc32(crc, b, uInt(n)); outn += n;
        return !n || sink(ctx, b, n);
    };
    if (e.method == 0) {
        while (done < e.csize) {
            size_t n = std::min<uint64_t>(in.size(), e.csize - done);
            if (!pread_all(fd_, in.data(), n, base + done) || !put(in.data(), n)) return false;
            done += n;
        }
    } else if (e.method == 8) {
        std::vector<uint8_t> out(std::min<uint64_t>(CH, std::max<uint64_t>(e.size, 1)) + 1);
        z_stream z{};
        if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return false;
        bool ok = true;
        for (;;) {
            if (!z.avail_in && done < e.csize) {
                size_t n = std::min<uint64_t>(in.size(), e.csize - done);
                if (!pread_all(fd_, in.data(), n, base + done)) { ok = false; break; }
                done += n; z.next_in = in.data(); z.avail_in = uInt(n);
            }
            z.next_out = out.data(); z.avail_out = uInt(out.size());
            int r = inflate(&z, Z_NO_FLUSH);
            if (r != Z_OK && r != Z_STREAM_END) { ok = false; break; }
            if (!put(out.data(), out.size() - z.avail_out)) { ok = false; break; }
            if (r == Z_STREAM_END) break;
        }
        inflateEnd(&z);
        if (!ok) return false;
    } else return false;
    return outn == e.size && uint32_t(crc) == e.crc;
}

bool Archive::load(const Entry& e, std::string& out, uint64_t limit) const {
    out.clear();
    if (e.size > limit) return false;
    if (e.method == 8 && e.size > e.csize * 1032 + 1024) return false;  // beyond deflate's best ratio
    out.reserve(e.size);
    if (extract(e, [&](const void* b, size_t n) { out.append((const char*)b, n); return true; })) return true;
    out.clear();
    return false;
}

}  // namespace zip
