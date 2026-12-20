#include <unistd.h>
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

void Socket::setSendTimeout(s64 milliseconds)
{
    if (milliseconds < 0)
    {
        milliseconds = 0;
    }
    timeval tv{
        .tv_sec = static_cast<decltype(timeval::tv_sec)>(milliseconds / 1000),
        .tv_usec = static_cast<decltype(timeval::tv_usec)>(milliseconds % 1000 * 1000)};
    (void) setOption(SOL_SOCKET, SO_SNDTIMEO, tv);
}

void Socket::setRecvTimeout(s64 milliseconds)
{
    if (milliseconds < 0)
    {
        milliseconds = 0;
    }
    timeval tv{
        .tv_sec = static_cast<decltype(timeval::tv_sec)>(milliseconds / 1000),
        .tv_usec = static_cast<decltype(timeval::tv_usec)>(milliseconds % 1000 * 1000)};
    (void) setOption(SOL_SOCKET, SO_RCVTIMEO, tv);
}

bool Socket::getOption(const int level, const int option, void* value, socklen_t* length) const
{
    return ::getsockopt(m_sock.load(std::memory_order_seq_cst), level, option, value, length) == 0;
}

bool Socket::setOption(const int level, const int option, const void* value, const socklen_t length) const
{
    if (0 != ::setsockopt(m_sock.load(std::memory_order_seq_cst), level, option, value, length))
    {
        LOG_ERROR << "Socket::setOption sock = " << m_sock << " level = " << level
                  << " option = " << option << " errno = " << errno << " errstr = " << strerror(errno);
        return false;
    }
    return true;
}

Socket::ptr Socket::accept()
{
    auto client = std::make_shared<Socket>(m_family, m_type, m_protocol);
    return acceptInto(*client) ? client : nullptr;
}

bool Socket::acceptInto(Socket& target) const
{
    if (target.isVaild())
    {
        errno = EBUSY;
        return false;
    }
    const int listening_fd = getSocket();
    const int fd = ::accept(listening_fd, nullptr, nullptr);
    if (fd < 0)
    {
        LOG_ERROR << "accept(" << listening_fd << ") error, errno = " << errno << " errstr = " << strerror(errno);
    }
    target.m_sock = fd;
    try
    {
        if (target.init(fd))
        {
            return true;
        }
    }
    catch (...)
    {
        (void) target.close();
        throw;
    }
    (void) target.close();
    return false;
}

bool Socket::bind(const Address::ptr& address)
{
    if (!validAddress(address) || !newSock())
    {
        return false;
    }
    if (0 != ::bind(m_sock.load(std::memory_order_acquire), address->getAddr(), address->getAddrLen()))
    {
        LOG_ERROR << "bind error, errno = " << errno << " errstr = " << strerror(errno);
        return false;
    }
    if (!getLocalAddress())
    {
        return false;
    }
    return true;
}

bool Socket::close() noexcept
{
    m_connect.store(false, std::memory_order_release);
    const int fd = m_sock.exchange(-1, std::memory_order_acq_rel);
    return fd < 0 || ::close(fd) == 0;
}

bool Socket::shutdown(const int direction) const
{
    return 0 == ::shutdown(m_sock.load(std::memory_order_acquire), direction);
}

Address::ptr Socket::getLocalAddress()
{
    if (!m_localAddress)
    {
        sockaddr_storage a{};
        socklen_t n = sizeof(a);
        if (0 != ::getsockname(m_sock, reinterpret_cast<sockaddr*>(&a), &n))
        {
            LOG_ERROR << "getsockname error sock = " << m_sock.load(std::memory_order_acquire)
                      << " errno = " << errno << " errstr = " << strerror(errno);
            return std::make_shared<UnknownAddress>(m_family);
        }
        m_localAddress = Address::Create(reinterpret_cast<sockaddr*>(&a), n);
    }
    return m_localAddress;
}

Address::ptr Socket::getRemoteAddress()
{
    if (!m_remoteAddress)
    {
        sockaddr_storage a{};
        socklen_t n = sizeof(a);
        if (0 != ::getpeername(m_sock.load(std::memory_order_acquire), reinterpret_cast<sockaddr*>(&a), &n))
        {
            LOG_ERROR << "getpeername error sock = " << m_sock.load(std::memory_order_acquire)
                      << " errno = " << errno << " errstr = " << strerror(errno);
            return std::make_shared<UnknownAddress>(m_family);
        }
        m_remoteAddress = Address::Create(reinterpret_cast<sockaddr*>(&a), n);
    }
    return m_remoteAddress;
}

