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
    catch (const std::bad_alloc)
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
template<typename OriginFun, typename... Args>
static ssize_t DoIO(const int fd, OriginFun fun, const IOManager::Event event, const int timeout_so, Args&&... args) noexcept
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

        ssize_t n{0};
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
    catch (const std::bad_alloc)
    {
        errno = ENOMEM;
    }
    catch (...)
    {
        errno = EIO;
    }
    return -1;
}

} // namespace

} // namespace pans

extern "C"
{
#define XX(name) name##_fun name##_f = nullptr;
HOOK_FUN(XX)
#undef XX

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

ssize_t read(int fd, void* buf, size_t count)
{
    return pans::DoIO(fd, read_f, pans::IOManager::Event::READ, SO_RCVTIMEO, buf, count);
}

ssize_t readv(int fd, const struct iovec* iov, int iovcnt)
{
    return pans::DoIO(fd, readv_f, pans::IOManager::Event::READ, SO_RCVTIMEO, iov, iovcnt);
}

ssize_t recv(int sockfd, void* buf, size_t len, int flags)
{
    return pans::DoIO(sockfd, recv_f, pans::IOManager::Event::READ, SO_RCVTIMEO, buf, len, flags);
}

ssize_t recvfrom(int sockfd, void* buf, size_t len, int flags, struct sockaddr* src_addr, socklen_t* addrlen)
{
    return pans::DoIO(sockfd, recvfrom_f, pans::IOManager::Event::READ, SO_RCVTIMEO, buf, len, flags, src_addr, addrlen);
}

ssize_t recvmsg(int sockfd, struct msghdr* msg, int flags)
{
    return pans::DoIO(sockfd, recvmsg_f, pans::IOManager::Event::READ, SO_RCVTIMEO, msg, flags);
}

int recvmmsg(int sockfd, struct mmsghdr* msgvec, unsigned int vlen, int flags, struct timespec* timeout)
{
    return pans::DoIO(sockfd, recvmmsg_f, pans::IOManager::Event::READ, SO_RCVTIMEO, msgvec, vlen, flags, timeout);
}

ssize_t write(int fd, const void* buf, size_t count)
{
    return pans::DoIO(fd, write_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, buf, count);
}

ssize_t writev(int fd, const struct iovec* iov, int iovcnt)
{
    return pans::DoIO(fd, writev_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, iov, iovcnt);
}

ssize_t send(int s, const void* msg, size_t len, int flags)
{
    return pans::DoIO(s, send_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, msg, len, flags);
}

ssize_t sendto(int s, const void* msg, size_t len, int flags, const struct sockaddr* to, socklen_t tolen)
{
    return pans::DoIO(s, sendto_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, msg, len, flags, to, tolen);
}

ssize_t sendmsg(int s, const struct msghdr* msg, int flags)
{
    return pans::DoIO(s, sendmsg_f, pans::IOManager::Event::WRITE, SO_SNDTIMEO, msg, flags);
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
