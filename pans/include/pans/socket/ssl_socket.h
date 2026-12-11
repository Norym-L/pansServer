#ifndef PANS_INCLUDE_PANS_SSL_SOCKET_H
#define PANS_INCLUDE_PANS_SSL_SOCKET_H

#include <openssl/types.h>
#include <openssl/ssl.h>

#include <pans/socket/socket.h>

namespace pans
{
class SSLSocket : public Socket
{
public:
    using ptr = std::shared_ptr<SSLSocket>;

    [[nodiscard]] static ptr CreateTCP(const Address::ptr& address);
    [[nodiscard]] static ptr CreateTCPSocket_v4();
    [[nodiscard]] static ptr CreateTCPSocket_v6();

    SSLSocket(int family, int type = TCP, int protocol = 0) noexcept;

    [[nodiscard]] Socket::ptr accept() override; /*拆分为两个过程：1.TCP三次握手，2.TSL握手；防止客户端恶意阻塞TSL握手*/
    [[nodiscard]] ptr acceptTransport();         /*获取一个完成三次握手的socket*/
    [[nodiscard]] bool acceptHandshake();        /*TSL握手*/
    [[nodiscard]] bool close() noexcept override;

    [[nodiscard]] bool loadCertificates(const std::string& certificate, const std::string& key); /*加载证书和私钥*/
    void setPeerVerification(bool enable, std::string ca_file = {}, std::string server_name = {});
    std::ostream& dump(std::ostream& os) const override;

private:
    auto connectImpl(const Address::ptr& address, u64 timeout_ms) -> bool override;
    auto sendImpl(const void* buffer, size_t length, int flags) -> ssize_t override;
    auto sendImpl(const iovec* buffers, size_t length, int flags) -> ssize_t override;
    auto recvImpl(void* buffer, size_t length, int flags) -> ssize_t override;
    auto recvImpl(iovec* buffers, size_t length, int flags) -> ssize_t override;
    auto sendToImpl(const void* buffer, size_t length, const Address::ptr& to, int flags) -> ssize_t override;
    auto sendToImpl(const iovec* buffers, size_t count, const Address::ptr& to, int flags) -> ssize_t override;
    auto recvFromImpl(void* buffer, size_t length, Address::ptr from, int flags) -> ssize_t override;
    auto recvFromImpl(iovec* buffers, size_t count, Address::ptr from, int flags) -> ssize_t override;

private:
    [[nodiscard]] bool tlsInit();         /*设置ssl加密通讯握手上下文*/
    [[nodiscard]] bool setVerification(); /*配置证书验证方式*/
    [[nodiscard]] bool connectHandshake();

private:
    struct ClientVerification
    {
        bool verifyPeer{true};  /*是否验证服务端证书*/
        std::string caFile{};   /*验证证书的授信ca文件，为空使用系统默认授信文件*/
        std::string serverName; /*用于证书验证的服务器名称*/
    };

    std::shared_ptr<SSL_CTX> m_ctx;
    std::unique_ptr<SSL, decltype(&SSL_free)> m_ssl{nullptr, SSL_free};
    std::unique_ptr<ClientVerification> m_clientVerification;
}; // class SSLSocket
}
#endif //PANS_INCLUDE_PANS_SSL_SOCKET_H
