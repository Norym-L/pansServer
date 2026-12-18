#include <openssl/err.h>
#include <charconv>
#include <string_view>

#include <pans/socket.h>
#include <pans/logger/log.h>
#include <pans/utils/string_utils.h>
#include "pans/iomanager.h"

namespace
{
pans::LoggerPtr g_logger = PANS_LOG_NAME("system");
}

void test_socket()
{
    auto addr = pans::Address::LookupAnyIPAddress("www.baidu.com");
    if (addr)
    {
        LOG_INFO << "get address: " << *addr;
    }
    else
    {
        LOG_ERROR << "get address failed";
        return;
    }

    addr->setPort(80);
    auto sock = pans::Socket::CreateTCP(addr);
    if (!sock->connect(addr))
    {
        LOG_ERROR << "connect " << *addr << " failed";
        return;
    }
    else
    {
        LOG_INFO << "connected to " << *addr << " successfully";
    }
    constexpr char buff[] = "GET / HTTP/1.0\r\n\r\n";
    int ret = sock->send(buff, sizeof(buff) - 1);
    if (ret <= 0)
    {
        LOG_ERROR << "send HTTP request failed. ret = " << ret;
        return;
    }
    LOG_INFO << "send HTTP request success, ret = " << ret;
    std::string buffer;
    buffer.resize(9172);
    ret = sock->recv(&buffer[0], buffer.size());
    if (ret <= 0)
    {
        LOG_ERROR << "recv failed. ret = " << ret;
        return;
    }
    buffer.resize(ret);
    LOG_INFO << buffer;
}

void test_ssl_socket()
{
    constexpr char host[] = "www.baidu.com";
    pans::IPAddress::ptr addr = pans::Address::LookupAnyIPAddress(host);
    if (!addr)
    {
        LOG_ERROR << "get HTTPS address failed: " << host;
        return;
    }
    addr->setPort(443);
    LOG_INFO << "get HTTPS address: " << *addr;
    pans::SSLSocket::ptr sock = pans::SSLSocket::CreateTCP(addr);
    if (!sock)
    {
        LOG_ERROR << "create SSL socket failed, errno = " << errno;
        return;
    }
    sock->setPeerVerification(true, {}, host);
    ERR_clear_error();
    if (!sock->connect(addr, 5000))
    {
        LOG_ERROR << "TLS Socket connect failed errno = " << errno << " errstr = " << strerror(errno) << " tls error " << ERR_peek_last_error();
        return;
    }
    LOG_INFO << "TLS handshake and certificate verification succeeded: " << host << " (" << *addr << ")";
    sock->setSendTimeout(5000);
    sock->setRecvTimeout(5000);
    constexpr char request[] = "GET / HTTP/1.1\r\n\r\n";
    size_t sent = 0;
    while (sent < sizeof(request) - 1)
    {
        ERR_clear_error();
        const ssize_t ret = sock->send(request + sent, sizeof(request) - 1 - sent);
        if (ret <= 0)
        {
            return;
        }
        sent += static_cast<size_t>(ret);
    }
    LOG_INFO << "send HTTPS request success, bytes = " << sent;
    char buffer[9172];
    std::string response;
    size_t body_offset = std::string::npos;
    size_t content_length = 0;
    bool has_content_length = false;
    while (true)
    {
        ERR_clear_error();
        const ssize_t ret = sock->recv(buffer, sizeof(buffer));
        if (ret < 0 || (ret == 0 && ERR_peek_last_error() != 0))
        {
            LOG_ERROR << "response incomplete, received bytes = " << response.size();
            return;
        }
        if (ret == 0)
        {
            break;
        }
        response.append(buffer, static_cast<size_t>(ret));
        LOG_INFO << "recv HTTPS response chunk success, ret = " << ret << " total bytes = " << response.size();
        if (body_offset == std::string::npos)
        {
            const size_t header_end = response.find("\r\n\r\n");
            if (header_end == std::string::npos)
            {
                continue;
            }
            body_offset = header_end + 4;
            std::string headers = response.substr(0, body_offset);
            for (char& c: headers)
            {
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            constexpr std::string_view length_field = "\r\ncontent-length:";
            const size_t length_pos = headers.find(length_field);
            if (length_pos != std::string::npos && headers.find("\r\ntransfer-encoding:") == std::string::npos)
            {
                const size_t value_start = length_pos + length_field.size();
                const size_t value_end = headers.find("\r\n", value_start);
                std::string_view value(headers.data() + value_start, value_end - value_start);
                value = pans::StringUtils::Trim(value, " \t");
                const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), content_length);
                if (error != std::errc{} || end != value.data() + value.size())
                {
                    LOG_ERROR << "invalid Content-Length";
                    return;
                }
                has_content_length = true;
            }
        }
        if (has_content_length && response.size() - body_offset >= content_length)
        {
            break;
        }
    }
    if (body_offset == std::string::npos || (has_content_length && response.size() - body_offset < content_length))
    {
        LOG_ERROR << "response incomplete, received bytes = " << response.size();
        return;
    }
    LOG_INFO << "recv complete HTTPS response success, total bytes = " << response.size() << " body bytes = " << response.size() - body_offset;
    LOG_INFO << response;
    if (!sock->close())
    {
        LOG_ERROR << "close SSL socket failed, errno = " << errno;
        return;
    }
    LOG_INFO << "SSL socket closed";
}

int main()
{
    // test_socket();
    test_ssl_socket();

    return EXIT_SUCCESS;
}
