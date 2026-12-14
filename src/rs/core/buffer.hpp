#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rs {

// Growable byte buffer with separate read/write indices (no memmove per read).
//
//   +-------------------+------------------+------------------+
//   | consumed (free)   |  readable bytes  |  writable bytes  |
//   +-------------------+------------------+------------------+
//   0              readIndex          writeIndex           size
class Buffer {
public:
    explicit Buffer(std::size_t initial = 4096) : data_(initial) {}

    std::size_t readable() const noexcept { return write_ - read_; }
    std::size_t writable() const noexcept { return data_.size() - write_; }
    const char *peek() const noexcept { return data_.data() + read_; }
    std::string_view view() const noexcept { return {peek(), readable()}; }

    void retrieve(std::size_t n) noexcept;
    void retrieveAll() noexcept { read_ = write_ = 0; }
    std::string retrieveAsString(std::size_t n);

    void append(std::string_view s);
    void append(const void *p, std::size_t n) { append({static_cast<const char *>(p), n}); }

    // Reads everything available with one readv() into the buffer plus a 64 KiB
    // stack spill area, so an idle connection costs only `initial` bytes.
    // Returns bytes read, 0 on EOF, -1 on error (errno set).
    long readFd(int fd);

    std::uint32_t peekU32BE() const noexcept;

private:
    void ensureWritable(std::size_t n);

    std::vector<char> data_;
    std::size_t read_ = 0;
    std::size_t write_ = 0;
};

} // namespace rs
