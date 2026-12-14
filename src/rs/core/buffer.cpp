#include "rs/core/buffer.hpp"

#include <algorithm>
#include <cstring>
#include <sys/uio.h>

namespace rs {

void Buffer::retrieve(std::size_t n) noexcept
{
    if (n >= readable()) retrieveAll();
    else read_ += n;
}

std::string Buffer::retrieveAsString(std::size_t n)
{
    n = std::min(n, readable());
    std::string s(peek(), n);
    retrieve(n);
    return s;
}

void Buffer::append(std::string_view s)
{
    ensureWritable(s.size());
    std::memcpy(data_.data() + write_, s.data(), s.size());
    write_ += s.size();
}

void Buffer::ensureWritable(std::size_t n)
{
    if (writable() >= n) return;
    if (read_ + writable() >= n) {          // enough room if we compact
        const std::size_t r = readable();
        std::memmove(data_.data(), peek(), r);
        read_ = 0;
        write_ = r;
        return;
    }
    data_.resize(std::max(data_.size() * 2, write_ + n));
}

long Buffer::readFd(int fd)
{
    char spill[65536];
    iovec vec[2];
    const std::size_t w = writable();
    vec[0].iov_base = data_.data() + write_;
    vec[0].iov_len = w;
    vec[1].iov_base = spill;
    vec[1].iov_len = sizeof spill;
    const ssize_t n = ::readv(fd, vec, w < sizeof spill ? 2 : 1);
    if (n <= 0) return long(n);
    if (std::size_t(n) <= w) {
        write_ += std::size_t(n);
    } else {
        write_ = data_.size();
        append(spill, std::size_t(n) - w);
    }
    return long(n);
}

std::uint32_t Buffer::peekU32BE() const noexcept
{
    const auto *p = reinterpret_cast<const unsigned char *>(peek());
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3];
}

} // namespace rs
