#include <openssl/err.h>
#include <netinet/tcp.h>

#include <pans/socket.h>
#include <pans/hook.h>
#include <pans/fd_manager.h>
#include <pans/iomanager.h>
#include <pans/logger/log.h>

namespace pans
{
namespace
{
LoggerPtr g_logger = PANS_LOG_NAME("system");
} // namespace

Socket::ptr Socket::CreateTCP(const Address::ptr& address)
{
    if (!address)
    {
        errno = EINVAL;
        return {};
    }
    return std::make_shared<Socket>(address->getFamily(), TCP);
}

Socket::ptr Socket::CreateUDP(const Address::ptr& address)
{
    if (!address)
    {
        errno = EINVAL;
        return {};
    }
    auto s = std::make_shared<Socket>(address->getFamily(), UDP);
    s->m_connect.store(true, std::memory_order_seq_cst); /* UDP 无链接，可以直接通讯 */
    return s->newSock() ? s : nullptr;
}

Socket::ptr Socket::CreateTCPSocket_v4()
{
    return std::make_shared<Socket>(IPv4, TCP);
}


Socket::ptr Socket::CreateTCPSocket_v6()
{
    return std::make_shared<Socket>(IPv6, TCP);
}

Socket::ptr Socket::CreateUnixTCPSocket()
{
    return std::make_shared<Socket>(UNIX, TCP);
}

Socket::ptr Socket::CreateUDPSocket_v4()
{
    return CreateUDP(std::make_shared<IPv4Address>());
}

Socket::ptr Socket::CreateUDPSocket_v6()
{
    return CreateUDP(std::make_shared<IPv6Address>());
}

Socket::ptr Socket::CreateUnixUDPSocket()
{
    return CreateUDP(std::make_shared<UnixAddress>());
}

Socket::Socket(const int family, const int type, const int protocol) noexcept
    : m_family(family), m_type(type), m_protocol(protocol)
{}

Socket::~Socket() noexcept
{
    (void) Socket::close();
}

s64 Socket::getSendTimeout() const
{
    if (FdCtx::ptr ctx = FdManager::Instance().get(m_sock.load(std::memory_order_seq_cst)))
    {
        return ctx->getTimeout(SO_SNDTIMEO);
    }
    return -1;
}

s64 Socket::getRecvTimeout() const
{
    if (FdCtx::ptr ctx = FdManager::Instance().get(m_sock.load(std::memory_order_seq_cst)))
    {
        return ctx->getTimeout(SO_RCVTIMEO);
    }
    return -1;
}

void Socket::setSendTimeout(const s64 milliseconds)
{
    timeval tv{
        .tv_sec  = static_cast<decltype(timeval::tv_sec)>(milliseconds / 1000),
        .tv_usec = static_cast<decltype(timeval::tv_usec)>(milliseconds % 1000 * 1000)
    };
    (void) setOption(SOL_SOCKET, SO_SNDTIMEO, &tv);
}

void Socket::setRecvTimeout(const s64 milliseconds)
{
    timeval tv{
        .tv_sec  = static_cast<decltype(timeval::tv_sec)>(milliseconds / 1000),
        .tv_usec = static_cast<decltype(timeval::tv_usec)>(milliseconds % 1000 * 1000)
    };
    (void) setOption(SOL_SOCKET, SO_RCVTIMEO, &tv);
}

bool Socket::getOption(const int level, const int option, void* value, socklen_t* length) const
{
    return ::getsockopt(m_sock.load(std::memory_order_seq_cst), level, option, value, length) == 0;
}

bool Socket::setOption(const int level, const int option, const void* value, const socklen_t length) const
{
    if (::setsockopt(m_sock.load(std::memory_order_seq_cst), level, option, value, length) != 0)
    {
        LOG_ERROR << "Socket::setOption sock = " << m_sock << " level = " << level
                  << " option = " << option << " errno = " << errno << " errstr = " << strerror(errno);
        return false;
    }
    return true;
}

Socket::ptr Socket::accept() {}
bool Socket::bind(const Address::ptr& address) {}
bool Socket::close() noexcept {}
bool Socket::shutdown(int direction) {}
Address::ptr Socket::getLocalAddress() {}
Address::ptr Socket::getRemoteAddress() {}
int Socket::getError() const {}
std::ostream& Socket::dump(std::ostream& os) const {}
std::string Socket::toString() const {}
bool Socket::cancelRead() {}
bool Socket::cancelWrite() {}
bool Socket::cancelAccept() {}
bool Socket::cancelAll() {}
auto Socket::connectImpl(const Address::ptr& address, u64 timeout_ms) -> bool {}
auto Socket::reconnectImpl(u64 timeout_ms) -> bool {}
auto Socket::listenImpl(int backlog) -> bool {}
auto Socket::sendImpl(const void* buffer, size_t length, int flags) -> ssize_t {}
auto Socket::sendImpl(const iovec* buffers, size_t length, int flags) -> ssize_t {}
auto Socket::recvImpl(void* buffer, size_t length, int flags) -> ssize_t {}
auto Socket::recvImpl(iovec* buffers, size_t length, int flags) -> ssize_t {}
auto Socket::sendToImpl(const void* buffer, size_t length, const Address::ptr& to, int flags) -> ssize_t {}
auto Socket::sendToImpl(const iovec* buffers, size_t count, const Address::ptr& to, int flags) -> ssize_t {}
auto Socket::recvFromImpl(void* buffer, size_t length, Address::ptr from, int flags) -> ssize_t {}
auto Socket::recvFromImpl(iovec* buffers, size_t count, Address::ptr from, int flags) -> ssize_t {}
auto Socket::recvFromAnyImpl(void* buffer, size_t length, Address::ptr&, int flags) -> ssize_t {}
auto Socket::recvFromImpl(mmsghdr* buffers, unsigned batch_size, int flags, timespec* timeout) -> ssize_t {}
bool Socket::acceptInto(Socket& target) {}

bool Socket::init(const int fd)
{
    FdCtx::ptr ctx = FdManager::Instance().get(fd);
    if (ctx && ctx->isSocket() && ctx->isClose())
    {
        m_sock.store(fd, std::memory_order_relaxed);
        m_connect.store(true, std::memory_order_seq_cst);
        initSock();
        (void) getLocalAddress();
        (void) getRemoteAddress();
        return true;
    }
    return false;
}

bool Socket::newSock()
{
    if (isVaild())
    {
        return true;
    }
    m_sock = ::socket(m_family, m_type | SOCK_CLOEXEC, m_protocol);
    if (!isVaild())
    {
        LOG_ERROR << "Socket::newSock() error, errno = " << errno << " errstr = " << strerror(errno);
        return false;
    }
    initSock();
    return true;
}

void Socket::initSock()
{
    int one = 1;
    (void) setOption(SOL_SOCKET, SO_REUSEADDR, &one);
    if (m_type == TCP && m_family != UNIX)
    {
        (void) setOption(IPPROTO_TCP, TCP_NODELAY, &one); /* TCP_NODELAY 关闭 Nagle 算法，始数据立刻发送 */
    }
}

bool Socket::validAddress(const Address::ptr& address) const noexcept
{
    if (!address || address->getFamily() != m_family)
    {
        LOG_ERROR << "invalid address family, expected = " << m_family << ", actual = " << (address ? address->getFamily() : -1);
        errno = EAFNOSUPPORT;
        return false;
    }
    return true;
}


SSLSocket::ptr SSLSocket::CreateTCP(const Address::ptr& address) {}
SSLSocket::ptr SSLSocket::CreateTCPSocket_v4() {}
SSLSocket::ptr SSLSocket::CreateTCPSocket_v6() {}
SSLSocket::SSLSocket(int family, int type, int protocol) noexcept {}

SSLSocket::~SSLSocket() noexcept
{
    (void) SSLSocket::close();
}

Socket::ptr SSLSocket::accept()
{
    return Socket::accept();
}

SSLSocket::ptr SSLSocket::acceptTransport() {}
bool SSLSocket::acceptHandshake() {}

bool SSLSocket::close() noexcept
{
    return Socket::close();
}

bool SSLSocket::loadCertificates(const std::string& certificate, const std::string& key) {}
void SSLSocket::setPeerVerification(bool enable, std::string ca_file, std::string server_name) {}

std::ostream& SSLSocket::dump(std::ostream& os) const
{
    return Socket::dump(os);
}

auto SSLSocket::connectImpl(const Address::ptr& address, u64 timeout_ms) -> bool {}
auto SSLSocket::sendImpl(const void* buffer, size_t length, int flags) -> ssize_t {}
auto SSLSocket::sendImpl(const iovec* buffers, size_t length, int flags) -> ssize_t {}
auto SSLSocket::recvImpl(void* buffer, size_t length, int flags) -> ssize_t {}
auto SSLSocket::recvImpl(iovec* buffers, size_t length, int flags) -> ssize_t {}
auto SSLSocket::sendToImpl(const void* buffer, size_t length, const Address::ptr& to, int flags) -> ssize_t {}
auto SSLSocket::sendToImpl(const iovec* buffers, size_t count, const Address::ptr& to, int flags) -> ssize_t {}
auto SSLSocket::recvFromImpl(void* buffer, size_t length, Address::ptr from, int flags) -> ssize_t {}
auto SSLSocket::recvFromImpl(iovec* buffers, size_t count, Address::ptr from, int flags) -> ssize_t {}
bool SSLSocket::tlsInit() {}
bool SSLSocket::setVerification() {}
bool SSLSocket::connectHandshake() {}
std::ostream operator<<(std::ostream& os, const Socket& socket) {}
} // namespace pans
