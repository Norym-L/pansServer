#include <mutex>

#include <pans/share_stack.h>

namespace pans
{
struct ShareStack::Impl
{
    explicit Impl(const u64 share_stack_id, const Options options)
        : id(share_stack_id), options(options)
    {}

    u64 id;
    Options options;
    std::recursive_mutex activationMutex;
};
}