int Socket::getError() const
{
    int error = 0;
    return getOption(SOL_SOCKET, SO_ERROR, error) ? error : errno;
}

std::ostream& Socket::dump(std::ostream& os) const
{
    os << "[socket fd = " << getSocket()
       << " family = " << m_family
       << " type = " << m_type
       << " connected = " << isConnected();
    if (m_localAddress)
    {
        os << " local = " << m_localAddress->toString();
    }
    if (m_remoteAddress)
    {
        os << " remote = " << m_remoteAddress->toString();
    }
    return os << "]";
}

std::string Socket::toString() const
{
    std::ostringstream s;
    dump(s);
    return s.str();
}

bool Socket::cancelRead() const
{
    auto ctx = FdManager::Instance().get(m_sock.load(std::memory_order_acquire));
    if (ctx)
    {
        ctx->cancelWait(true); /*取消读事件*/
    }
    return IOManager::CancelEventAcrossManagers(m_sock, IOManager::Event::READ);
}

bool Socket::cancelWrite() const
{
    auto ctx = FdManager::Instance().get(m_sock.load(std::memory_order_acquire));
    if (ctx)
    {
        ctx->cancelWait(false); /*取消写事件*/
    }
    return IOManager::CancelEventAcrossManagers(m_sock, IOManager::Event::WRITE);
}

bool Socket::cancelAccept() const
{
    return cancelRead();
}

bool Socket::cancelAll() const
{
    const int fd = getSocket();
    if (auto ctx = FdManager::Instance().get(fd))
    {
        ctx->cancelWait(true);
        ctx->cancelWait(false);
    }
    return IOManager::CancelFdAcrossManagers(fd);
}

auto Socket::connectImpl(const Address::ptr& address, const u64 timeout_ms) -> bool
{
    if (!validAddress(address) || !newSock())
    {
        return false;
    }
    if (timeout_ms == INVALID64)
    {
        if (0 != ::connect(m_sock, address->getAddr(), address->getAddrLen()))
        {
            LOG_ERROR << "sock = " << m_sock.load(std::memory_order_acquire) << " connect(" << *address
                      << ") timeout = -1 " << "error, errno = " << errno << " errstr = " << strerror(errno);
            return false;
        }
    }
    else
    {
        if (0 != ::connect_with_timeout(m_sock, address->getAddr(), address->getAddrLen(), timeout_ms))
        {
            LOG_ERROR << "sock = " << m_sock.load(std::memory_order_acquire) << " connect(" << *address
                      << ") timeout = " << timeout_ms << " error, errno = " << errno << " errstr = " << strerror(errno);
            return false;
        }
    }
    m_connect.store(true, std::memory_order_release);
    m_remoteAddress = address;
    (void) getRemoteAddress();
    (void) getLocalAddress();
    return true;
}

auto Socket::reconnectImpl(const u64 timeout_ms) -> bool
{
    if (!validAddress(m_remoteAddress))
    {
        LOG_ERROR << "reconnect failed";
        return false;
    }
    m_localAddress.reset();
    return connect(m_remoteAddress, timeout_ms);
}

auto Socket::listenImpl(const int backlog) -> bool
{
    if (!isVaild())
    {
        LOG_ERROR << "listen sock is unvalid";
        return false;
    }
    if (::listen(m_sock, backlog))
    {
        LOG_ERROR << "listen error, errno = " << errno << " errstr = " << strerror(errno);
        return false;
    }
    return true;
}

auto Socket::sendImpl(const void* buffer, const size_t length, const int flags) -> ssize_t
{
    if (isConnected())
    {
        return ::send(m_sock.load(std::memory_order_acquire), buffer, length, flags);
    }
    return -1;
}

auto Socket::sendImpl(const iovec* buffers, const size_t length, const int flags) -> ssize_t
{
    if (isConnected())
    {
        msghdr msg{};
        msg.msg_iov = (iovec*) buffers;
        msg.msg_iovlen = length;
        return ::sendmsg(m_sock, &msg, flags);
    }
    return -1;
}

