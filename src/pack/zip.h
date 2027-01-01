// Read-only zip / zip64 archive. Standalone: no runtime dependencies, safe to use from frontends.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace zip {

struct Entry {
    std::string name;      // as stored, with '/' separators
    uint64_t size = 0, csize = 0, header = 0;
    uint32_t crc = 0;
    uint16_t method = 0, flags = 0;  // 0 stored, 8 deflate
    int64_t mtime = 0;     // unix seconds
    bool dir = false;
    mutable int64_t data = -1;  // offset of the payload, resolved lazily
};

class Archive {
public:
    Archive() = default;
    Archive(const Archive&) = delete;
    Archive& operator=(const Archive&) = delete;
    ~Archive() { close(); }

    bool open(const std::string& path, std::string& err);
    void close();
    int fd() const { return fd_; }
    const std::vector<Entry>& entries() const { return ents_; }
    const Entry* find(const std::string& name) const;  // case-insensitive

    // Offset of the payload in the file, or -1 if the local header is damaged.
    int64_t offset(const Entry& e) const;
    // Raw read of a stored entry.
    int64_t read(const Entry& e, void* buf, uint64_t n, uint64_t off) const;
    // Whole entry, inflated if needed and checked against its CRC.
    bool load(const Entry& e, std::string& out, uint64_t limit = 256ull << 20) const;
    // Stream the decoded entry to sink(buf, n). False on damage or if sink refuses.
    template <class F> bool extract(const Entry& e, F sink) const {
        return extract_(e, [](void* c, const void* b, size_t n) { return (*(F*)c)(b, n); }, &sink);
    }

private:
    bool extract_(const Entry& e, bool (*sink)(void*, const void*, size_t), void* ctx) const;
    int fd_ = -1;
    uint64_t fsize_ = 0;
    std::vector<Entry> ents_;
};

// pread that retries short reads.
bool pread_all(int fd, void* buf, uint64_t n, uint64_t off);

}  // namespace zip
