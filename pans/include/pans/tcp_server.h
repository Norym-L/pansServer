#ifndef PAMS_INCLUDE_PANS_TCP_SERVER_H
#define PAMS_INCLUDE_PANS_TCP_SERVER_H

#include <future>
#include <vector>

#include <pans/config/convert.h>
#include <pans/iomanager.h>
#include <pans/socket.h>

namespace pans
{

struct TcpServerConf
{
    using ptr = std::shared_ptr<TcpServerConf>;
    using const_ptr = std::shared_ptr<const TcpServerConf>;

    std::vector<std::string> addresses;
    s64 timeout{120000};
    std::string id;
    std::string type{"http"};
    std::string name;
    std::string cert_file; // TLS 证书文件
    std::string key_file;  // TLS 私钥
    std::string accept_worker;
    std::string io_worker;
    std::string process_worker;
    std::map<std::string, std::string> args; // 服务器参数
    bool keepalive{false};
    bool ssl{false};

    [[nodiscard]] bool isValid() const noexcept;
    [[nodiscard]] bool operator==(const TcpServerConf&) const = default;
}; // struct TcpServerConf

template<>
class ConfigConvert<TcpServerConf>
{
public:
    [[nodiscard]] static TcpServerConf FromNode(const YAML::Node& node);
    [[nodiscard]] static YAML::Node ToNode(const TcpServerConf& value);
}; // template ConfigConvert<TcpServerConf>

class PANS_API TcpServer : public std::enable_shared_from_this<TcpServer>
{
public:
    using ptr = std::shared_ptr<TcpServer>;
    enum class State
    {
        Stopped,
        Running,
        Stopping,
    };

    explicit TcpServer(IOManager* worker = IOManager::GetThis(),
                       IOManager* io_worker = IOManager::GetThis(),
                       IOManager* accept_worker = IOManager::GetThis());

    virtual ~TcpServer() noexcept;

    TcpServer(const TcpServer& other) = delete;
    TcpServer(TcpServer&& other) noexcept = delete;
    TcpServer& operator=(const TcpServer& other) = delete;
    TcpServer& operator=(TcpServer&& other) noexcept = delete;

    /**
     * @brief 绑定地址
     *
     * @param address 地址
     * @param ssl 是否开启 tls 加密
     */
    [[nodiscard]] virtual bool bind(Address::ptr address, bool ssl);

    /**
     * @brief 绑定一组地址
     *
     * @param addresses 需要绑定的地址
     * @param fails 绑定失败的地址
     * @param ssl 是否启动 tls 加密
     */
    [[nodiscard]] virtual bool bind(const std::vector<Address::ptr>& addresses, std::vector<Address::ptr>& fails, bool ssl);

    [[nodiscard]] bool loadCertificates(const std::string& cert_file, const std::string& key_file);

    [[nodiscard]] virtual bool start();
    virtual void stop();

    [[nodiscard]] State getState() const noexcept { return m_state.load(std::memory_order_acquire); }
    [[nodiscard]] bool shouldStop() const noexcept { return getState() != State::Running; }
    [[nodiscard]] bool isStopped() const noexcept { return getState() == State::Stopped; }

    [[nodiscard]] std::shared_future<void> getStopFuture() const;

    [[nodiscard]] s64 getRecvTimeout() const noexcept { return m_recvTimeout.load(std::memory_order_acquire); }
    [[nodiscard]] bool setRecvTimeout(s64 milliseconds);
    [[nodiscard]] bool setRecvTimeout(const std::chrono::milliseconds duration) noexcept { return setRecvTimeout(duration.count()); }

    [[nodiscard]] std::string getName() const;
    virtual void setName(const std::string& name);

    [[nodiscard]] TcpServerConf::const_ptr getConf() const;
    void setConf(TcpServerConf::const_ptr conf);
    void setConf(const TcpServerConf& conf);

    [[nodiscard]] std::vector<Socket::ptr> getListenSocks() const;

    [[nodiscard]] std::size_t getClientCount() const;

    [[nodiscard]] virtual std::string toString(const std::string& prefix) const;

protected:
    virtual void handleClient(Socket::ptr client);
    virtual void startAccept(Socket::ptr sock);

    [[nodiscard]] virtual Socket::ptr createSocket(const Address::ptr& address, bool ssl);

protected:
    IOManager* const m_worker;
    IOManager* const m_ioWorker;
    IOManager* const m_acceptWorker;

private:
    struct RunTime;

    void dispatchClient(const std::shared_ptr<RunTime>& runtime, Socket::ptr client);
    void finishTask(const std::shared_ptr<RunTime>& runtime);
    void completeRuntimeLocked(const std::shared_ptr<RunTime>& runtime);

private:
    mutable std::mutex m_mutex;
    std::vector<Socket::ptr> m_listenSocks;
    std::shared_ptr<RunTime> m_runtime;
    TcpServerConf::const_ptr m_conf;
    std::string m_name{"pans"};
    std::atomic<State> m_state{State::Stopped};
    std::atomic<s64> m_recvTimeout{120000};
    std::shared_future<void> m_stopFuture;
}; // class TcpServer

} // namespace pans

#endif //PAMS_INCLUDE_PANS_TCP_SERVER_H
