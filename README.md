# reactor-server-cpp

A **multi-reactor TCP pub/sub broker in C++20** on raw POSIX sockets. It ships with a small client. There is no Boost, Asio or OpenSSL: the only dependency is nlohmann/json (plus GoogleTest for the tests).

It covers the networking topics C++ interviews tend to ask about:

| Topic | Where |
|---|---|
| `epoll` / `kqueue` / `poll` behind one interface | `src/rs/io/pollers.cpp` |
| Non-blocking sockets, `accept4` (Linux) / `accept`+`fcntl` (macOS), `EAGAIN` loops, `EMFILE` handling | `net/socket_ops.cpp`, `net/acceptor.cpp` |
| One loop per thread, cross-thread task queue, eventfd / self-pipe wake-up | `io/event_loop.cpp`, `io/event_loop_thread_pool.cpp` |
| Length-prefixed framing over a byte stream | `proto/frame_codec.hpp` |
| Output queue, `sendmsg` with `iovec[]`, `EPOLLOUT` only while needed | `net/tcp_connection.cpp` |
| Backpressure: slow-consumer drop / disconnect, input caps, rate limit | `pubsub/backpressure.hpp`, `proto/token_bucket.hpp` |
| JWT HS256 with SHA-256/HMAC written from scratch, constant-time compare | `auth/` |
| Authentication vs authorization (scopes) | `server/handlers.cpp` |
| Timers (min-heap), auth/idle timeouts, graceful shutdown on SIGTERM | `io/timer_queue.cpp`, `io/signal_watcher.cpp` |
| Non-blocking connect, reconnect with exponential backoff + jitter | `net/tcp_client.cpp` |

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

**A connection belongs to exactly one loop.** Every read, write, subscription change and timeout for it happens on that loop's thread, so the data path takes no locks. Other threads talk to a loop only through `queueInLoop()`: a mutex-protected task vector plus an `eventfd` write (a self-pipe on macOS and for kqueue) that wakes the blocked `epoll_wait`/`kevent`/`poll`.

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

`Channel::tie()` holds a `weak_ptr` to the connection while its callbacks run, so a connection that closes itself mid-callback is not destroyed under its own stack frame.

## Design patterns

| Pattern | Class | Why |
|---|---|---|
| **Reactor** (Schmidt) | `EventLoop` + `Channel` | demultiplex readiness → dispatch to handlers |
| **Acceptor-Connector** (Schmidt) | `Acceptor`, `TcpClient` | separate connection setup from protocol |
| **Strategy** | `Poller` (epoll / kqueue / poll), `BackpressurePolicy` | swap mechanisms without touching callers |
| **Factory Method** | `Poller::create(kind)` | pick the best backend per OS |
| **Observer** | `Channel` callbacks, `ConnectionCallback` | transport notifies protocol |
| **Chain of Responsibility** | `RateLimit → Authentication → Authorization → Dispatch` | each concern is one small class |
| **Command** | `SubscribeCommand`, `PublishCommand`, … in `CommandRegistry` | verbs are objects with a required scope |
| **Mediator** | `Broker` | publishers and subscribers never know each other |
| **Builder** | `BrokerServer::Builder`, `jwt::TokenBuilder` | readable config, validated in `build()` |
| **Facade** | `BrokerServer` | one class wires transport, protocol, auth, pub/sub |
| **State** | `TcpConnection::State`, `TcpClient::State` | explicit lifecycles, no boolean soup |
| **RAII** | `UniqueFd`, loops, timers | no leaked fds on any error path |

## Wire protocol

Each message, in both directions, is one frame:

```
 ┌──────────────────┬─────────────────────────────┐
 │ u32 length (BE)  │ payload                     │   client → server  ≤ 64 KiB (else: error + close)
 └──────────────────┴─────────────────────────────┘
```

Client → server (text):

| Command | Scope | Reply |
|---|---|---|
| `AUTH <jwt>` | — | `authenticated` / `error unauthorized` + close |
| `SUB <topic>` / `SUB ticks.*` / `SUB *` | `broker:subscribe` | `ok` |
| `UNSUB <topic>` | `broker:subscribe` | `ok` |
| `PUB <topic> <text>` | `broker:publish` | `ok` with `seq` |
| `PING` | — (allowed before AUTH) | `pong` |
| `STATS` | `broker:admin` | counters |

Server → client (JSON):

