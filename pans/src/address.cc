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

Address::ptr Address::LookupAny(const std::string& host, const int family, const int type, const int protocol)
{
    std::vector<Address::ptr> result;
    if (Lookup(result, host, family, type, protocol))
    {
        return result.front();
    }
    return nullptr;
}

IPAddress::ptr Address::LookupAnyIPAddress(const std::string& host, const int family, const int type, const int protocol)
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

bool Address::Lookup(std::vector<Address::ptr>& result, const std::string& host, const int family, const int type, const int protocol)
{
    addrinfo* results{},* next{};
    addrinfo hints{
        .ai_flags     = 0,
        .ai_family    = family,
        .ai_socktype  = type,
        .ai_protocol  = protocol,
        .ai_addrlen   = 0,
        .ai_addr      = nullptr,
        .ai_canonname = nullptr,
        .ai_next      = nullptr,
    };

    std::string node;
    const char* service = nullptr;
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
                service = nullptr;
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

bool Address::GetInterfaceAddresses(std::multimap<std::string, std::pair<Address::ptr, u32> >& result, const int family)
{
    ifaddrs* next = nullptr,* results = nullptr;
    if (getifaddrs(&results) != 0)
    {
        LOG_ERROR << "Address::GetInterfaceAddresses getifaddrs error, errno = " << errno << " errstr = " << strerror(errno);
        return false;
    }
    try
    {
        for (next = results; next; next = next->ifa_next)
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
    return !result.empty();
}

bool Address::GetInterfaceAddresses(std::vector<std::pair<Address::ptr, u32> >& result, const std::string& interface, const int family)
{
    if (interface.empty() || interface == "*")
    {
        if (family == AF_INET6)
        {
            result.emplace_back(std::make_shared<IPv6Address>(), 0U);
        }
        else if (family == AF_INET || family == AF_UNSPEC)
        {
            result.emplace_back(std::make_shared<IPv4Address>(), 0U);
        }
    }
    else
    {
        std::multimap<std::string, std::pair<Address::ptr, u32> > results;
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

Address::ptr Address::Create(const sockaddr* addr, const socklen_t addrlen)
{
    if (addr == nullptr || addrlen < sizeof(sa_family_t))
    {
        return nullptr;
    }
    sa_family_t family{};
    ::memcpy(&family, addr, sizeof(sa_family_t));
    switch (family)
    {
        case AF_INET:
        {
            if (addrlen < sizeof(sockaddr_in))
            {
                return nullptr;
            }
            sockaddr_in native{};
            ::memcpy(&native, addr, sizeof(native));
            return std::make_shared<IPv4Address>(native);
        }
        case AF_INET6:
        {
            if (addrlen < sizeof(sockaddr_in6))
            {
                return nullptr;
            }
            sockaddr_in6 native{};
            ::memcpy(&native, addr, sizeof(native));
            return std::make_shared<IPv6Address>(native);
        }
        case AF_UNIX:
        {
            if (addrlen < offsetof(sockaddr_un, sun_path) || addrlen > sizeof(sockaddr_un))
            {
                return nullptr;
            }
            auto result = std::make_shared<UnixAddress>();
            ::memcpy(result->getAddr(), addr, addrlen);
            result->setAddrLen(addrlen);
            return result;
        }
        default:
        {
            if (addrlen < sizeof(sockaddr))
            {
                return nullptr;
            }
            sockaddr native{};
            ::memcpy(&native, addr, sizeof(native));
            return std::make_shared<UnknownAddress>(native);
        }
    }
}

bool Address::operator<(const Address& rhs) const noexcept
{
    socklen_t minlen = std::min<socklen_t>(getAddrLen(), rhs.getAddrLen());
    int result = memcmp(getAddr(), rhs.getAddr(), minlen);
    if (result == 0 && getAddrLen() < rhs.getAddrLen())
    {
        return true;
    }
    return result < 0;
}

bool Address::operator==(const Address& rhs) const noexcept
{
    return getAddrLen() == rhs.getAddrLen() && ::memcmp(getAddr(), rhs.getAddr(), getAddrLen()) != 0;
}

bool Address::operator!=(const Address& rhs) const noexcept
{
    return !(*this == rhs);
}

IPAddress::ptr IPAddress::Create(const char* address, const u16 port)
{
    if (address == nullptr)
    {
        return nullptr;
    }
    addrinfo hints{},* results{};
    hints.ai_flags = AI_NUMERICHOST;
    hints.ai_flags = AF_UNSPEC;
    int error = getaddrinfo(address, nullptr, &hints, &results);
    if (error)
    {
        LOG_ERROR << "IPAddress::Create(" << address << ":" << port << ") error = " << error;
        return nullptr;
    }

    try
    {
        auto result = std::dynamic_pointer_cast<IPAddress>(Address::Create(results->ai_addr, (socklen_t) results->ai_addrlen));
        if (result)
        {
            result->setPort(port);
        }
        ::freeaddrinfo(results);
        return result;
    }
    catch (...)
    {
        ::freeaddrinfo(results);
    }
    return nullptr;
}

IPv4Address::ptr IPv4Address::Create(const char* address, const u16 port)
{
    if (address == nullptr)
    {
        return nullptr;
    }
    auto ret = std::make_shared<IPv4Address>();
    ret->m_addr.sin_port = ByteswapOnLittleEndian(port);
    int result = inet_pton(AF_INET, address, &ret->m_addr.sin_addr);
    if (result <= 0)
    {
        LOG_ERROR << "IPv4Address::Create(" << address << ":" << port << ") ret = "
                  << result << " error = " << errno << " errstr = " << strerror(errno);
    }
    return ret;
}

IPv4Address::IPv4Address(const sockaddr_in& address) noexcept
{
    m_addr = address;
}

IPv4Address::IPv4Address(const u32 address, const u16 port) noexcept
{
    ::memset(&m_addr, 0, sizeof(m_addr));
    m_addr.sin_family = AF_INET;
    m_addr.sin_port = ByteswapOnLittleEndian(port);
    m_addr.sin_addr.s_addr = ByteswapOnLittleEndian(address);
}

const sockaddr* IPv4Address::getAddr() const noexcept
{
    return (sockaddr*) &m_addr;
}

sockaddr* IPv4Address::getAddr() noexcept
{
    return (sockaddr*) &m_addr;
}

socklen_t IPv4Address::getAddrLen() const noexcept
{
    return sizeof(m_addr);
}

std::ostream& IPv4Address::insert(std::ostream& os) const
{
    return os << toIPString() << ":" << getPort();
}

std::string IPv4Address::toIPString() const
{
    char text[INET_ADDRSTRLEN]{};
    if (inet_ntop(AF_INET, &m_addr.sin_addr, text, sizeof(text)) == nullptr)
    {
        throw std::runtime_error("IPv4 formatting failed");
    }
    return text;
}

IPAddress::ptr IPv4Address::broadcastAddress(const u32 perfix_len) const
{
    if (perfix_len > 32)
    {
        return nullptr;
    }
    sockaddr_in baddr(m_addr);
    baddr.sin_addr.s_addr |= ByteswapOnLittleEndian(CreateMask<u32>(perfix_len));
    return std::make_shared<IPv4Address>(baddr);
}

IPAddress::ptr IPv4Address::networkAddress(const u32 perfix_len) const
{
    if (perfix_len > 32)
    {
        return nullptr;
    }
    sockaddr_in baddr(m_addr);
    baddr.sin_addr.s_addr &= ByteswapOnLittleEndian(~CreateMask<u32>(perfix_len));
    return std::make_shared<IPv4Address>(baddr);
}

IPAddress::ptr IPv4Address::subnetMask(const u32 perfix_len) const
{
    if (perfix_len > 32)
    {
        return nullptr;
    }
    sockaddr_in subnet{};
    subnet.sin_family = AF_INET;
    subnet.sin_addr.s_addr = ~ByteswapOnLittleEndian(CreateMask<u32>(perfix_len));
    return std::make_shared<IPv4Address>(subnet);
}

u16 IPv4Address::getPort() const noexcept
{
    return ByteswapOnLittleEndian(m_addr.sin_port);
}

void IPv4Address::setPort(const u16 port) noexcept
{
    m_addr.sin_port = ByteswapOnLittleEndian(port);
}

IPv6Address::ptr IPv6Address::Create(const char* address, const u16 port)
{
    if (address == nullptr)
    {
        return nullptr;
    }
    auto ret = std::make_shared<IPv6Address>();
    ret->m_addr.sin6_port = ByteswapOnLittleEndian(port);
    int result = inet_pton(AF_INET6, address, &ret->m_addr.sin6_addr);
    if (result <= 0)
    {
        LOG_ERROR << "IPv6Address::Create(" << address << ":" << port << ") ret = "
                  << result << " error = " << errno << " errstr = " << strerror(errno);
        return nullptr;
    }
    return ret;
}

IPv6Address::IPv6Address() noexcept
{
    ::memset(&m_addr, 0, sizeof(m_addr));
    m_addr.sin6_family = AF_INET6;
}

IPv6Address::IPv6Address(const sockaddr_in6& address) noexcept
{
    m_addr = address;
}

IPv6Address::IPv6Address(const u8 address[16], const u16 port) noexcept
{
    ::memset(&m_addr, 0, sizeof(m_addr));
    m_addr.sin6_family = AF_INET6;
    m_addr.sin6_port = ByteswapOnLittleEndian(port);
    ::memcpy(&m_addr.sin6_addr.s6_addr, address, 16);
}

const sockaddr* IPv6Address::getAddr() const noexcept
{
    return (sockaddr*) &m_addr;
}

sockaddr* IPv6Address::getAddr() noexcept
{
    return (sockaddr*) &m_addr;
}

socklen_t IPv6Address::getAddrLen() const noexcept
{
    return sizeof(m_addr);
}

std::ostream& IPv6Address::insert(std::ostream& os) const
{
    return os << "[" << toIPString() << "]:" << getPort();
}

std::string IPv6Address::toIPString() const
{
    char text[INET6_ADDRSTRLEN]{};
    if (inet_ntop(AF_INET6, &m_addr.sin6_addr, text, sizeof(text)) == nullptr)
    {
        throw std::runtime_error("IPv6 formatting failed");
    }
    return text;
}

IPAddress::ptr IPv6Address::broadcastAddress(const u32 perfix_len) const
{
    if (perfix_len > 128)
    {
        return nullptr;
    }
    sockaddr_in6 result(m_addr);
    for (unsigned i = 0; i < 16; ++i)
    {
        const unsigned start = i * 8;
        const unsigned kept = perfix_len <= start ? 0 : std::min<unsigned>(8U, perfix_len - start);
        const auto mask = static_cast<u8>(kept == 0 ? 0 : 0xffU << (8 - kept));
        result.sin6_addr.s6_addr[i] |= ~mask;
    }
    return std::make_shared<IPv6Address>(result);
}

IPAddress::ptr IPv6Address::networkAddress(const u32 perfix_len) const
{
    if (perfix_len > 128)
    {
        return nullptr;
    }
    sockaddr_in6 result(m_addr);
    for (unsigned i = 0; i < 16; ++i)
    {
        const unsigned start = i * 8;
        const unsigned kept = perfix_len <= start ? 0 : std::min<unsigned>(8U, perfix_len - start);
        const auto mask = static_cast<u8>(kept == 0 ? 0 : 0xffU << (8 - kept));
        result.sin6_addr.s6_addr[i] &= mask;
    }
    return std::make_shared<IPv6Address>(result);
}

IPAddress::ptr IPv6Address::subnetMask(const u32 perfix_len) const
{
    if (perfix_len > 128)
    {
        return nullptr;
    }
    sockaddr_in6 results{};
    results.sin6_family = AF_INET6;
    for (unsigned i = 0; i < 16; ++i)
    {
        const unsigned start = i * 8;
        const unsigned kept = perfix_len <= start ? 0 : std::min<unsigned>(8U, perfix_len - start);
        const auto mask = static_cast<u8>(kept == 0U ? 0U : 0xffU << (8 - kept));
        results.sin6_addr.s6_addr[i] = mask;
    }
    return std::make_shared<IPv6Address>(results);
}

u16 IPv6Address::getPort() const noexcept
{
    return ByteswapOnLittleEndian(m_addr.sin6_port);
}

void IPv6Address::setPort(const u16 port) noexcept
{
    m_addr.sin6_port = ByteswapOnLittleEndian(port);
}


static constexpr size_t MAX_PATH_LEN = sizeof(((sockaddr_un*) nullptr)->sun_path) - 1;

UnixAddress::UnixAddress() noexcept
{
    ::memset(&m_addr, 0, sizeof(m_addr));
    m_addr.sun_family = AF_UNIX;
    m_length = offsetof(sockaddr_un, sun_path) + MAX_PATH_LEN;
}

UnixAddress::UnixAddress(const std::string& path)
{
    ::memset(&m_addr, 0, sizeof(m_addr));
    m_addr.sun_family = AF_UNIX;
    m_length = path.size() + 1;
    if (!path.empty() && path[0] == '\0') // '\0' 开头为抽象unix地址
    {
        --m_length;
    }
    if (m_length > sizeof(m_addr.sun_path))
    {
        throw std::logic_error("path too long");
    }
    ::memcpy(m_addr.sun_path, path.c_str(), m_length);
    m_length += offsetof(sockaddr_un, sun_path);
}

const sockaddr* UnixAddress::getAddr() const noexcept
{
    return (sockaddr*) &m_addr;
}

sockaddr* UnixAddress::getAddr() noexcept
{
    return (sockaddr*) &m_addr;
}

socklen_t UnixAddress::getAddrLen() const noexcept
{
    return m_length;
}

std::ostream& UnixAddress::insert(std::ostream& os) const
{
    return os << getPath();
}

void UnixAddress::setAddrLen(const u32 len)
{
    if (len < offsetof(sockaddr_un, sun_path) || len > sizeof(m_addr))
    {
        throw std::out_of_range("Unix address length");
    }
    m_length = len;
}

std::string UnixAddress::getPath() const
{
    const size_t count = m_length - offsetof(sockaddr_un, sun_path);
    if (count == 0)
    {
        return {};
    }
    if (m_addr.sun_path[0] == '\0')
    {
        return "\\0" + std::string(m_addr.sun_path + 1, count - 1);
    }
    const auto* end = static_cast<const char*>(memchr(m_addr.sun_path, 0, count));
    return {m_addr.sun_path, end == nullptr ? count : static_cast<size_t>(end - m_addr.sun_path)};
}

UnknownAddress::UnknownAddress(const int family) noexcept
{
    memset(&m_addr, 0, sizeof(m_addr));
    m_addr.sa_family = family;
}

UnknownAddress::UnknownAddress(const sockaddr& addr) noexcept
{
    m_addr = addr;
}

const sockaddr* UnknownAddress::getAddr() const noexcept
{
    return (sockaddr*) &m_addr;
}

sockaddr* UnknownAddress::getAddr() noexcept
{
    return (sockaddr*) &m_addr;
}

socklen_t UnknownAddress::getAddrLen() const noexcept
{
    return sizeof(m_addr);
}

std::ostream& UnknownAddress::insert(std::ostream& os) const
{
    return os << "[UnknowAddress family = " << m_addr.sa_family << "]";
}

std::ostream& operator<<(std::ostream& os, const Address& addr)
{
    return addr.insert(os);
}
} // namespace pans
