#include <dlfcn.h>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>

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
    return IsHookEnable() && IOManager::GetThis() != nullptr && Fiber::Current() != nullptr;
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

struct WaitState
{
    static constexpr int PENDING = 0;
    static constexpr int READY = 1;
    IOManager* iom{nullptr};
    Fiber::ptr fiber;
    std::atomic<int> outcome{PENDING};
    std::atomic<bool> armed{false};     // 注册完成标记
    std::atomic<bool> scheduled{false}; // 调度标记

    bool claim(const int value) noexcept
    {
        int expected = PENDING;
        return outcome.compare_exchange_strong(expected, value);
    }

    void schedule() noexcept
    {
        if (!armed.load() || scheduled.exchange(true, std::memory_order_acq_rel))
        {
            return;
        }
        try
        {
            if (fiber->getState() == Fiber::State::WAITING)
            {
                (void) fiber->wake();
            }
            iom->addTask(fiber);
        }
        catch (...)
        {}
    }

    /* 标记准备完成 */
    void arm() noexcept
    {
        armed.store(true);
        if (outcome.load() != PENDING)
        {
            schedule();
        }
    }
}; // struct WaitState

/*注册工具，使用 RAII 机制*/
class WaitRegistration final
{
public:
    WaitRegistration(IOManager& iom, const std::shared_ptr<WaitState>& tinfo)
        : m_iom(iom),
          m_id(iom.registerCancellationAction(
              [tinfo]()
                  {
                      if (tinfo->claim(ECANCELED))
                      {
                          tinfo->schedule();
                      }
                  }))
    {}

    ~WaitRegistration()
    {
        m_iom.unregisterCancellationAction(m_id);
    }

    explicit operator bool() const noexcept
    {
        return m_id != 0;
    }

private:
    IOManager& m_iom;
    u64 m_id;
}; // class WaitRegistration

/*注册一个事件协程定时返回*/
int WaitForEvent(const int fd, const IOManager::Event event, const u64 timeout_ms, const FdCtx::ptr& ctx, const u64 epoch = 0, const std::atomic<bool>* stop_flag = nullptr) noexcept
{
    try
    {
        IOManager* iom = IOManager::GetThis();
        Fiber::ptr fiber = Fiber::GetThis();
        if (!iom || !fiber || fiber->getState() != Fiber::State::EXEC)
        {
            errno = ENOTSUP;
            return -1;
        }

        auto tinfo = std::make_shared<WaitState>();
        tinfo->iom = iom;
        tinfo->fiber = std::move(fiber);
        WaitRegistration registration(*iom, tinfo);
        if (!registration) // 注册失败
        {
            errno = ECANCELED;
            return -1;
        }
        int ret = iom->addEvent(fd, event, [tinfo]()
                                    {
                                        if (tinfo->claim(tinfo->iom->isShuttingDown() ? ECANCELED : WaitState::READY))
                                        {
                                            tinfo->schedule();
                                        }
                                    });
        if (ret != 0)
        {
            if (errno == 0)
            {
                errno = EIO;
            }
            return -1;
        }
        Timer::ptr timer;
        if (timeout_ms != INVALID64)
        {
            try
            {
                timer = iom->addTimer(timeout_ms, [tinfo, fd, event]()
                                          {
                                              if (!tinfo->claim(ETIMEDOUT))
                                              {
                                                  return;
                                              }
                                              (void) tinfo->iom->cancelEvent(fd, event);
                                              tinfo->schedule();
                                          });
            }
            catch (...)
            {
                (void) iom->delEvent(fd, event);
                if (iom->isShuttingDown())
                {
                    errno = ECANCELED;
                    return -1;
                }
                throw;
            }
        }
        /* epoch 表示用户取消意图，其他线程可能会发生无效取消，这里添加成功后要判断是否需要取消 */
        if (((ctx && ctx->getCancelEpoch(event == IOManager::Event::READ) != epoch)
             || (stop_flag != nullptr && stop_flag->load(std::memory_order_acquire)))
            && tinfo->claim(ECANCELED))
        {
            (void) iom->cancelEvent(fd, event);
        }
        tinfo->arm();
        Fiber::YieldToHold(Fiber::WaitReason::IO);
        if (timer)
        {
            timer->cancel();
        }
        int retcode = tinfo->outcome.load(std::memory_order_acquire);
        if (retcode == WaitState::READY)
        {
            return 0;
        }
        errno = retcode == WaitState::PENDING ? ECANCELED : retcode;
    }
    catch (const std::bad_alloc&)
    {
        errno = ENOMEM;
    }
    catch (...)
    {
        errno = EIO;
    }
    return -1;
}

