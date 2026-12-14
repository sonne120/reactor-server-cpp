# reactor-server-cpp

A multi-reactor TCP publish/subscribe broker written in C++20 on raw POSIX sockets, with a small command-line client.
 There is no Boost, Asio or OpenSSL: the event loop, framing, timers, SHA-256, HMAC and JWT verification are all implemented in this repository.


## Contents

- [Architecture](#architecture)
- [Wire protocol](#wire-protocol)
- [Framing over TCP](#framing-over-tcp)
- [Authentication: JWT and HMAC](#authentication-jwt-and-hmac)
- [Defensive limits](#defensive-limits)
- [Build and run](#build-and-run)

## Architecture

```
                               rs-server process
 ┌───────────────────────────────────────────────────────────────────────────────────┐
 │  base loop (main thread)                                                          │
 │  ┌──────────┐  accept4 until EAGAIN   ┌──────────────────────┐                    │
 │  │ Acceptor │ ───────────────────────▶│ TcpServer            │ round-robin        │
 │  └──────────┘                         │ name → connection    │──────────┐         │
 │  SignalWatcher (SIGINT/SIGTERM)       └──────────────────────┘          │         │
 │  demo feed timer ──▶ BrokerServer::publish()                            │         │
 ├─────────────────────────────────────────────────────────────────────────┼─────────┤
 │  I/O loop 1 (thread)                 I/O loop 2 (thread)        ...     ▼         │
 │  ┌────────────────────────────┐     ┌────────────────────────────┐                │
 │  │ EventLoop                  │     │ EventLoop                  │                │
 │  │  Poller: epoll|kqueue|poll │     │  Poller                    │                │
 │  │  TimerQueue (sweep 250 ms) │     │  TimerQueue                │                │
 │  │  pending tasks ◀── wakeup  │     │  pending tasks             │                │
 │  │                            │     │                            │                │
 │  │  TcpConnection ×N          │     │  TcpConnection ×N          │                │
 │  │   in: Buffer → frames →    │     │                            │                │
 │  │       handler chain        │     │                            │                │
 │  │   out: deque<shared frame> │     │                            │                │
 │  │  Broker shard (subs table) │     │  Broker shard              │                │
 │  └────────────────────────────┘     └────────────────────────────┘                │
 └───────────────────────────────────────────────────────────────────────────────────┘
```

The base loop accepts connections and hands each one to an I/O loop in round-robin order. **A connection belongs to exactly one loop:** every read, write, subscription change and timeout for it runs on that loop's thread, so the data path takes no locks.

Other threads reach a loop only through `queueInLoop()`. It appends to a mutex-protected task list and wakes the loop out of `epoll_wait` / `kevent` / `poll` by writing to an `eventfd` (Linux) or a self-pipe (macOS, and with the `kqueue` poller).

### Publish path

```
publish("ticks.AAPL", data)            any thread
  │ seq = ++atomic
  │ frame = make_shared<const string>(encode(json))       ← encoded ONCE
  ├──queueInLoop──▶ loop 1: shard.exact["ticks.AAPL"] + shard.patterns["ticks.*"]
  │                           for each subscriber: policy.decide(queued, size, drops)
  │                             Send       → conn.send(frame)  (refcount++, no copy)
  │                             Drop       → seq gap visible to the client
  │                             Disconnect → forceClose()
  └──queueInLoop──▶ loop 2: same, for its own subscribers
```

Each I/O loop keeps its own shard of the subscription table. A published message is encoded once and shared by reference count across all loops and subscribers.

### Connection lifecycle

```
 Connecting ──connectEstablished()──▶ Connected ──shutdown()──▶ Disconnecting ──FIN sent──┐
                                          │                         │                    │
                                          │ read()==0 / EPIPE /     │ forceClose()       │
                                          │ ECONNRESET / forceClose │                    ▼
                                          └─────────────────────────┴──────────▶ Disconnected
                                                                    handleClose → server erases (base loop)
                                                                    → connectDestroyed (own loop, next iteration)
```

`Channel::tie()` holds a `weak_ptr` to the connection while its callbacks run, so a connection that closes itself inside a callback is not destroyed while that callback is still on the stack.

## Wire protocol

Every message, in both directions, is a length-prefixed frame:

```
 ┌──────────────────┬─────────────────────────────┐
 │ u32 length (BE)  │ payload                     │   client → server  ≤ 64 KiB (else: error + close)
 └──────────────────┴─────────────────────────────┘
```

### Client commands

Commands are plain text.

| Command              | Required scope            | Reply                                                    |
|----------------------|---------------------------|----------------------------------------------------------|
| `AUTH <jwt>`         | —                         | `authenticated`, or `error` and the connection is closed |
| `SUB <topic>`        | `broker:subscribe`        | `ok`                                                     |
| `UNSUB <topic>`      | `broker:subscribe`        | `ok`                                                     |
| `PUB <topic> <text>` | `broker:publish`          | `ok` with the sequence number                            |
| `PING`               | — (allowed before `AUTH`) | `pong`                                                   |
| `STATS`              | `broker:admin`            | server counters                                          |

Topics are exact (`ticks.AAPL`), prefix wildcards (`ticks.*`) or `*` for everything.

### Server messages

Replies are JSON objects, one per frame, identified by `type`:

| `type`          | Meaning                                                          |
|-----------------|------------------------------------------------------------------|
| `hello`         | Sent on connect; `auth` says whether `AUTH` is required          |
| `authenticated` | Token accepted; `sub` is the token subject                       |
| `ok`            | Command succeeded; `cmd` names it                                |
| `msg`           | Published message: `topic`, `seq`, `ts` (µs since epoch), `data` |
| `pong`          | Reply to `PING`                                                  |
| `stats`         | Counters, reply to `STATS`                                       |
| `error`         | `code` and `message`; see below                                  |
| `bye`           | Server is shutting down                                          |

Error codes: `unauthorized`, `auth_timeout`, `forbidden`, `unknown_command`, `bad_topic`, `limit`, `rate_limited`, `frame_too_large`.

### Example session

```
 client                                         server
   │ ─────────────── TCP connect ────────────────▶ │
   │ ◀── {"type":"hello","auth":true,"version":1}  │
   │ ── AUTH eyJhbGciOiJIUzI1NiJ9... ────────────▶ │  HS256 · iss · aud · exp/nbf (±30 s) · alg pinned
   │ ◀── {"type":"authenticated","sub":"alice"} ── │
   │ ── SUB ticks.* ─────────────────────────────▶ │  scope broker:subscribe
   │ ◀── {"type":"ok","cmd":"SUB",...} ─────────── │
   │ ◀── {"type":"msg","topic":"ticks.AAPL",       │
   │       "seq":42,"ts":...,"data":"{\"px\":190}"}│
   │ ── PING ────────────────────────────────────▶ │  every 15 s keeps the connection alive
   │ ◀── {"type":"pong"} ───────────────────────── │
   │ ◀── {"type":"bye","reason":"server shutdown"} │  SIGTERM: bye, flush, FIN
```

## Framing over TCP

TCP delivers an ordered stream of bytes, not messages. The 4-byte length prefix is what restores message boundaries. This section follows a frame from the network to the handler chain, and from a publisher back out to the socket.

### A frame inside a TCP segment

```
 ┌──────────┬──────────┬────────────┬────────────────────────────────────────────┐
 │ Ethernet │ IPv4     │ TCP        │ TCP payload                                │
 │ 14 B     │ 20 B     │ 20–60 B    │ up to the MSS (≈1460 B on a 1500 B MTU)    │
 └──────────┴──────────┴────────────┴────────────────────────────────────────────┘
 ◀──────── handled by the kernel ───▶◀──────── what readv() gives the app ───────▶
```

The kernel strips the headers and handles acknowledgements, retransmission and reordering. The application receives only payload bytes, in order, with no record of where one segment ended and the next began. A single segment can carry several small frames, and a 64 KiB frame spans about 45 segments.

### One frame, byte by byte

`SUB ticks.*` as produced by `frame::encode()`:

```
 offset    00 01 02 03   04 05 06 07 08 09 0A 0B 0C 0D 0E
         ┌─────────────┬──────────────────────────────────┐
 hex     │ 00 00 00 0B │ 53 55 42 20 74 69 63 6B 73 2E 2A │
 ascii   │             │ S  U  B  ␠  t  i  c  k  s  .  *  │
         └─────────────┴──────────────────────────────────┘
           length = 11   payload: 11 bytes
```

The length is an unsigned 32-bit integer in big-endian (network) byte order and counts only the payload, not the header.

### Why the prefix is needed

The sender writes three frames back to back. TCP may deliver them with boundaries in different places:

```
 sent       ┌─────┬────────────┬─────┬──────────────────┬─────┬──────────┐
            │ len │     A      │ len │        B         │ len │    C     │
            └─────┴────────────┴─────┴──────────────────┴─────┴──────────┘
 received   ├─────────── readv() #1 ───────────┤├────── readv() #2 ──────┤
                                               ▲
                                    the stream is cut inside B
```

| Read         | Input buffer holds                     | `frame::decode()` returns                 |
|--------------|----------------------------------------|-------------------------------------------|
| `readv()` #1 | header A, A, header B, first part of B | `Frame` (A), then `NeedMore`              |
| `readv()` #2 | rest of B, header C, C                 | `Frame` (B), `Frame` (C), then `NeedMore` |

The partial frame stays in the buffer until the rest of it arrives. No byte is lost and no frame is delivered twice.

### Receive path

```
 kernel socket receive buffer
        │  readable: EPOLLIN / EVFILT_READ / POLLIN
        ▼
 TcpConnection::handleRead()
        │  Buffer::readFd(): one readv() into the buffer's free space
        │  plus a 64 KiB stack spill area
        │  0 bytes read → the peer sent FIN → close
        ▼
 Buffer input_                                  more than 1 MiB buffered → close
        │
        ▼
 BrokerServer::onMessage(): repeat frame::decode(input_, 64 KiB)
        ├── NeedMore → return and wait for the next readable event
        ├── TooLarge → reply frame_too_large, shut the connection down
        └── Frame    → parseCommand() → handler chain
```

`Buffer` keeps separate read and write indices, so consuming a frame only moves `read_` forward and never copies the remaining bytes:

```
 0                 read_                     write_                size
 ┌─────────────────┬─────────────────────────┬─────────────────────┐
 │ consumed (free) │ readable                │ writable            │
 └─────────────────┴─────────────────────────┴─────────────────────┘
                   ├ 4 B ┤├─── length ───┤
                    header     payload
```

When space runs out, `append()` first slides the readable bytes back to offset 0 and grows the vector only if that is not enough. The spill area in `readFd()` lets one system call drain a large burst while an idle connection holds only a 4 KiB buffer.

The codec itself is a few lines ([`src/rs/proto/frame_codec.hpp`](src/rs/proto/frame_codec.hpp)):

```cpp
inline std::string encode(std::string_view payload)
{
    const auto n = std::uint32_t(payload.size());
    std::string out;
    out.reserve(kHeader + payload.size());
    out += char(n >> 24);
    out += char(n >> 16);
    out += char(n >> 8);
    out += char(n);
    out.append(payload);
    return out;
}

inline Decoded decode(Buffer &in, std::size_t maxPayload)
{
    if (in.readable() < kHeader) return {Status::NeedMore, {}};
    const std::uint32_t n = in.peekU32BE();
    if (n > maxPayload) return {Status::TooLarge, {}};
    if (in.readable() < kHeader + n) return {Status::NeedMore, {}};
    in.retrieve(kHeader);
    return {Status::Frame, in.retrieveAsString(n)};
}
```

`decode()` rejects an oversized length as soon as the 4-byte header arrives, before any of the body is buffered.

### Send path

```
 BrokerServer::publish()
        │  frame::encode(json) once → shared_ptr<const std::string>
        ▼
 TcpConnection::send()                 called from another thread: queueInLoop() to the owning loop
        │
        ▼
 output_: deque<Chunk{data, offset}>
        │
        ▼
 flush(): up to 16 chunks → iovec[16] → one sendmsg(MSG_NOSIGNAL)
        ├── everything written  → stop watching for writability
        ├── partial or EAGAIN   → keep the rest, watch for writability, resume in handleWrite()
        └── EPIPE / ECONNRESET  → close
```

A partial write is normal when the peer's receive window or the local send buffer is full. The queue records how far into its front chunk the kernel has accepted:

```
 before   ┌──────────────┬──────────────┬──────────────┐
          │ frame 1      │ frame 2      │ frame 3      │
          └──────────────┴──────────────┴──────────────┘
          ◀─── one sendmsg() ────▶
 after                           ┌──────┬──────────────┐
                                 │ 2 (½)│ frame 3      │   frame 1 popped,
                                 └──────┴──────────────┘   frame 2 offset moved forward
```

Writability is watched only while `output_` is non-empty. A level-triggered poller would otherwise wake the loop on every iteration for an idle socket. Both ends set `TCP_NODELAY`, so small frames are sent immediately instead of waiting for Nagle's algorithm; batching happens in user space through the `iovec` array.

## Authentication: JWT and HMAC

Clients authenticate with a JSON Web Token signed with HS256: an HMAC-SHA-256 over the token, keyed with `RS_JWT_SECRET`. SHA-256, HMAC and base64url are implemented in [`src/rs/auth/`](src/rs/auth/).

### Token structure

```
 eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9 . eyJhdWQiOiJycy1icm9rZXIiLCJleH... . akZkgIO7tH...
 └───────────── header ─────────────┘   └─────────── payload ───────────┘   └ signature ┘

 header     {"alg":"HS256","typ":"JWT"}
 payload    {"aud":"rs-broker","exp":1797281596,"iat":1797277996,
             "iss":"rs-server","scope":"broker:subscribe","sub":"alice"}
 signature  base64url( HMAC-SHA256(secret, "<header>.<payload>") )
```

Each part is base64url-encoded. The header and payload are readable by anyone; only the signature proves that the server issued them.

### HMAC

```
HMAC(K, m) = SHA256( (K ⊕ opad) ‖ SHA256( (K ⊕ ipad) ‖ m ) )      ipad = 0x36…, opad = 0x5c…
```

The key is padded to SHA-256's 64-byte block (or hashed first if longer), then the message is hashed twice with two derived keys. The nested hash is what protects against length-extension attacks, to which a plain `SHA256(key ‖ message)` is vulnerable. The implementation is [`hmacSha256()`](src/rs/auth/sha256.cpp) in about 20 lines.

### Verification

`jwt::Verifier::verify()` ([`src/rs/auth/jwt.cpp`](src/rs/auth/jwt.cpp)) checks the token in this order and stops at the first failure:

| Step | Check                                                           | Error                                |
|------|-----------------------------------------------------------------|--------------------------------------|
| 1    | Exactly three parts separated by `.`                            | `Malformed`                          |
| 2    | Header decodes and `alg` is `HS256`                             | `UnsupportedAlg` (blocks `alg:none`) |
| 3    | Recomputed HMAC equals the signature, compared in constant time | `BadSignature`                       |
| 4    | Payload decodes; `exp` is present                               | `MissingExpiry`                      |
| 5    | `exp` and `nbf` against the current time, ±30 s leeway          | `Expired`, `NotYetValid`             |
| 6    | `iss` = `rs-server`, `aud` = `rs-broker`                        | `WrongIssuer`, `WrongAudience`       |

The signature is checked before the payload is parsed, so claims are never read from an unverified token. The comparison in step 3 touches every byte regardless of where the first mismatch is, so response timing reveals nothing about the correct signature:

```cpp
unsigned char diff = 0;
for (std::size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
return diff == 0;
```

A valid token only **authenticates** the client. **Authorization** happens per command: the handler chain checks the token's `scope` against the scope each command requires (see [Client commands](#client-commands)).

## Defensive limits

| Threat             | Defence                                 | Limit              |
|--------------------|-----------------------------------------|--------------------|
| No `AUTH` sent     | auth deadline, per-loop sweep           | 5 s                |
| Idle or dead peer  | idle timeout + `SO_KEEPALIVE`           | 60 s               |
| Huge length prefix | rejected before buffering the body      | 64 KiB             |
| Slow subscriber    | drop frames, then disconnect            | 1 MiB / 1000 drops |
| Command flood      | token bucket; close after 20 violations | 200/s, burst 400   |
| Subscription spam  | cap per connection                      | 64                 |
| Too many clients   | cap at accept                           | 10 000             |
| Token guessing     | one `AUTH` attempt, then close          | —                  |
| `alg:none`         | only `HS256` accepted                   | —                  |
| MAC timing attack  | constant-time compare                   | —                  |
| fd exhaustion      | spare fd: accept and close on `EMFILE`  | —                  |
| `SIGPIPE`          | `MSG_NOSIGNAL` / `SO_NOSIGPIPE`         | —                  |

## Build and run

```bash
cmake -S . -B build/make -DCMAKE_BUILD_TYPE=Debug
cmake --build build/make -j8
ctest --test-dir build/make
```

```bash
./build/make/apps/rs-server --threads 4 --demo-feed 50   # terminal 1
./build/make/apps/rs-client --sub 'ticks.*'              # terminal 2
./build/make/apps/rs-client --pub chat --msg "hello"     # terminal 3
```

To enable authentication, run this in every terminal first (any secret of 16+ bytes, the same everywhere):

```bash
export RS_JWT_SECRET=change-me-to-a-long-random-secret
export RS_TOKEN=$(./build/make/apps/rs-server token --sub alice --scope broker:subscribe --scope broker:publish)
```

`--demo-feed 50` publishes 50 simulated ticks per second on `ticks.AAPL`, `ticks.MSFT`, `ticks.NVDA` and `ticks.TSLA`. `Ctrl+C` stops the server gracefully.

| Flag            | `rs-server` | `rs-server token`  | `rs-client`       |
|-----------------|-------------|--------------------|-------------------|
| `--bind`        | `127.0.0.1` | —                  | —                 |
| `--host`        | —           | —                  | `127.0.0.1`       |
| `--port`        | `9555`      | —                  | `9555`            |
| `--threads`     | `2`         | —                  | —                 |
| `--poller`      | `auto`      | —                  | —                 |
| `--demo-feed`   | off         | —                  | —                 |
| `--log`         | `info`      | —                  | `warn`            |
| `--sub`         | —           | `anonymous`        | topic, repeatable |
| `--scope`       | —           | `broker:subscribe` | —                 |
| `--ttl`         | —           | `3600`             | —                 |
| `--token`       | —           | —                  | `$RS_TOKEN`       |
| `--pub` `--msg` | —           | —                  | topic, text       |

CMake options: `RS_BUILD_TESTS` (`ON`), `RS_ENABLE_SANITIZERS`, `RS_ENABLE_TSAN`, `RS_WITH_LIBKQUEUE` (Linux only).