auto Socket::recvImpl(void* buffer, const size_t length, const int flags) -> ssize_t
{
    if (isConnected())
    {
        return ::recv(m_sock, buffer, length, flags);
    }
    return -1;
}

auto Socket::recvImpl(iovec* buffers, const size_t length, const int flags) -> ssize_t
{
    if (isConnected())
    {
        msghdr msg{};
        msg.msg_iov = (iovec*) buffers;
        msg.msg_iovlen = length;
        return recvmsg(m_sock, &msg, flags);
    }
    return -1;
}

auto Socket::sendToImpl(const void* buffer, const size_t length, const Address::ptr& to, const int flags) -> ssize_t
{
    if (isConnected())
    {
        return ::sendto(m_sock, buffer, length, flags, to->getAddr(), to->getAddrLen());
    }
    return -1;
}

auto Socket::sendToImpl(const iovec* buffers, const size_t count, const Address::ptr& to, const int flags) -> ssize_t
{
    if (isConnected())
    {
        msghdr msg{};
        msg.msg_iov = (iovec*) buffers;
        msg.msg_iovlen = count;
        msg.msg_name = to->getAddr();
        msg.msg_namelen = to->getAddrLen();
        return ::sendmsg(m_sock, &msg, flags);
    }
    return -1;
}

auto Socket::recvFromImpl(void* buffer, const size_t length, const Address::ptr from, const int flags) -> ssize_t
{
    if (isConnected())
    {
        socklen_t len = from->getAddrLen();
        return ::recvfrom(m_sock, buffer, length, flags, from->getAddr(), &len);
    }
    return -1;
}

auto Socket::recvFromImpl(iovec* buffers, const size_t count, const Address::ptr from, const int flags) -> ssize_t
{
    if (isConnected())
    {
        msghdr msg{};
        msg.msg_iov = (iovec*) buffers;
        msg.msg_iovlen = count;
        msg.msg_name = from->getAddr();
        msg.msg_namelen = from->getAddrLen();
        return ::recvmsg(m_sock, &msg, flags);
    }
    return -1;
}

auto Socket::recvFromAnyImpl(void* buffer, const size_t length, Address::ptr& from, const int flags) -> ssize_t
{
    if (isConnected())
    {
        sockaddr_storage storage{};
        socklen_t len = sizeof(storage);
        auto ret = ::recvfrom(m_sock, buffer, length, flags, reinterpret_cast<sockaddr*>(&storage), &len);
        if (ret >= 0)
        {
            from = Address::Create(reinterpret_cast<sockaddr*>(&storage), len);
        }
        return ret;
    }
    return -1;
}

auto Socket::recvFromImpl(mmsghdr* buffers, const unsigned batch_size, const int flags, timespec* timeout) -> ssize_t
{
    if (isConnected())
    {
        return recvmmsg(m_sock, buffers, batch_size, flags, timeout);
    }
    return -1;
}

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

SSLSocket::SSLSocket(const int family, const int type, const int protocol) noexcept
    : Socket(family, type, protocol)
{}

SSLSocket::~SSLSocket() noexcept
{
    (void) SSLSocket::close();
}

SSLSocket::ptr SSLSocket::CreateTCP(const Address::ptr& address)
{
    if (!address)
    {
        errno = EINVAL;
        return nullptr;
    }
    return std::make_shared<SSLSocket>(address->getFamily());
}

SSLSocket::ptr SSLSocket::CreateTCPSocket_v4()
{
    return std::make_shared<SSLSocket>(IPv4);
}

SSLSocket::ptr SSLSocket::CreateTCPSocket_v6()
{
    return std::make_shared<SSLSocket>(IPv6);
}

Socket::ptr SSLSocket::accept()
{
    auto session = acceptTransport();
    if (!session)
    {
        return {};
    }
    if (!session->acceptHandshake())
    {
        (void) session->close();
        return {};
    }
    return session;
}

SSLSocket::ptr SSLSocket::acceptTransport()
{
    auto session = std::make_shared<SSLSocket>(m_family, m_type, m_protocol);
    session->m_ctx = m_ctx;
    return acceptInto(*session) ? session : nullptr;
}