/**
    @brief IO协程操作 */
template<typename T, typename OriginFun, typename... Args>
    requires std::is_same_v<T, int> || std::is_same_v<T, ssize_t>
T DoIO(const int fd, OriginFun fun, const IOManager::Event event, const int timeout_so, Args&&... args) noexcept
{
    if (!HookRuntimeAvailable())
    {
        return fun(fd, std::forward<Args>(args)...);
    }

    try
    {
        FdCtx::ptr ctx = FdManager::Instance().get(fd, true);
        /* 用户设置非阻塞模式，立刻返回不需要 hook ，用户通过异步回调方式处理 */
        if (!ctx || !ctx->isSocket() || ctx->getUserNonBlock())
        {
            return fun(fd, std::forward<Args>(args)...);
        }
        auto* iom = IOManager::GetThis();
        const u64 timeout_ms = ctx->getTimeout(timeout_so);
        const bool reading = event == IOManager::Event::READ;
        const u64 epock = ctx->getCancelEpoch(reading);
    retry:
        if (iom->isShuttingDown())
        {
            errno = ECANCELED;
            return -1;
        }
        if (ctx->isClose())
        {
            errno = EBADF;
            return -1;
        }
        if (ctx->getCancelEpoch(reading) != epock)
        {
            errno = ECANCELED;
            return -1;
        }

        T n{0};
        do
        {
            n = fun(fd, std::forward<Args>(args)...);
        }
        while (n == -1 && errno == EINTR);

        if (n == -1 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            if (WaitForEvent(fd, event, timeout_ms, ctx, epock) != 0)
            {
                return -1;
            }
            goto retry;
        }
        return n;
    }
    catch (const std::bad_alloc&)
    {
        errno = ENOMEM;
    }
    catch (...)
    {
        errno = EIO;
    }
    return -1;
}

enum class SleepResult : s8
{
    READY    = 0,
    CANCELED = 1,
    FAILED   = 2,
};

SleepResult WaitForTimer(const Timer::Duration duration) noexcept
{
    try
    {
        IOManager* iom = IOManager::GetThis();
        Fiber::ptr fiber = Fiber::GetThis();
        if (!iom || !fiber || fiber->getState() != Fiber::State::EXEC)
        {
            return SleepResult::FAILED;
        }

        auto tinfo = std::make_shared<WaitState>();
        tinfo->iom = iom;
        tinfo->fiber = std::move(fiber);
        WaitRegistration registration(*iom, tinfo);
        if (!registration)
        {
            errno = ECANCELED;
            return SleepResult::CANCELED;
        }
        Timer::ptr timer = iom->addTimer(duration, [tinfo]()
                                             {
                                                 if (tinfo->claim(tinfo->iom->isShuttingDown() ? ECANCELED : WaitState::READY))
                                                 {
                                                     tinfo->schedule();
                                                 }
                                             });
        tinfo->arm();
        Fiber::YieldToHold(Fiber::WaitReason::Timer);
        (void) timer->cancel();
        int ret = tinfo->outcome.load(std::memory_order_acquire);
        if (ret == WaitState::READY)
        {
            return SleepResult::READY;
        }
        errno = ret == WaitState::PENDING ? ECANCELED : ret;
    }
    catch (...)
    {
        errno = IOManager::GetThis()->isShuttingDown() ? ECANCELED : EIO;
    }
    return SleepResult::CANCELED;
}
} // namespace

bool IsHookEnable() noexcept
{
    return t_hook_enable;
}

void SetHookEnable(const bool enabled) noexcept
{
    t_hook_enable = enabled;
}
} // namespace pans

extern "C"
{
#define XX(name) name##_fun name##_f = nullptr;
HOOK_FUN(XX)
#undef XX

unsigned int sleep(const unsigned int seconds)
{
    /*返回剩余的时间（单位秒）*/
    if (!pans::HookRuntimeAvailable())
    {
        return sleep_f(seconds);
    }
    const auto started = std::chrono::steady_clock::now();
    pans::SleepResult ret = pans::WaitForTimer(std::chrono::milliseconds(static_cast<u64>(seconds) * 1000U));
    if (ret == pans::SleepResult::READY)
    {
        return 0;
    }
    if (ret == pans::SleepResult::CANCELED)
    {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started).count();
        return static_cast<u64>(elapsed) >= seconds ? 0 : seconds - static_cast<unsigned int>(elapsed);
    }
    // (ret == pans::SleepResult::FAILED)
    {
        return sleep_f(seconds);
    }
}

