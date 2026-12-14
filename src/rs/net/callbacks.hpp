#pragma once

#include <cstddef>
#include <functional>
#include <memory>

namespace rs {

class Buffer;
class TcpConnection;
using TcpConnectionPtr = std::shared_ptr<TcpConnection>;

using ConnectionCallback    = std::function<void(const TcpConnectionPtr &)>;   // up and down
using MessageCallback       = std::function<void(const TcpConnectionPtr &, Buffer &)>;
using WriteCompleteCallback = std::function<void(const TcpConnectionPtr &)>;
using HighWaterMarkCallback = std::function<void(const TcpConnectionPtr &, std::size_t queued)>;
using CloseCallback         = std::function<void(const TcpConnectionPtr &)>;

} // namespace rs
