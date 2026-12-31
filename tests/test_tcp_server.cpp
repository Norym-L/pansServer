#include <string>
#include <sys/socket.h>

#include <pans/tcp_server.h>

namespace
{
class EchoServer final : public pans::TcpServer
{
public:
    using TcpServer::TcpServer;

protected:
    void handleClient(pans::Socket::ptr client) override
    {
        char buffer[4096];
        ssize_t received;
        while ((received = client->recv(buffer, sizeof(buffer))) > 0)
        {
            ssize_t sent = 0;
            while (sent < received)
            {
                const auto written = client->send(buffer + sent, received - sent, MSG_NOSIGNAL);
                if (written <= 0)
                {
                    return;
                }
                sent += written;
            }
        }
    }
};

} // namespace
int main()
{
    using namespace std::string_literals;

    pans::IOManager iom(16, false);
    const auto server = std::make_shared<EchoServer>(&iom, &iom, &iom);
    const auto address1 = std::make_shared<pans::IPv4Address>(INADDR_ANY, 8033);
    const auto address2 = std::make_shared<pans::UnixAddress>("\0pans_unix_addr"s);
    const auto address3 = pans::IPv6Address::Create("::1", 8033);
    std::vector<pans::Address::ptr> addrs;
    addrs.push_back(address1);
    addrs.push_back(address2);
    addrs.push_back(address3);
    std::vector<pans::Address::ptr> fails;
    while (!server->bind(addrs, fails, false))
    {
        (void)sleep(2);
    }
    (void)server->start();
    server->getStopFuture().wait();

    return EXIT_SUCCESS;
}
