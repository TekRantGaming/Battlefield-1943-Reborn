// See wsa_error.h.

#include "wsa_error.h"

#include <cerrno>

namespace bf::net {

uint32_t wsa_error_from_errno(int error)
{
    // Some hosts have two names for one value (EWOULDBLOCK and EAGAIN, ENOTSUP and EOPNOTSUPP), so a table and no
    // switch.
    static constexpr struct {
        int host;
        uint32_t guest;
    } table[] = {
        {EINTR, wsa::eintr},
        {EBADF, wsa::ebadf},
        {EACCES, wsa::eacces},
        {EFAULT, wsa::efault},
        {EINVAL, wsa::einval},
        {EMFILE, wsa::emfile},
        {EWOULDBLOCK, wsa::ewouldblock},
        {EAGAIN, wsa::ewouldblock},
        {EINPROGRESS, wsa::ewouldblock},
        {EALREADY, wsa::ealready},
        {ENOTSOCK, wsa::enotsock},
        {EDESTADDRREQ, wsa::edestaddrreq},
        {EMSGSIZE, wsa::emsgsize},
        {EPROTOTYPE, wsa::eprototype},
        {ENOPROTOOPT, wsa::enoprotoopt},
        {EPROTONOSUPPORT, wsa::eprotonosupport},
        {EOPNOTSUPP, wsa::eopnotsupp},
        {ENOTSUP, wsa::eopnotsupp},
        {EAFNOSUPPORT, wsa::eafnosupport},
        {EADDRINUSE, wsa::eaddrinuse},
        {EADDRNOTAVAIL, wsa::eaddrnotavail},
        {ENETDOWN, wsa::enetdown},
        {ENETUNREACH, wsa::enetunreach},
        {ENETRESET, wsa::enetreset},
        {ECONNABORTED, wsa::econnaborted},
        {ECONNRESET, wsa::econnreset},
        {ENOBUFS, wsa::enobufs},
        {EISCONN, wsa::eisconn},
        {ENOTCONN, wsa::enotconn},
        {EPIPE, wsa::eshutdown},
        {ETIMEDOUT, wsa::etimedout},
        {ECONNREFUSED, wsa::econnrefused},
        {ELOOP, wsa::eloop},
        {ENAMETOOLONG, wsa::enametoolong},
        {EHOSTUNREACH, wsa::ehostunreach},
#if !defined(_WIN32)  // names the Windows errno.h does not have
        {ESOCKTNOSUPPORT, wsa::esocktnosupport},
        {EPFNOSUPPORT, wsa::epfnosupport},
        {ESHUTDOWN, wsa::eshutdown},
        {ETOOMANYREFS, wsa::etoomanyrefs},
        {EHOSTDOWN, wsa::ehostdown},
#endif
    };
    for (const auto &row : table)
        if (row.host == error)
            return row.guest;
    return wsa::einval;
}

}  // namespace bf::net