```
 client                                         server
   │ ─────────────── TCP connect ────────────────▶ │
   │ ◀── {"type":"hello","auth":true,"version":1}  │
   │ ── AUTH eyJhbGciOiJIUzI1NiJ9... ────────────▶ │  HS256 · iss · aud · exp/nbf (±30 s) · alg pinned
   │ ◀── {"type":"authenticated","sub":"vitah"} ── │
   │ ── SUB ticks.* ─────────────────────────────▶ │  scope broker:subscribe
   │ ◀── {"type":"ok","cmd":"SUB",...} ─────────── │
   │ ◀── {"type":"msg","topic":"ticks.AAPL",       │
   │       "seq":42,"ts":...,"data":"{\"px\":190}"}│
   │ ── PING ────────────────────────────────────▶ │  every 15 s keeps the connection alive
   │ ◀── {"type":"pong"} ───────────────────────── │
   │ ◀── {"type":"bye","reason":"server shutdown"} │  SIGTERM: bye, flush, FIN
```

## Defensive limits

| Threat | Defence | Default |
|---|---|---|
| Client never authenticates | auth deadline, checked by a per-loop sweep (no timer per socket) | 5 s |
| Idle / dead peers | idle timeout + `SO_KEEPALIVE` | 60 s |
| Giant length prefix (memory DoS) | checked **before** buffering the body | 64 KiB |
| Slow subscriber | drop frames above the soft queue limit, disconnect after N drops in a row | 1 MiB / 1000 |
| Command flood | token bucket per connection; repeated violations close | 200/s, burst 400 |
| Token guessing | one `AUTH` attempt per connection, then close | — |
| `alg:none` / alg confusion | `alg` must be `HS256`; claims are parsed only after the signature checks out | — |
| Timing oracle on the MAC | constant-time comparison | — |
| fd exhaustion | `EMFILE`: free a reserved fd, accept + close, re-reserve (no busy loop) | — |
| Too many clients | connection cap at accept | 10 000 |
| `SIGPIPE` | `MSG_NOSIGNAL` (Linux) / `SO_NOSIGPIPE` (macOS) | — |

## Build and run

```bash
# macOS
brew install cmake ninja googletest
# Ubuntu
sudo apt install cmake ninja-build libgtest-dev

cmake --preset debug && cmake --build --preset debug && ctest --preset debug
```

```bash
export RS_JWT_SECRET=$(openssl rand -hex 32)          # unset = open server (dev only)

./build/debug/apps/rs-server --threads 4 --demo-feed 50          # ticks.AAPL/MSFT/NVDA/TSLA, 50 msg/s

export RS_TOKEN=$(./build/debug/apps/rs-server token --sub vitah --scope broker:subscribe)
./build/debug/apps/rs-client --sub 'ticks.*'

PUB=$(./build/debug/apps/rs-server token --sub bot --scope broker:publish)
./build/debug/apps/rs-client --token "$PUB" --pub chat --msg "hello"
```

Server flags: `--bind`, `--port` (9555), `--threads` (2), `--poller auto|epoll|kqueue|poll`, `--demo-feed N`, `--log debug`.
Client flags: `--host`, `--port`, `--token` (or `$RS_TOKEN`), `--sub` (repeatable), `--pub topic --msg text`.

## Tests

About 40 GoogleTest cases. The `Pollers/*` suite runs once per available backend, so the count varies by platform.

| Area | Checks |
|---|---|
| Crypto | NIST SHA-256 vectors (incl. 10⁶ × `a` streamed), RFC 4231 HMAC (incl. long key), base64url every length 0..300 |
| JWT | valid claims, exp with leeway, nbf, wrong key/iss/aud, tampered payload, `alg:none`, malformed |
| Codec | frames split at 1/3/4096 bytes, oversized length detected from the header alone, `readv` spill buffer |
| Event loop | readable dispatch + removal inside the callback, one-shot writable interest, 1000 cross-thread tasks + quit, timers |
| Server end-to-end | fan-out over 4 I/O threads with wildcards, authn vs authz, bad token closes, auth timeout, oversized frame, rate limit, **slow consumer dropped then disconnected while a fast one gets every frame**, graceful `bye`, client reconnect with backoff |

CI runs Debug, **ASan+UBSan** and **TSan** on Linux with epoll, poll and **kqueue via libkqueue**, and Debug on macOS with native kqueue.

## Layout

```
src/rs/core     UniqueFd, Buffer, logging
src/rs/io       Channel, Poller strategies, EventLoop, TimerQueue, thread pool, signals
src/rs/net      InetAddress, socket ops, Acceptor, TcpConnection, TcpServer, TcpClient
src/rs/auth     SHA-256, HMAC, base64url, JWT
src/rs/proto    framing, messages, token bucket
src/rs/pubsub   Broker, topics, backpressure, metrics
src/rs/server   Session, handler chain + commands, BrokerServer facade
apps/           rs-server, rs-client
tests/          GoogleTest suites
```