int usleep(const useconds_t usec)
{
    if (!pans::HookRuntimeAvailable())
    {
        return usleep_f(usec);
    }
    const auto timeout = std::chrono::milliseconds((static_cast<u64>(usec) + 999U) / 1000U);
    pans::SleepResult ret = pans::WaitForTimer(timeout);
    if (ret == pans::SleepResult::READY)
    {
        return 0;
    }
    if (ret == pans::SleepResult::CANCELED)
    {
        return -1;
    }
    // (ret == pans::SleepResult::FAILED)
    {
        return usleep_f(usec);
    }
}

int nanosleep(const struct timespec* req, struct timespec* rem)
{
    if (!pans::HookRuntimeAvailable() || req == nullptr || req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= 1000000000U)
    {
        return nanosleep_f(req, rem);
    }
    const u64 timeout_ms = static_cast<u64>(req->tv_sec) * 1000U + (static_cast<u64>(req->tv_nsec) + 999999U) / 1000000U;
    const auto started = std::chrono::steady_clock::now();
    pans::SleepResult ret = pans::WaitForTimer(std::chrono::milliseconds(timeout_ms));
    if (ret == pans::SleepResult::READY)
    {
        if (rem != nullptr)
        {
            rem->tv_sec = 0;
            rem->tv_nsec = 0;
        }
        return 0;
    }
    if (ret == pans::SleepResult::CANCELED)
    {
        if (rem != nullptr)
        {
            const auto elapsed = std::chrono::steady_clock::now() - started;
            const auto requested = std::chrono::seconds(req->tv_sec) + std::chrono::nanoseconds(req->tv_nsec);
            const auto left = requested > elapsed ? (requested - elapsed) : decltype(requested)::zero();
            rem->tv_sec = std::chrono::duration_cast<std::chrono::seconds>(left).count();
            rem->tv_nsec = std::chrono::duration_cast<std::chrono::nanoseconds>(left - std::chrono::seconds(rem->tv_sec)).count();
        }
        return -1;
    }
    // (ret == pans::SleepResult::FAILED)
    {
        return nanosleep_f(req, rem);
    }
}

int socket(const int domain, const int type, const int protocol) noexcept
{
    if (!pans::HookRuntimeAvailable())
    {
        return socket_f(domain, type, protocol);
    }
    int fd = socket_f(domain, type, protocol);
    if (fd == -1)
    {
        return fd;
    }
    pans::GetFdContext(fd, true);
    return fd;
}

int socketpair(const int domain, const int type, const int protocol, int sv[2]) noexcept
{
    if (!pans::HookRuntimeAvailable())
    {
        return socketpair_f(domain, type, protocol, sv);
    }
    int ret = socketpair_f(domain, type, protocol, sv);
    if (ret == 0)
    {
        pans::GetFdContext(sv[0], true);
        pans::GetFdContext(sv[1], true);
    }
    return ret;
}

int connect(const int sockfd, const struct sockaddr* addr, const socklen_t addrlen)
{
    static std::once_flag once;
    try
    {
        std::call_once(once, []()
                           {
                               auto config = pans::Config::Lookup<int>("tcp.connect.timeout", 5000, "TCP connect timeout(ms)");
                               if (!config)
                               {
                                   return;
                               }
                               int timeout = config->getValue();
                               pans::s_connect_timeout.store(timeout < 0 ? INVALID64 : static_cast<u64>(timeout), std::memory_order_release);
                               config->addListener([](const int&, const int& new_value)
                                   {
                                       pans::s_connect_timeout.store(new_value < 0 ? INVALID64 : static_cast<u64>(new_value), std::memory_order_release);
                                   });
                           });
    }
    catch (...)
    {}
    return connect_with_timeout(sockfd, addr, addrlen, pans::s_connect_timeout.load(std::memory_order_acquire));
}

int accept(const int s, sockaddr* addr, socklen_t* addrlen)
{
    int fd = pans::DoIO<int>(s, accept_f, pans::IOManager::Event::READ, SO_RCVTIMEO, addr, addrlen);
    if (fd > 0 && pans::HookRuntimeAvailable())
    {
        pans::GetFdContext(fd, true);
    }
    return fd;
}

ssize_t read(const int fd, void* buf, size_t count)
{
    return pans::DoIO<ssize_t>(fd, read_f, pans::IOManager::Event::READ, SO_RCVTIMEO, buf, count);
}

