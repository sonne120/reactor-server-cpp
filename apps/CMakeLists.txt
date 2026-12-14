add_executable(rs-server server_main.cpp args.hpp)
target_link_libraries(rs-server PRIVATE rs::rs)
rs_set_warnings(rs-server)

add_executable(rs-client client_main.cpp args.hpp)
target_link_libraries(rs-client PRIVATE rs::rs)
rs_set_warnings(rs-client)
