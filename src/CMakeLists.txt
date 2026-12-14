add_library(rs STATIC
    rs/core/buffer.cpp
    rs/core/log.cpp
    rs/io/channel.cpp
    rs/io/pollers.cpp
    rs/io/timer_queue.cpp
    rs/io/event_loop.cpp
    rs/io/event_loop_thread_pool.cpp
    rs/io/signal_watcher.cpp
    rs/net/inet_address.cpp
    rs/net/socket_ops.cpp
    rs/net/acceptor.cpp
    rs/net/tcp_connection.cpp
    rs/net/tcp_server.cpp
    rs/net/tcp_client.cpp
    rs/auth/sha256.cpp
    rs/auth/base64url.cpp
    rs/auth/jwt.cpp
    rs/proto/messages.cpp
    rs/pubsub/metrics.cpp
    rs/pubsub/broker.cpp
    rs/server/handlers.cpp
    rs/server/broker_server.cpp)
add_library(rs::rs ALIAS rs)

target_include_directories(rs PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rs PUBLIC Threads::Threads PRIVATE nlohmann_json::nlohmann_json)
rs_set_warnings(rs)

if(RS_WITH_LIBKQUEUE AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBKQUEUE REQUIRED IMPORTED_TARGET libkqueue)
    target_compile_definitions(rs PRIVATE RS_USE_LIBKQUEUE=1)
    target_link_libraries(rs PRIVATE PkgConfig::LIBKQUEUE)
endif()