ssize_t readv(const int fd, const iovec* iov, int iovcnt)
{
    return pans::DoIO<ssize_t>(fd, readv_f, pans::IOManager::Event::READ, SO_RCVTIMEO, iov, iovcnt);
}

ssize_t recv(const int sockfd, void* buf, size_t len, int flags)
{
    return pans::DoIO<ssize_t>(sockfd, recv_f, pans::IOManager::Event::READ, SO_RCVTIMEO, buf, len, flags);
}

ssize_t recvfrom(const int sockfd, void* buf, size_t len, int flags, struct sockaddr* src_addr, socklen_t* addrlen)
{
    return pans::DoIO<ssize_t>(sockfd, recvfrom_f, pans::IOManager::Event::READ, SO_RCVTIMEO, buf, len, flags, src_addr, addrlen);
}

ssize_t recvmsg(const int sockfd, struct msghdr* msg, int flags)
{
    return pans::DoIO<ssize_t>(sockfd, recvmsg_f, pans::IOManager::Event::READ, SO_RCVTIMEO, msg, flags);
}

int recvmmsg(const int sockfd, struct mmsghdr* msgvec, unsigned int vlen, int flags, struct timespec* timeout)
{
    return pans::DoIO<int>(sockfd, recvmmsg_f, pans::IOManager::Event::READ, SO_RCVTIMEO, msgvec, vlen, flags, timeout);
}

ssize_t write(const int fd, const void* buf, size_t count)
{
    return pans::DoIO<ssize_t>(fd, write_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, buf, count);
}

ssize_t writev(const int fd, const struct iovec* iov, int iovcnt)
{
    return pans::DoIO<ssize_t>(fd, writev_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, iov, iovcnt);
}

ssize_t send(const int s, const void* msg, size_t len, int flags)
{
    return pans::DoIO<ssize_t>(s, send_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, msg, len, flags);
}

ssize_t sendto(const int s, const void* msg, size_t len, int flags, const struct sockaddr* to, socklen_t tolen)
{
    return pans::DoIO<ssize_t>(s, sendto_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, msg, len, flags, to, tolen);
}

ssize_t sendmsg(const int s, const msghdr* msg, int flags)
{
    return pans::DoIO<ssize_t>(s, sendmsg_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, msg, flags);
}

int close(const int fd)
{
    try
    {
        pans::FdCtx::ptr ctx = pans::FdManager::Instance().get(fd);
        if (ctx)
        {
            ctx->markClosed();
            pans::IOManager::CancelFdAcrossManagers(fd);
        }
        pans::FdManager::Instance().close(fd);
    }
    catch (...)
    {}
    return close_f(fd);
}

int fcntl(const int fd, const int cmd, ...)
{
    va_list va;
    va_start(va, cmd);
    switch (cmd)
    {
        case F_SETFL:
        {
            int arg = va_arg(va, int);
            va_end(va);
            pans::FdCtx::ptr ctx = pans::GetFdContext(fd, pans::HookRuntimeAvailable());
            if (!ctx || ctx->isClose() || !ctx->isSocket())
            {
                return fcntl_f(fd, cmd, arg);
            }
            const bool user_nonblock = (arg & O_NONBLOCK) != 0;
            arg |= O_NONBLOCK;
            int ret = fcntl_f(fd, arg);
            if (ret == 0)
            {
                ctx->setUserNonBlock(user_nonblock);
            }
            return ret;
        }
        case F_GETFL:
        {
            va_end(va);
            int arg = fcntl_f(fd, cmd);
            pans::FdCtx::ptr ctx = pans::GetFdContext(fd);
            if (arg < 0 || !ctx || ctx->isClose() || !ctx->isSocket())
            {
                return arg;
            }
            if (ctx->getUserNonBlock())
            {
                return arg | O_NONBLOCK;
            }
            return arg & ~O_NONBLOCK;
        }
        case F_DUPFD:
#ifdef F_DUPFD_CLOEXEC
        case F_DUPFD_CLOEXEC:
#endif
        case F_SETFD:
        case F_SETOWN:
        case F_SETSIG:
        case F_SETLEASE:
        case F_NOTIFY:
#ifdef F_SETPIPE_SZ
        case F_SETPIPE_SZ:
#endif
#ifdef F_ADD_SEALS
        case F_ADD_SEALS:
#endif
        {
            int arg = va_arg(va, int);
            va_end(va);
            return fcntl_f(fd, cmd, arg);
        }
        case F_GETFD:
        case F_GETOWN:
        case F_GETSIG:
        case F_GETLEASE:
#ifdef F_GETPIPE_SZ
        case F_GETPIPE_SZ:
#endif
#ifdef F_GET_SEALS
        case F_GET_SEALS:
#endif
        {
            va_end(va);
            return fcntl_f(fd, cmd);
        }
        case F_SETLK:
        case F_SETLKW:
        case F_GETLK:
#ifdef F_OFD_SETLK
        case F_OFD_SETLK:
        case F_OFD_SETLKW:
        case F_OFD_GETLK:
#endif
        {
            struct flock* arg = va_arg(va, struct flock*);
            va_end(va);
            return fcntl_f(fd, cmd, arg);
        }
#ifdef F_GETOWN_EX
        case F_GETOWN_EX:
        case F_SETOWN_EX:
        {
            struct f_owner_ex* arg = va_arg(va, struct f_owner_ex*);
            va_end(va);
            return fcntl_f(fd, cmd, arg);
        }
#endif
        default:
        {
            va_end(va);
            return fcntl_f(fd, cmd);
        }
    }
}

