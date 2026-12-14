#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rs {

// Growable byte buffer with read/write indices.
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

    // One readv(); returns n, 0 on EOF, -1 on error.
    long readFd(int fd);

    std::uint32_t peekU32BE() const noexcept;

private:
    void ensureWritable(std::size_t n);

    std::vector<char> data_;
    std::size_t read_ = 0;
    std::size_t write_ = 0;
};

} // namespace rs
