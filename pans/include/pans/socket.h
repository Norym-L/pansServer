#ifndef PANS_INCLUDE_PANS_SOCKET_H
#define PANS_INCLUDE_PANS_SOCKET_H

#include <atomic>
#include <mutex>
#include <span>
#include <sys/uio.h>
#include <openssl/types.h>
#include <openssl/ssl.h>

#include <pans/address.h>
#include <pans/types.h>

namespace pans
{
class Socket : public std::enable_shared_from_this<Socket>
{
public:
    using ptr = std::shared_ptr<Socket>;
    using weak_ptr = std::weak_ptr<Socket>;

    Socket(const Socket& other) = delete;
    Socket(Socket&& other) noexcept = delete;
    Socket& operator=(const Socket& other) = delete;
    Socket& operator=(Socket&& other) noexcept = delete;

    enum Type { TCP = SOCK_STREAM, UDP = SOCK_DGRAM, };

    enum Family { IPv4 = AF_INET, IPv6 = AF_INET6, UNIX = AF_UNIX, };

    [[nodiscard]] static ptr CreateTCP(const Address::ptr& address);
    [[nodiscard]] static ptr CreateUDP(const Address::ptr& address);

    [[nodiscard]] static ptr CreateTCPSocket_v4();
    [[nodiscard]] static ptr CreateUDPSocket_v4();

    [[nodiscard]] static ptr CreateTCPSocket_v6();
    [[nodiscard]] static ptr CreateUDPSocket_v6();

    [[nodiscard]] static ptr CreateUnixTCPSocket();
    [[nodiscard]] static ptr CreateUnixUDPSocket();

    Socket(int family, int type, int protocol = 0) noexcept;
    virtual ~Socket() noexcept;

    [[nodiscard]] s64 getSendTimeout() const; /* 单位ms */
    [[nodiscard]] s64 getRecvTimeout() const; /* 单位ms */

    void setSendTimeout(s64 milliseconds);
    void setRecvTimeout(s64 milliseconds);
    void setSendTimeout(const std::chrono::milliseconds duration) { setSendTimeout(duration.count()); }
    void setRecvTimeout(const std::chrono::milliseconds duration) { setRecvTimeout(duration.count()); }

    [[nodiscard]] bool getOption(int level, int option, void* value, socklen_t* length) const;
    [[nodiscard]] bool setOption(int level, int option, const void* value, socklen_t length);

    template<typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] bool getOption(const int level, const int option, T& value) const
    {
        socklen_t length = sizeof(T);
        return getOption(level, option, &value, &length);
    }

    template<typename T>
        requires std::is_trivially_copyable_v<T>
    [[nodiscard]] bool setOption(const int level, const int option, const T& value)
    {
        return setOption(level, option, value, sizeof(value));
    }

    [[nodiscard]] virtual ptr accept();
    [[nodiscard]] virtual bool bind(const Address::ptr& address);
    [[nodiscard]] bool connect(const Address::ptr& address, const u64 timeout_ms = INVALID64) { return connectImpl(address, timeout_ms); };
    [[nodiscard]] bool reconnect(const u64 timeout_ms = INVALID64) { return reconnectImpl(timeout_ms); };
    [[nodiscard]] bool listen(const int backlog = SOMAXCONN) { return listenImpl(backlog); };
    [[nodiscard]] virtual bool close() noexcept;
    [[nodiscard]] bool shutdown(int direction = SHUT_RDWR);
    [[nodiscard]] ssize_t send(const void* buffer, const size_t length, const int flags = 0) { return sendImpl(buffer, length, flags); }
    [[nodiscard]] ssize_t send(const iovec* buffer, const size_t length, const int flags = 0) { return sendImpl(buffer, length, flags); }
    [[nodiscard]] ssize_t recv(void* buffer, const size_t length, const int flags = 0) { return recvImpl(buffer, length, flags); }
    [[nodiscard]] ssize_t recv(iovec* buffer, const size_t length, const int flags = 0) { return recvImpl(buffer, length, flags); }

    template<typename Char, size_t Extent>
        requires std::is_same_v<std::remove_const_t<Char>, char>
    [[nodiscard]] ssize_t send(std::span<Char, Extent> data, int flags = 0)
    {
        return send(data.data(), data.size(), flags);
    }

    template<size_t Extent>
    [[nodiscard]] ssize_t recv(std::span<char, Extent> data, int flags = 0)
    {
        return recv(data.data(), data.size(), flags);
    }

private:
    virtual bool connectImpl(const Address::ptr& address, u64 timeout_ms);
    virtual bool reconnectImpl(u64 timeout_ms);
    virtual bool listenImpl(int backlog);
    virtual ssize_t sendImpl(const void* buffer, size_t length, int flags);
    virtual ssize_t sendImpl(const iovec* buffer, size_t length, int flags);
    virtual ssize_t recvImpl(void* buffer, size_t length, int flags);
    virtual ssize_t recvImpl(iovec* buffer, size_t length, int flags);
}; // class Socket
}  // namespace pans

#endif //PANS_INCLUDE_PANS_SOCKET_H
