#ifndef PANS_INCLUDE_PANS_ADDRESS_H
#define PANS_INCLUDE_PANS_ADDRESS_H

#include <memory>
#include <string>
#include <sys/types.h>
#include <sys/un.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <iostream>
#include <vector>
#include <map>

#include <pans/types.h>

/*
        Address
        |--- UnixAddress
        |--- UnknownAddress
        |--- IPAddress
        |       |--- IPv4Address
        |       |--- IPv6Address
*/

namespace pans
{
class IPAddress;

class Address
{
public:
    using ptr = std::shared_ptr<Address>;

    [[nodiscard]] static Address::ptr Create(const sockaddr* addr, socklen_t addrlen);

    /**
     * @brief 解析host获取地址
     *
     * @param result 地址结果集
     * @param host host地址
     * @param family 通讯协议（AF_INET, AF_INET6）
     * @param type SOCK_STREAM 或 SOCK_DGRAM
     * @param protocol 具体协议（TCP、UDP ...）
     */
    [[nodiscard]] static bool Lookup(std::vector<Address::ptr>& result, const std::string& host, int family = AF_INET, int type = 0, int protocol = 0);

    /**
     * @brief 解析host返回任意一个可用地址
     *
     * @param host host地址
     * @param family 通讯协议（AF_INET, AF_INET6）
     * @param type SOCK_STREAM 或 SOCK_DGRAM
     * @param protocol 具体协议（TCP、UDP ...）
     * @return Address::ptr 地址共享指针
     */
    [[nodiscard]] static Address::ptr LookupAny(const std::string& host, int family = AF_INET, int type = 0, int protocol = 0);

    /**
     * @brief 解析host返回任意可用的ip地址
     *
     * @param host host地址
     * @param family 通讯协议（AF_INET, AF_INET6）
     * @param type SOCK_STREAM 或 SOCK_DGRAM
     * @param protocol 具体协议（TCP、UDP ...）
     * @return std::shared_ptr<IPAddress> ip地址共享指针
     */
    [[nodiscard]] static std::shared_ptr<IPAddress> LookupAnyIPAddress(const std::string& host, int family = AF_INET, int type = 0, int protocol = 0);

    /**
     * @brief 获取本机网卡地址和子网掩码
     *
     * @param result 结果集 <名称，<地址，子网掩码>>
     * @param family 通讯协议（AF_INET, AF_INET6）
     */
    [[nodiscard]] static bool GetInterfaceAddresses(std::multimap<std::string, std::pair<Address::ptr, u32> >& result, int family = AF_INET);

    /**
     * @brief 获取指定网卡的地址和子网掩码
     *
     * @param result 结果集 <<地址，子网掩码>,...>
     * @param interface 网卡名
     * @param family 通讯协议（AF_INET, AF_INET6）
     */
    [[nodiscard]] static bool GetInterfaceAddresses(std::vector<std::pair<Address::ptr, u32> >& result, const std::string& interface, int family = AF_INET);

    virtual ~Address() noexcept = default;

    [[nodiscard]] int getFamily() const noexcept;
    [[nodiscard]] virtual const sockaddr* getAddr() const noexcept = 0;
    [[nodiscard]] virtual sockaddr* getAddr() noexcept = 0;
    [[nodiscard]] virtual socklen_t getAddrLen() const noexcept = 0;

    virtual std::ostream& insert(std::ostream& os) const = 0;

    [[nodiscard]] std::string toString() const;

    [[nodiscard]] bool operator<(const Address& rhs) const noexcept;
    [[nodiscard]] bool operator==(const Address& rhs) const noexcept;
    [[nodiscard]] bool operator!=(const Address& rhs) const noexcept;
}; // class Address

class IPAddress : public Address
{
public:
    using ptr = std::shared_ptr<IPAddress>;

    /**
     * @brief 通过 ip 端口 创建
     *
     * @param address ip
     * @param port 端口
     * @return IPAddress::ptr ip地址共享指针
     */
    [[nodiscard]] static IPAddress::ptr Create(const char* address, u16 port = 0);

    /** @brief 返回ip地址，不含端口 */
    [[nodiscard]] virtual std::string toIPString() const = 0;

    /**
     * @brief 获取广播地址
     *
     * @param perfix_len
     * @return IPAddress::ptr
     */
    [[nodiscard]] virtual IPAddress::ptr broadcastAddress(u32 perfix_len) const = 0;

