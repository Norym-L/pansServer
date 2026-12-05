#include <sstream>
#include <netdb.h>
#include <ifaddrs.h>
#include <limits>

#include <pans/address.h>
#include <pans/logger/log.h>

namespace pans
{
namespace
{
LoggerPtr g_logger = PANS_LOG_NAME("system");

/// 转网络字节序
template<typename T>
T ByteswapOnLittleEndian(T value) noexcept
{
    if constexpr (sizeof(T) == sizeof(u16))
    {
        return static_cast<T>(htons(static_cast<u16>(value)));
    }
    else
    {
        return static_cast<T>(htonl(static_cast<u32>(value)));
    }
}

/// 生成掩码
template<typename T>
T CreateMask(u32 bits) noexcept
{
    constexpr auto width = sizeof(T) * 8;
    if (bits == 0)
    {
        return std::numeric_limits<T>::max();
    }
    if (bits >= width)
    {
        return 0;
    }
    return static_cast<T>(std::numeric_limits<T>::max() >> bits);
}

/// 计算 1 的个数
template<typename T>
u32 CountBits(T value) noexcept
{
    u32 result = 0;
    while (value)
    {
        value &= value - 1;
        ++result;
    }
    return result;
}

} // namespace

Address::ptr Address::LookupAny(const std::string& host, int family, int type, int protocol)
{
    std::vector<Address::ptr> result;
    if (Lookup(result, host, family, type, protocol))
    {
        return result.front();
    }
    return nullptr;
}

IPAddress::ptr Address::LookupAnyIPAddress(const std::string& host, int family, int type, int protocol)
{
    std::vector<Address::ptr> result;
    if (Lookup(result, host, family, type, protocol))
    {
        for (auto& i: result)
        {
            auto v = std::dynamic_pointer_cast<IPAddress>(i);
            if (v)
            {
                return v;
            }
        }
    }
    return nullptr;
}

bool Address::Lookup(std::vector<Address::ptr>& result, const std::string& host, int family, int type, int protocol)
{
    addrinfo *results{}, *next{};
    addrinfo hints{
        .ai_flags = 0,
        .ai_family = family,
        .ai_socktype = type,
        .ai_protocol = protocol,
        .ai_addrlen = 0,
        .ai_addr = NULL,
        .ai_canonname = NULL,
        .ai_next = NULL,
    };

    std::string node;
    const char* service = NULL;
    if (!host.empty() && host[0] == '[')
    {
        // [2001:db8::1]:8080 带端口ipv6格式 、[2001:db8::1] 无端口带方括号ipv6
        const char* endipv6 = (const char*) memchr(host.c_str() + 1, ']', host.size() - 1);
        if (endipv6)
        {
            if (*(endipv6 + 1) == ':')
            {
                service = endipv6 + 2;
            }
            node = host.substr(1, endipv6 - host.c_str() - 1);
        }
    }
    if (node.empty())
    {
        service = (const char*) memchr(host.c_str(), ':', host.size());
        if (service)
        {
            if (!memchr(service + 1, ':', host.c_str() + host.size() - service - 1))
            {
                // 非方括号且只有一个冒号：host:port（IPv4 / 域名 / 主机名）
                node = host.substr(0, service - host.c_str());
                ++service;
            }
            else
            {
                // 无端口ipv6
                service = NULL;
            }
        }
    }
    if (node.empty())
    {
        // 无端口：纯主机名 / IPv4 / 无方括号的裸 IPv6
        node = host;
    }
    int error = getaddrinfo(node.c_str(), service, &hints, &results);
    if (error)
    {
        LOG_ERROR << "Address::Lookup getaddrinfo(" << host << ", " << family << ", " << type << ", " << protocol
                  << "), error = " << error << " errstr = " << gai_strerror(error);
        return false;
    }

    const std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> guard(results, freeaddrinfo);
    next = results;
    while (next)
    {
        result.push_back(Create(next->ai_addr, (socklen_t) next->ai_addrlen));
        next = next->ai_next;
    }
    return !result.empty();
}

bool Address::GetInterfaceAddresses(std::multimap<std::string, std::pair<Address::ptr, u32>>& result, int family)
{
    ifaddrs *next = nullptr, *results = nullptr;
    if (getifaddrs(&results) != 0)
    {
        LOG_ERROR << "Address::GetInterfaceAddresses getifaddrs error, errno = " << errno << " errstr = " << strerror(errno);
        return false;
    }
    try
    {

        for (; next; next = next->ifa_next)
        {
            if (next->ifa_addr == nullptr || next->ifa_netmask == nullptr || next->ifa_name == nullptr)
            {
                continue;
            }
            Address::ptr addr;
            u32 perfix_len = INVALID32;
            if (family != AF_UNSPEC && family != next->ifa_addr->sa_family)
            {
                continue;
            }
            switch (next->ifa_addr->sa_family)
            {
            case AF_INET:
            {
                addr = Create(next->ifa_addr, sizeof(sockaddr_in));
                u32 netmusk = ((sockaddr_in*) next->ifa_netmask)->sin_addr.s_addr;
                perfix_len = CountBits(netmusk);
                break;
            }
            case AF_INET6:
            {
                addr = Create(next->ifa_addr, sizeof(sockaddr_in6));
                in6_addr& netmusk = ((sockaddr_in6*) next->ifa_netmask)->sin6_addr;
                perfix_len = 0;
                for (int i = 0; i < 16; ++i)
                {
                    perfix_len += CountBits(netmusk.s6_addr[i]);
                }
                break;
            }
            default:
            {
                break;
            }
            }
            if (addr)
            {
                result.insert(std::make_pair(next->ifa_name, std::make_pair(addr, perfix_len)));
            }
        }
    }
    catch (...)
    {
        LOG_ERROR << "Address::GetInterfaceAddresses exception";
        freeifaddrs(results);
        return false;
    }
    freeifaddrs(results);
    return result.empty();
}
bool Address::GetInterfaceAddresses(std::vector<std::pair<Address::ptr, u32>>& result, const std::string& interface, int family)
{
    if (interface.empty() || interface == "*")
    {
        if (family == AF_INET6)
        {
            result.push_back(std::make_pair(std::make_shared<IPv6Address>(), 0U));
        }
        else if (family == AF_INET || family == AF_UNSPEC)
        {
            result.push_back(std::make_pair(std::make_shared<IPv4Address>(), 0U));
        }
    }
    else
    {
        std::multimap<std::string, std::pair<Address::ptr, u32>> results;
        if (!GetInterfaceAddresses(results, family))
        {
            return false;
        }
        auto [it, end] = results.equal_range(interface);
        for (; it != end; ++it)
        {
            result.push_back(it->second);
        }
    }

    return !result.empty();
}

int Address::getFamily() const noexcept
{
    return getAddr()->sa_family;
}

std::string Address::toString() const
{
    std::stringstream ss;
    insert(ss);
    return ss.str();
}

} // namespace pans
