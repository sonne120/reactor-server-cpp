#include "rs/net/inet_address.hpp"

#include <arpa/inet.h>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <stdexcept>

namespace rs {

InetAddress::InetAddress() noexcept = default;

InetAddress::InetAddress(const sockaddr *sa, socklen_t len) noexcept : len_(len)
{
    std::memcpy(&storage_, sa, std::min<std::size_t>(len, sizeof storage_));
}

InetAddress InetAddress::parse(const std::string &ip, std::uint16_t port)
{
    InetAddress a;
    auto *v4 = reinterpret_cast<sockaddr_in *>(&a.storage_);
    auto *v6 = reinterpret_cast<sockaddr_in6 *>(&a.storage_);
    if (::inet_pton(AF_INET, ip.c_str(), &v4->sin_addr) == 1) {
        v4->sin_family = AF_INET;
        v4->sin_port = htons(port);
        a.len_ = sizeof(sockaddr_in);
    } else if (::inet_pton(AF_INET6, ip.c_str(), &v6->sin6_addr) == 1) {
        v6->sin6_family = AF_INET6;
        v6->sin6_port = htons(port);
        a.len_ = sizeof(sockaddr_in6);
    } else {
        throw std::invalid_argument("not a numeric IP address: " + ip);
    }
    return a;
}

std::vector<InetAddress> InetAddress::resolve(const std::string &host, std::uint16_t port)
{
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo *res = nullptr;
    const std::string service = std::to_string(port);
    if (const int rc = ::getaddrinfo(host.c_str(), service.c_str(), &hints, &res); rc != 0)
        throw std::runtime_error("resolve " + host + ": " + ::gai_strerror(rc));
    std::vector<InetAddress> out;
    for (addrinfo *ai = res; ai; ai = ai->ai_next) out.emplace_back(ai->ai_addr, ai->ai_addrlen);
    ::freeaddrinfo(res);
    return out;
}

std::uint16_t InetAddress::port() const noexcept
{
    if (family() == AF_INET) return ntohs(reinterpret_cast<const sockaddr_in *>(&storage_)->sin_port);
    if (family() == AF_INET6) return ntohs(reinterpret_cast<const sockaddr_in6 *>(&storage_)->sin6_port);
    return 0;
}

std::string InetAddress::ip() const
{
    char buf[INET6_ADDRSTRLEN] = {};
    if (family() == AF_INET)
        ::inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in *>(&storage_)->sin_addr, buf, sizeof buf);
    else if (family() == AF_INET6)
        ::inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6 *>(&storage_)->sin6_addr, buf, sizeof buf);
    return buf;
}

std::string InetAddress::toString() const
{
    return family() == AF_INET6 ? "[" + ip() + "]:" + std::to_string(port()) : ip() + ":" + std::to_string(port());
}

} // namespace rs