    /**
     * @brief 获取地址网段
     *
     * @param perfix_len
     * @return IPAddress::ptr
     */
    [[nodiscard]] virtual IPAddress::ptr networkAddress(u32 perfix_len) const = 0;

    /**
     * @brief 获取子网掩码
     *
     * @param perfix_len
     * @return IPAddress::ptr
     */
    [[nodiscard]] virtual IPAddress::ptr subnetMask(u32 perfix_len) const = 0;

    [[nodiscard]] virtual u16 getPort() const noexcept = 0;
    virtual void setPort(u16 v) noexcept = 0;
}; // class IPAddress

class IPv4Address : public IPAddress
{
public:
    using ptr = std::shared_ptr<IPv4Address>;

    /**
     * @brief 使用点分十进制创建ipv4地址
     * 192.168.0.1、8080
     * @param address ip地址
     * @param port 端口
     * @return IPv4Address::ptr ipv4地址
     */
    [[nodiscard]] static IPv4Address::ptr Create(const char* address, u16 port = 0);

    IPv4Address(const sockaddr_in& address) noexcept;
    IPv4Address(u32 address = INADDR_ANY, u16 port = 0) noexcept;

    [[nodiscard]] const sockaddr* getAddr() const noexcept override;
    [[nodiscard]] sockaddr* getAddr() noexcept override;
    [[nodiscard]] socklen_t getAddrLen() const noexcept override;

    std::ostream& insert(std::ostream& os) const override;
    [[nodiscard]] std::string toIPString() const override;

    [[nodiscard]] IPAddress::ptr broadcastAddress(u32 perfix_len) const override;
    [[nodiscard]] IPAddress::ptr networkAddress(u32 perfix_len) const override;
    [[nodiscard]] IPAddress::ptr subnetMask(u32 perfix_len) const override;
    [[nodiscard]] u16 getPort() const noexcept override;
    void setPort(u16 port) noexcept override;

private:
    sockaddr_in m_addr{};
}; // class IPv4Address

class IPv6Address : public IPAddress
{
public:
    using ptr = std::shared_ptr<IPv6Address>;

    [[nodiscard]] static IPv6Address::ptr Create(const char* address, u16 port = 0);

    IPv6Address() noexcept;
    IPv6Address(const sockaddr_in6& address) noexcept;
    IPv6Address(const u8 address[16], u16 port = 0) noexcept;

    [[nodiscard]] const sockaddr* getAddr() const noexcept override;
    [[nodiscard]] sockaddr* getAddr() noexcept override;
    [[nodiscard]] socklen_t getAddrLen() const noexcept override;

    std::ostream& insert(std::ostream& os) const override;
    [[nodiscard]] std::string toIPString() const override;

    [[nodiscard]] IPAddress::ptr broadcastAddress(u32 perfix_len) const override;
    [[nodiscard]] IPAddress::ptr networkAddress(u32 perfix_len) const override;
    [[nodiscard]] IPAddress::ptr subnetMask(u32 perfix_len) const override;
    [[nodiscard]] u16 getPort() const noexcept override;
    void setPort(u16 port) noexcept override;

private:
    sockaddr_in6 m_addr{};
}; // class IPv6Address

class UnixAddress : public Address
{
public:
    using ptr = std::shared_ptr<UnixAddress>;

    UnixAddress() noexcept;
    ///@param path 文件路径
    UnixAddress(const std::string& path);

    [[nodiscard]] const sockaddr* getAddr() const noexcept override;
    [[nodiscard]] sockaddr* getAddr() noexcept override;
    [[nodiscard]] socklen_t getAddrLen() const noexcept override;

    std::ostream& insert(std::ostream& os) const override;

    void setAddrLen(u32 len);
    [[nodiscard]] std::string getPath() const;

private:
    sockaddr_un m_addr{};
    socklen_t m_length{};
}; // class UnixAddress

class UnknownAddress : public Address
{
public:
    using ptr = std::shared_ptr<UnknownAddress>;

    UnknownAddress(int family) noexcept;
    UnknownAddress(const sockaddr& addr) noexcept;

    [[nodiscard]] const sockaddr* getAddr() const noexcept override;
    [[nodiscard]] sockaddr* getAddr() noexcept override;
    [[nodiscard]] socklen_t getAddrLen() const noexcept override;

    std::ostream& insert(std::ostream& os) const override;

private:
    sockaddr m_addr{};
}; // class UnknownAddress

std::ostream& operator<<(std::ostream& os, const Address& addr);
} // namespace pans

#endif // PANS_INCLUDE_PANS_ADDRESS_H