int ioctl(const int fd, const unsigned long request, ...)
{
    va_list va;
    va_start(va, request);
    void* arg = va_arg(va, void*);
    va_end(va);
    if (request == FIONBIO)
    {
        int* requested = static_cast<int*>(arg);
        auto ctx = pans::GetFdContext(fd, pans::HookRuntimeAvailable());
        if (requested != nullptr && ctx && !ctx->isClose() && ctx->isSocket())
        {
            constexpr int nonblock = 1;
            int ret = ioctl_f(fd, request, &nonblock);
            if (ret == 0)
            {
                ctx->setUserNonBlock(*requested != 0);
            }
            return ret;
        }
    }
    return ioctl_f(fd, request, arg);
}

int getsockopt(const int sockfd, const int level, const int optname, void* optvalue, socklen_t* optlen) noexcept
{
    return getsockopt_f(sockfd, level, optname, optvalue, optlen);
}

int setsockopt(const int sockfd, const int level, const int optname, const void* optval, const socklen_t optlen) noexcept
{
    int ret = setsockopt_f(sockfd, level, optname, optval, optlen);
    if (ret != 0
        || level != SOL_SOCKET
        || (optname != SO_RCVTIMEO && optname != SO_SNDTIMEO)
        || optval == nullptr
        || optlen < sizeof(timeval))
    {
        return ret;
    }
    auto ctx = pans::GetFdContext(sockfd, pans::HookRuntimeAvailable());
    if (ctx)
    {
        const auto* v = static_cast<const timeval*>(optval);
        const u64 seconds = static_cast<u64>(v->tv_sec);
        const u64 micros = static_cast<u64>(v->tv_usec);
        u64 timeout_ms = INVALID64;
        // 全 0 表示不设置超时
        if (seconds != 0 || micros != 0)
        {
            timeout_ms = seconds > (std::numeric_limits<u64>::max() - 999U) / 1000U
                ? std::numeric_limits<u64>::max() - 1U
                : seconds * 1000U + (micros + 999U) / 1000U;
        }
        ctx->setTimeout(optname, timeout_ms);
    }
    return ret;
}

int connect_with_timeout(const int fd, const sockaddr* address, const socklen_t address_length, const u64 timeout_ms)
{
    if (!pans::HookRuntimeAvailable())
    {
        return connect_f(fd, address, address_length);
    }

    try
    {
        auto ctx = pans::FdManager::Instance().get(fd, true);
        if (!ctx || ctx->isClose())
        {
            errno = EBADF;
            return -1;
        }
        if (!ctx->isSocket() || ctx->getUserNonBlock())
        {
            return connect_f(fd, address, address_length);
        }

        const auto epoch = ctx->getCancelEpoch(false);
        int n = connect_f(fd, address, address_length);
        if (n == 0)
        {
            return 0;
        }
        if (n != -1 || errno != EINPROGRESS)
        {
            return -1;
        }

        int ret = pans::WaitForEvent(fd, pans::IOManager::Event::WRITE, timeout_ms, ctx, epoch);
        if (ret != 0)
        {
            return -1;
        }
        if (ctx->getCancelEpoch(false) != epoch)
        {
            errno = ECANCELED;
            return -1;
        }
        int error{0};
        socklen_t len = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len))
        {
            return -1;
        }
        if (error != 0)
        {
            errno = error;
            return -1;
        }
        return 0;
    }
    catch (const std::bad_alloc&)
    {
        errno = ENOMEM;
    }
    catch (...)
    {
        errno = EIO;
    }
    return -1;
}
} // extern "C"

#undef HOOK_FUN
