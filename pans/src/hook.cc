#include <dlfcn.h>
#include <mutex>
#include <poll.h>

#include <pans/hook.h>
#include <pans/fiber.h>
#include <pans/iomanager.h>
#include <pans/config/config.h>
#include <pans/fd_manager.h>

#define HOOK_FUN(XX) \
    XX(sleep)        \
    XX(usleep)       \
    XX(nanosleep)    \
    XX(socket)       \
    XX(socketpair)   \
    XX(connect)      \
    XX(accept)       \
    XX(read)         \
    XX(readv)        \
    XX(recv)         \
    XX(recvfrom)     \
    XX(recvmsg)      \
    XX(recvmmsg)     \
    XX(write)        \
    XX(writev)       \
    XX(send)         \
    XX(sendto)       \
    XX(sendmsg)      \
    XX(close)        \
    XX(fcntl)        \
    XX(ioctl)        \
    XX(getsockopt)   \
    XX(setsockopt)

namespace pans
{
namespace
{
thread_local bool t_hook_enable{false};
std::atomic<u64> s_connect_timeout{5000};

/*保证函数在 socket 等模块初始化前被初始化
  初始化 hook.h 中定义的函数指针 */
__attribute__((constructor(101))) void hook_init() noexcept
{
#define XX(name)                                                                              \
    name##_f = reinterpret_cast<name##_fun>(dlsym(RTLD_NEXT, #name)); /*链接下一个 elf 模块*/ \
    if (name##_f == nullptr)                                                                  \
    {                                                                                         \
        std::abort();                                                                         \
    }

    static std::once_flag once;
    try
    {
        std::call_once(once, []()
        {
            HOOK_FUN(XX)
        });
    }
    catch (...)
    {
        std::abort();
    }
#undef XX
}

bool HookRuntimeAvailable() noexcept
{
    return IsHookEnable() && IOManager::GetThis() != nullptr && Fiber::GetThis() != nullptr;
}

FdCtx::ptr GetFdContext(const int fd, const bool auto_create = false) noexcept
{
    try
    {
        return FdManager::Instance().get(fd, auto_create);
    }
    catch (...)
    {
        return nullptr;
    }
}

} // namespace
} // namespace pans

extern "C"
{
unsigned int sleep(unsigned int)
{
    return 0;
}

int usleep(useconds_t)
{
    return 0;
}

int nanosleep(const struct timespec*, struct timespec*)
{
    return 0;
}

int socket(int, int, int)
{
    return 0;
}

int socketpair(int, int, int, int[2])
{
    return 0;
}

int connect(int, const struct sockaddr*, socklen_t)
{
    return 0;
}

int accept(int, struct sockaddr*, socklen_t*)
{
    return 0;
}

ssize_t read(int, void*, size_t)
{
    return 0;
}

ssize_t readv(int, const struct iovec*, int)
{
    return 0;
}

ssize_t recv(int, void*, size_t, int)
{
    return 0;
}

ssize_t recvfrom(int, void*, size_t, int, struct sockaddr*, socklen_t*)
{
    return 0;
}

ssize_t recvmsg(int, struct msghdr*, int)
{
    return 0;
}

int recvmmsg(int, struct mmsghdr*, unsigned int, int, struct timespec*)
{
    return 0;
}

ssize_t write(int, const void*, size_t)
{
    return 0;
}

ssize_t writev(int, const struct iovec*, int)
{
    return 0;
}

ssize_t send(int, const void*, size_t, int)
{
    return 0;
}

ssize_t sendto(int, const void*, size_t, int, const struct sockaddr*, socklen_t)
{
    return 0;
}

ssize_t sendmsg(int, const struct msghdr*, int)
{
    return 0;
}

int close(int)
{
    return 0;
}

int fcntl(int, int, ...)
{
    return 0;
}

int ioctl(int, unsigned long, ...)
{
    return 0;
}

int getsockopt(int, int, int, void*, socklen_t*)
{
    return 0;
}

int setsockopt(int, int, int, const void*, socklen_t)
{
    return 0;
}

int connect_with_timeout(int fd, const struct sockaddr* address, socklen_t address_length, u64 timeout_ms)
{
    return 0;
}

} // extern "C"