bool SSLSocket::acceptHandshake()
{
    if (!isVaild())
    {
        errno = ENOTCONN;
        return false;
    }
    if (!m_ssl && !tlsInit())
    {
        return false;
    }
    ERR_clear_error();
    const int result = SSL_accept(m_ssl.get());
    if (result != 1)
    {
        const int ssl_error = SSL_get_error(m_ssl.get(), result);
        LOG_ERROR << "TLS acceptHandshake failed, SSL error = " << ssl_error << " OpenSSL error = " << ERR_get_error();
        return false;
    }
    return true;
}

bool SSLSocket::close() noexcept
{
    m_ssl.reset();
    return Socket::close();
}

bool SSLSocket::loadCertificates(const std::string& certificate, const std::string& key)
{
    auto context = std::shared_ptr<SSL_CTX>(SSL_CTX_new(TLS_server_method()), SSL_CTX_free);
    if (!context)
    {
        return false;
    }
    if (!SSL_CTX_set_min_proto_version(context.get(), TLS1_2_VERSION)) // 要求最低tls版本为1.2
    {
        LOG_ERROR << "Set SSL_CTX min version failed.";
        return false;
    }
    if (SSL_CTX_use_certificate_chain_file(context.get(), certificate.c_str()) != 1)
    {
        LOG_ERROR << "SSL_CTX_use_certificate_chain_file(" << certificate << ") error";
        return false;
    }
    if (SSL_CTX_use_PrivateKey_file(context.get(), key.c_str(), SSL_FILETYPE_PEM) != 1)
    {
        LOG_ERROR << "SSL_CTX_use_PrivateKey_file(" << key << ") error";
        return false;
    }
    if (SSL_CTX_check_private_key(context.get()) != 1)
    {
        LOG_ERROR << "SSL_CTX_check_private_key cert_file = " << certificate
                  << " key_file = " << key << " failed.";
        return false;
    }
    m_ctx = std::move(context);
    return true;
}

void SSLSocket::setPeerVerification(const bool enable, std::string ca_file, std::string server_name)
{
    auto config = std::make_unique<ClientVerification>();
    config->verifyPeer = enable;
    config->caFile = std::move(ca_file);
    config->serverName = std::move(server_name);
    m_clientVerification = std::move(config);
}

std::ostream& SSLSocket::dump(std::ostream& os) const
{
    Socket::dump(os);
    return os << " TLS= " << (m_ssl ? "active" : "inactive");
}

auto SSLSocket::connectImpl(const Address::ptr& address, const u64 timeout_ms) -> bool
{
    if (m_type != TCP)
    {
        errno = EPROTOTYPE;
        return false;
    }
    m_ctx = std::shared_ptr<SSL_CTX>(SSL_CTX_new(TLS_client_method()), SSL_CTX_free);
    if (!m_ctx)
    {
        errno = ENOMEM;
        return false;
    }
    if (!SSL_CTX_set_min_proto_version(m_ctx.get(), TLS1_2_VERSION))
    {
        errno = EPROTO;
        return false;
    }
    if (!Socket::connectImpl(address, timeout_ms))
    {
        return false;
    }
    if (!tlsInit() || !setVerification() || !connectHandshake())
    {
        (void) close();
        return false;
    }
    return true;
}

auto SSLSocket::sendImpl(const void* buffer, const size_t length, int) -> ssize_t
{
    if (!m_ssl)
    {
        return -1;
    }
    return SSL_write(m_ssl.get(), buffer, length);
}

auto SSLSocket::sendImpl(const iovec* buffers, const size_t length, int) -> ssize_t
{
    if (!m_ssl)
    {
        return -1;
    }
    int total = 0;
    for (size_t i = 0; i < length; ++i)
    {
        int tmp = SSL_write(m_ssl.get(), buffers[i].iov_base, buffers[i].iov_len);
        if (tmp <= 0)
        {
            return tmp;
        }
        total += tmp;
        if (tmp != static_cast<int>(buffers[i].iov_len))
        {
            break;
        }
    }
    return total;
}

auto SSLSocket::recvImpl(void* buffer, const size_t length, int) -> ssize_t
{
    if (!m_ssl)
    {
        return -1;
    }
    return SSL_read(m_ssl.get(), buffer, length);
}

