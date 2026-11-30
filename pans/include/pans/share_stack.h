#ifndef PANS_INCLUDE_PANS_SHARE_STACK_H
#define PANS_INCLUDE_PANS_SHARE_STACK_H

#include <memory>

#include <pans/types.h>

namespace pans
{
class Fiber;

/**
    协程共享栈
*/
class ShareStack
{
    friend class Fiber;

public:
    using ptr = std::shared_ptr<ShareStack>;

    static constexpr std::size_t DEFAULT_STACK_SIZE = 128U * 1024U; // 128k 协程栈
    struct Options
    {
        std::size_t stackSize = DEFAULT_STACK_SIZE;
        bool guardPage = true;
    };

    ShareStack(Options);
    ~ShareStack();

    ShareStack(const ShareStack&) = delete;
    ShareStack& operator=(const ShareStack&) = delete;

    // 加锁，在 fiber::resume() 中使用: Activation activation(*m_impl->shareStack)
    class Activation
    {
    public:
        explicit Activation(ShareStack& stack);
        ~Activation();
        Activation(const Activation&) = delete;
        Activation& operator=(const Activation&) = delete;

    private:
        ShareStack* m_stack;
    }; // class ShareStack::Activation

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool hasGuardPage() const noexcept;
    [[nodiscard]] void* top() const noexcept;
    [[nodiscard]] void* limit() const noexcept;
    [[nodiscard]] Fiber* owner() const noexcept;

    // 当前线程是不是正在这块运行栈上执行。
    [[nodiscard]] bool currentThreadIsRunning() const noexcept;
    // 调用者不在运行栈上。返回前 owner == fiber，且 fiber 的字节已经在运行栈上。
    void prepare(Fiber* fiber);
    // 调用者就是 owner，并且正跑在这块运行栈上。
    // 把运行栈交给 child，child 回到本协程之后才返回。
    void switchTo(Fiber* child);
    // 本协程是被同一块栈上的父协程切入的。
    // 把运行栈还给父协程；本协程再次被 resume 时才返回。
    void switchBack();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
}; // class ShareStack
} // namespace pans

#endif // PANS_INCLUDE_PANS_SHARE_STACK_H
