#pragma once

#include <cstdint>
#include <string>
#include <sys/socket.h>
#include <vector>

namespace rs {

// IPv4/IPv6 endpoint.
class InetAddress {
public:
    InetAddress() noexcept;
    InetAddress(const sockaddr *sa, socklen_t len) noexcept;

    // Numeric only, no DNS.
    static InetAddress parse(const std::string &ip, std::uint16_t port);
    // Blocking DNS lookup.
    static std::vector<InetAddress> resolve(const std::string &host, std::uint16_t port);

    int family() const noexcept { return storage_.ss_family; }
    const sockaddr *sockaddrPtr() const noexcept { return reinterpret_cast<const sockaddr *>(&storage_); }
    sockaddr *sockaddrPtr() noexcept { return reinterpret_cast<sockaddr *>(&storage_); }
    socklen_t length() const noexcept { return len_; }
    std::uint16_t port() const noexcept;
    std::string ip() const;
    std::string toString() const;    // "1.2.3.4:80" / "[::1]:80"

private:
    sockaddr_storage storage_{};
    socklen_t len_ = 0;
};

} // namespace rs