auto SSLSocket::recvImpl(iovec* buffers, const size_t length, int) -> ssize_t
{
    if (!m_ssl)
    {
        return -1;
    }
    int total = 0;
    for (size_t i = 0; i < length; ++i)
    {
        int tmp = SSL_read(m_ssl.get(), buffers[i].iov_base, buffers[i].iov_len);
        if (tmp <= 0)
        {
            return tmp;
        }
        total += tmp;
        if (tmp != static_cast<int>(buffers[i].iov_len))
        {
            break;
        }
    }
    return total;
}

auto SSLSocket::sendToImpl(const void*, size_t, const Address::ptr&, int) -> ssize_t
{
    errno = EOPNOTSUPP;
    return -1;
}

auto SSLSocket::sendToImpl(const iovec*, size_t, const Address::ptr&, int) -> ssize_t
{
    errno = EOPNOTSUPP;
    return -1;
}

auto SSLSocket::recvFromImpl(void*, size_t, Address::ptr, int) -> ssize_t
{
    errno = EOPNOTSUPP;
    return -1;
}

auto SSLSocket::recvFromImpl(iovec*, size_t, Address::ptr, int) -> ssize_t
{
    errno = EOPNOTSUPP;
    return -1;
}

auto SSLSocket::recvFromAnyImpl(void*, size_t, Address::ptr&, int) -> ssize_t
{
    errno = EOPNOTSUPP;
    return -1;
}

auto SSLSocket::recvFromImpl(mmsghdr*, unsigned, int, timespec*) -> ssize_t
{
    errno = EOPNOTSUPP;
    return -1;
}

bool SSLSocket::tlsInit()
{
    if (!m_ctx)
    {
        errno = EINVAL;
        return false;
    }
    ERR_clear_error();
    m_ssl.reset(SSL_new(m_ctx.get()));
    if (!m_ssl || SSL_set_fd(m_ssl.get(), getSocket()) != 1)
    {
        errno = m_ssl ? EPROTO : ENOMEM;
        m_ssl.reset();
        LOG_ERROR << "tlsInit failed. errno = " << errno
                  << " errstr = " << strerror(errno)
                  << " OpenSSL error = " << ERR_get_error();
        return false;
    }
    SSL_set_mode(m_ssl.get(), SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    return true;
}

bool SSLSocket::setVerification()
{
    if (!m_clientVerification)
    {
        m_clientVerification = std::make_unique<ClientVerification>();
    }
    const auto& config = *m_clientVerification;
    SSL_set_verify(m_ssl.get(), config.verifyPeer ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, nullptr);
    if (config.verifyPeer)
    {
        const int loaded = config.caFile.empty()
                               ? SSL_CTX_set_default_verify_paths(m_ctx.get())
                               : SSL_CTX_load_verify_locations(m_ctx.get(), config.caFile.c_str(), nullptr);
        if (loaded != 1)
        {
            errno = EPROTO;
            return false;
        }
    }
    std::string name = config.serverName;
    if (name.empty())
    {
        if (auto ip = std::dynamic_pointer_cast<IPAddress>(m_remoteAddress))
        {
            name = ip->toString();
        }
    }
    if (name.empty())
    {
        if (config.verifyPeer)
        {
            errno = EINVAL;
            return false;
        }
        return true; // 不需要检查
    }
    unsigned char bytes[16];
    const bool numeric = inet_pton(AF_INET6, name.c_str(), bytes) == 1 || inet_pton(AF_INET, name.c_str(), bytes) == 1;
    if (!numeric && SSL_set_tlsext_host_name(m_ssl.get(), name.c_str()) != 1)
    {
        errno = EPROTO;
        return false;
    }
    if (config.verifyPeer)
    {
        const int configured = numeric
                                   ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(m_ssl.get()), name.c_str())
                                   : SSL_set1_host(m_ssl.get(), name.c_str());
        if (configured != 1)
        {
            errno = EPROTO;
            return false;
        }
    }
    return true;
}

bool SSLSocket::connectHandshake() const
{
    ERR_clear_error();
    const int result = SSL_connect(m_ssl.get());
    if (result != 1)
    {
        const int ssl_error = SSL_get_error(m_ssl.get(), result);
        LOG_ERROR << "TLS connectHandshake failed, SSL error = " << ssl_error << " OpenSSL error = " << ERR_get_error();
        return false;
    }
    return true;
}

std::ostream& operator<<(std::ostream& os, const Socket& socket)
{
    return socket.dump(os);
}
} // namespace pans
