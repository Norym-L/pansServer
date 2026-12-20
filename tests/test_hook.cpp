#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>

#include <pans/fd_manager.h>
#include <pans/hook.h>
#include <pans/iomanager.h>
#include <pans/macros.h>

namespace
{
const pans::LoggerPtr g_logger = PANS_LOG_NAME("system");
}

void test_sleep() // 输出顺序：1->3->2->4
{
    LOG_INFO << "--------------------";
    pans::IOManager iom(1, true, "main");
    iom.addTask([]()
                {
                    pans::Fiber::ptr fiber_1 = pans::Fiber::GetThis();
                    LOG_INFO << "sleep 1 start fiber = " << fiber_1->getId();
                    sleep(2);
                    pans::Fiber::ptr fiber_2 = pans::Fiber::GetThis();
                    LOG_INFO << "sleep 2 start fiber = " << fiber_2->getId();
                });
    iom.addTask([]()
                {
                    pans::Fiber::ptr fiber_3 = pans::Fiber::GetThis();
                    LOG_INFO << "sleep 3 start fiber = " << fiber_3->getId();
                    sleep(3);
                    pans::Fiber::ptr fiber_4 = pans::Fiber::GetThis();
                    LOG_INFO << "sleep 4 start fiber = " << fiber_4->getId();
                });
    iom.stop();
}

void test_sock()
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_RETNONE(sock >= 0);
    bool is_sock_nonblock = fcntl_f(sock, F_GETFL) & O_NONBLOCK;
    if (is_sock_nonblock)
    {
        LOG_INFO << "current socket is nonblock";
    }
    auto ctx = pans::FdManager::Instance().get(sock);
    bool is_user_nonblock = ctx->getUserNonBlock();
    if (!is_user_nonblock)
    {
        LOG_INFO << "user intend is block";
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(80);
    inet_pton(AF_INET, "180.101.49.44", &addr.sin_addr.s_addr);
    LOG_INFO << "begin connect 180.101.49.44";

    int ret = connect(sock, (const sockaddr*) &addr, sizeof(addr));
    LOG_INFO << "connect ret = " << ret;
    if (ret != 0)
    {
        LOG_ERROR << " errno = " << errno;
        return;
    }

    const char data[] = "GET / HTTP/1.0\r\n\r\n";
    ret = send(sock, data, sizeof(data), 0);
    LOG_INFO << "send ret = " << ret;
    if (ret <= 0)
    {
        LOG_ERROR << " errno = " << errno;
        return;
    }

    std::string buff;
    buff.resize(9182);
    ret = recv(sock, &buff[0], buff.size(), 0);
    LOG_INFO << "recv ret = " << ret;
    if (ret <= 0)
    {
        LOG_ERROR << " errno = " << errno;
        return;
    }
    buff.resize(ret);
    LOG_INFO << buff;
}

int main()
{
    test_sleep();

    pans::IOManager iom(1, true, "main");
    iom.addTask(test_sock);
    iom.stop();

    return EXIT_SUCCESS;
}
