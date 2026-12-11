#ifndef PANS_INCLUDE_PANS_SOCKET_H
#define PANS_INCLUDE_PANS_SOCKET_H

#include <atomic>
#include <mutex>
#include <span>
#include <sys/uio.h>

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
    [[nodiscard]] ssize_t send(const iovec* buffers, const size_t count, const int flags = 0) { return sendImpl(buffers, count, flags); }
    [[nodiscard]] ssize_t recv(void* buffer, const size_t length, const int flags = 0) { return recvImpl(buffer, length, flags); }
    [[nodiscard]] ssize_t recv(iovec* buffers, const size_t count, const int flags = 0) { return recvImpl(buffers, count, flags); }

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

    [[nodiscard]] ssize_t sendTo(const void* buffer, const size_t length, const Address::ptr& to, const int flags = 0) { return sendToImpl(buffer, length, to, flags); };
    [[nodiscard]] ssize_t sendTo(const iovec* buffers, const size_t count, const Address::ptr& to, const int flags) { return sendToImpl(buffers, count, to, flags); };
    [[nodiscard]] ssize_t recvFrom(void* buffer, const size_t length, Address::ptr from, const int flags = 0) { return recvFromImpl(buffer, length, std::move(from), flags); };
    [[nodiscard]] ssize_t recvFrom(iovec* buffers, const size_t count, Address::ptr from, const int flags = 0) { return recvFromImpl(buffers, count, std::move(from), flags); };
    /*接受数据并获取来源地址*/
    [[nodiscard]] ssize_t recvFromAny(void* buffer, const size_t length, Address::ptr& from, const int flags = 0) { return recvFromAnyImpl(buffer, length, from, flags); }
    /*接收多个包*/
    [[nodiscard]] ssize_t recvFrom(mmsghdr* buffers, const unsigned batch_size, const int flags, timespec* timeout = nullptr) { return recvFromImpl(buffers, batch_size, flags, timeout); }


    [[nodiscard]] virtual Address::ptr getLocalAddress();
    [[nodiscard]] Address::ptr getRemoteAddress();

    [[nodiscard]] int getFamily() const noexcept { return m_family; }
    [[nodiscard]] int getType() const noexcept { return m_types; }
    [[nodiscard]] int getProtocol() const noexcept { return m_protocol; }
    [[nodiscard]] bool isConnected() const noexcept { return m_connect.load(std::memory_order_acquire); }
    [[nodiscard]] bool isVaild() const noexcept { return m_sock.load(std::memory_order_acquire) >= 0; }
    [[nodiscard]] int getSocket() const noexcept { return m_sock.load(std::memory_order_acquire); }
    [[nodiscard]] int getError() const;

    virtual std::ostream& dump(std::ostream& os) const;
    [[nodiscard]] virtual std::string toString() const;
    [[nodiscard]] bool cancelRead();
    [[nodiscard]] bool cancelWrite();
    [[nodiscard]] bool cancelAccept();
    [[nodiscard]] bool cancelAll();

private:
    virtual auto connectImpl(const Address::ptr& address, u64 timeout_ms) -> bool;
    virtual auto reconnectImpl(u64 timeout_ms) -> bool;
    virtual auto listenImpl(int backlog) -> bool;
    virtual auto sendImpl(const void* buffer, size_t length, int flags) -> ssize_t;
    virtual auto sendImpl(const iovec* buffers, size_t length, int flags) -> ssize_t;
    virtual auto recvImpl(void* buffer, size_t length, int flags) -> ssize_t;
    virtual auto recvImpl(iovec* buffers, size_t length, int flags) -> ssize_t;
    virtual auto sendToImpl(const void* buffer, size_t length, const Address::ptr& to, int flags) -> ssize_t;
    virtual auto sendToImpl(const iovec* buffers, size_t count, const Address::ptr& to, int flags) -> ssize_t;
    virtual auto recvFromImpl(void* buffer, size_t length, Address::ptr from, int flags) -> ssize_t;
    virtual auto recvFromImpl(iovec* buffers, size_t count, Address::ptr from, int flags) -> ssize_t;
    virtual auto recvFromAnyImpl(void* buffer, size_t length, Address::ptr&, int flags) -> ssize_t;
    virtual auto recvFromImpl(mmsghdr* buffers, unsigned batch_size, int flags, timespec* timeout) -> ssize_t;

protected:
    /**
     * 从内核 三次握手成功队列 上取下 socket，初始化 target 绑定到 socket
     * @param target 目标对象
     */
    [[nodiscard]] bool acceptInto(Socket& target);
    [[nodiscard]] virtual bool init(int fd); /*初始化管理生命周期*/
    [[nodiscard]] bool newSock();
    void initSock(); /*初始化属性*/
    [[nodiscard]] bool validAddress(const Address::ptr& address) const noexcept;

protected:
    std::atomic<int> m_sock{-1};
    int m_family;
    int m_types;
    int m_protocol;
    std::atomic<bool> m_connect{false};
    Address::ptr m_localAddress;
    Address::ptr m_remoteAddress;
}; // class Socket

std::ostream operator<<(std::ostream& os, const Socket& socket);
} // namespace pans

#endif //PANS_INCLUDE_PANS_SOCKET_H
