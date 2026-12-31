#include <chrono>
#include <iostream>

#include <pans/logger/log.h>
#include <pans/socket.h>

namespace
{
pans::LoggerPtr g_logger = PANS_LOG_NAME("system");

int WriteFixedSize(pans::Socket::ptr& client, const void* buffer, size_t length)
{
    size_t offset = 0;
    int64_t left = length;
    while (left > 0)
    {
        int64_t len = client->send((char*)buffer + offset, left);
        if (len <= 0)
        {
            return len;
        }
        offset += len;
        left -= len;
    }
    return length;
}

int ReadFixedLength(pans::Socket::ptr& client, void* buffer, size_t length)
{
    size_t offset = 0;
    int64_t left = length;
    while (left > 0)
    {
        int64_t len = client->recv((char*)buffer + offset, left);
        if (len <= 0)
        {
            return len;
        }
        offset += len;
        left -= len;
    }
    return length;
}

bool EchoLine(pans::Socket::ptr& client, const std::string& line)
{
    std::string reply(line.size(), '\0');
    int len = WriteFixedSize(client, (const void*)line.data(), line.size());
    (void)ReadFixedLength(client, (void*)reply.data(), len);

    LOG_INFO
    << *client->getRemoteAddress() << "  " << reply;
    return true;
}
} // namespace;

void test1()
{
    using namespace std::string_literals;

    const auto address1 = pans::IPv4Address::Create("127.0.0.1", 8033);
    const auto address2 = std::make_shared<pans::UnixAddress>("\0pans_unix_addr"s);
    const auto address3 = pans::IPv6Address::Create("::1", 8033);
    std::vector<pans::Address::ptr> addrs;
    addrs.push_back(address1);
    addrs.push_back(address2);
    addrs.push_back(address3);
    std::vector<pans::Socket::ptr> socks;
    for (std::size_t i = 0; i < addrs.size(); ++i)
    {
        auto sock = pans::Socket::CreateTCP(addrs[i]);
        if (!sock)
        {
            LOG_ERROR
            << "Create TCP socket failed.";
        }
        if (!sock->connect(addrs[i], 5000))
        {
            LOG_ERROR
            << "Connect to Server failed. addr = " << *addrs[i];
        }
        LOG_INFO
        << "connected to " << *addrs[i];
        socks.push_back(std::move(sock));
    }

    std::string line;
    while (std::getline(std::cin, line))
    {
        for (auto& client : socks)
        {
            if (!EchoLine(client, line))
            {
                return;
            }
        }
    }
}

void test2()
{
    using namespace std::string_literals;

    const auto start = std::chrono::steady_clock::now();

    const auto addr = std::make_shared<pans::UnixAddress>("\0pans_unix_addr"s);
    auto sock = pans::Socket::CreateTCP(addr);
    if (!sock)
    {
        LOG_ERROR
        << "Create TCP socket failed.";
    }
    if (!sock->connect(addr, 5000))
    {
        LOG_ERROR
        << "Connect to Server failed. addr = " << *addr;
    }
    const std::string data = "Hello, World!";
    std::string reply(data.size(), '\0');
    constexpr int rounds = 100'0000;
    for (int i = 0; i < rounds; ++i)
    {
        if (WriteFixedSize(sock, data.data(), data.size()) <= 0
            || ReadFixedLength(sock, reply.data(), reply.size()) <= 0)
        {
            LOG_ERROR
            << "test2 failed after " << i << " completed round trips";
            return;
        }
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
}

int main()
{
    // test1();
    test2();
    return EXIT_SUCCESS;
}
