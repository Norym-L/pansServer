#ifndef PANS_INCLUDE_PANS_UDP_SERVER_H
#define PANS_INCLUDE_PANS_UDP_SERVER_H

#include <future>
#include <vector>

#include <pans/config/config.h>
#include <pans/iomanager.h>
#include <pans/socket.h>
#include <pans/export.h>

namespace pans
{

struct UdpServerConf
{
    using ptr = std::shared_ptr<UdpServerConf>;
    using const_ptr = std::shared_ptr<const UdpServerConf>;

    std::vector<std::string> addresses;
    s64 timeout{120'000};
    bool reuseport{false};       // 是否复用端口
    std::size_t worker_count{1}; // 复用端口时的 并发socket 数量
    std::size_t batch_size{32};
    std::size_t recv_buffer_size{65536};
    std::string id;
    std::string name;
    std::string io_worker;
    std::string worker;
    std::map<std::string, std::string> args;

    [[nodiscard]] bool isValid() const noexcept;
    [[nodiscard]] bool operator==(const UdpServerConf&) const = default;
}; // class UdpServerConf

template<>
class ConfigConvert<UdpServerConf>
{
public:
    [[nodiscard]] static UdpServerConf FromNode(const YAML::Node& node);
    [[nodiscard]] static YAML::Node ToNode(const UdpServerConf& value);
};

class PANS_API UdpServer : public std::enable_shared_from_this<UdpServer>
{
public:
    using ptr = std::shared_ptr<UdpServer>;
    enum class State
    {
        Stopped,
        Running,
        Stopping
    };

    explicit UdpServer(IOManager* io_worker = IOManager::GetThis(), IOManager* worker = IOManager::GetThis());
    virtual ~UdpServer() noexcept;

    UdpServer(const UdpServer&) = delete;
    UdpServer& operator=(const UdpServer&) = delete;
    UdpServer(UdpServer&&) = delete;
    UdpServer& operator=(UdpServer&&) = delete;

    [[nodiscard]] virtual bool bind(Address::ptr Address);
    [[nodiscard]] virtual bool bind(const std::vector<Address::ptr>& addresses, std::vector<Address::ptr>& fails);

    [[nodiscard]] virtual bool start();
    virtual void stop();

    [[nodiscard]] State getState() const noexcept { return m_state.load(std::memory_order_acquire); }
    [[nodiscard]] bool shouldStop() const noexcept { return getState() != State::Running; }
    [[nodiscard]] bool isStopped() const noexcept { return getState() == State::Stopped; }

    [[nodiscard]] std::shared_future<void> getStopFuture() const;

    [[nodiscard]] s64 getRecvTimeout() const noexcept { return m_recvTimeout.load(std::memory_order_acquire); }
    [[nodiscard]] bool setRecvTimeout(s64 milliseconds) noexcept;
    [[nodiscard]] bool setRecvTimeout(std::chrono::milliseconds duration) noexcept { return setRecvTimeout(duration.count()); }

    [[nodiscard]] std::string getName() const;
    virtual void setName(const std::string& name);

    [[nodiscard]] UdpServerConf::const_ptr getConf() const;
    [[nodiscard]] bool setConf(UdpServerConf::const_ptr conf);
    [[nodiscard]] bool setConf(const UdpServerConf& conf);

    [[nodiscard]] std::vector<Socket::ptr> getListenSocks() const;

    [[nodiscard]] u64 getDroppedPacketsCount() const noexcept { return m_droppedPackets.load(std::memory_order_acquire); }

    [[nodiscard]] virtual std::string toString(const std::string& perfix) const;

protected:
    virtual void handlePacket(const void* data, std::size_t length, Address::ptr from);
    /* @parma socket 包来源socket */
    virtual void handlePacket(const void* data, std::size_t length, Address::ptr from, const Socket::ptr socket);

    virtual void startRecv(Socket::ptr socket);

protected:
    IOManager* const m_ioWorker;
    IOManager* const m_worker;

private:
    void finishReceiver();
    void finishHandler();
    void stopLocked();

private:
    mutable std::mutex m_mutex;
    std::vector<Socket::ptr> m_listenSocks;
    std::size_t m_receiverCount{0};   // 本轮尚未退出的接收任务数
    std::size_t m_pendingHandlers{0}; // 已提交但未处理完的包数量
    UdpServerConf::const_ptr m_conf;
    std::string m_name{"pans"};
    std::atomic<State> m_state{State::Stopped};
    std::atomic<s64> m_recvTimeout{120'000};
    std::atomic<u64> m_droppedPackets{0}; // 接收时截断的包的总数
    std::promise<void> m_stopPromise;
    std::shared_future<void> m_stopFuture;
}; // class UdpServer

} // namespace pans

#endif
