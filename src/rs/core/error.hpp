#pragma once

#include <cerrno>
#include <system_error>

namespace rs {

[[noreturn]] inline void throwErrno(const char *what, int err = errno)
{
    throw std::system_error(err, std::generic_category(), what);
}

} // namespace rs
