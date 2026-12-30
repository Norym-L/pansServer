#include <pans/tcp_server.h>
#include <pans/config/config.h>
#include <pans/logger/log.h>

namespace pans
{
namespace
{
const LoggerPtr g_logger = PANS_LOG_NAME("system");

template<typename T>
void ReadField(const YAML::Node& node, const char* key, T& value)
{
    if (auto field = node[key]; field.IsDefined())
    {
        value = ConfigConvert<T>::FromNode(field);
    }
}

/* 给 m_stopFuture 初始化 */
std::shared_future<void> MakeReadyFuture()
{
    std::promise<void> completion;
    completion.set_value();
    return completion.get_future().share();
}

} // namespace

bool TcpServerConf::isValid() const noexcept
{
    return addresses.empty()
           && timeout >= -1 /* -1 表示不需要超时 */
           && std::ranges::all_of(addresses,
                                  [](const auto& value)
                                  {
                                      return !value.empty();
                                  })
           && (!ssl || (!cert_file.empty() && !key_file.empty()));
}

TcpServerConf ConfigConvert<TcpServerConf>::FromNode(const YAML::Node& node)
{
    if (!node.IsMap())
    {
        detail::ThrowConvertError("TcpServerConf", "expected a YAML map");
    }
    TcpServerConf value;
    ReadField(node, "addresses", value.addresses);
    ReadField(node, "keepalive", value.keepalive);
    ReadField(node, "timeout", value.timeout);
    ReadField(node, "ssl", value.ssl);
    ReadField(node, "id", value.id);
    ReadField(node, "type", value.type);
    ReadField(node, "name", value.name);
    ReadField(node, "cert_file", value.cert_file);
    ReadField(node, "key_file", value.key_file);
    ReadField(node, "accept_worker", value.accept_worker);
    ReadField(node, "io_worker", value.io_worker);
    ReadField(node, "process_worker", value.process_worker);
    ReadField(node, "args", value.args);
    if (!value.isValid())
    {
        detail::ThrowConvertError("TcpServerConf", "is invalid");
    }
    return value;
}

YAML::Node ConfigConvert<TcpServerConf>::ToNode(const TcpServerConf& value)
{
    YAML::Node node(YAML::NodeType::Map);
    node["addresses"] = ConfigConvert<std::vector<std::string>>::ToNode(value.addresses);
    node["keepalive"] = value.keepalive;
    node["timeout"] = value.timeout;
    node["ssl"] = value.ssl;
    node["id"] = value.id;
    node["type"] = value.type;
    node["name"] = value.name;
    node["cert_file"] = value.cert_file;
    node["key_file"] = value.key_file;
    node["accept_worker"] = value.accept_worker;
    node["io_worker"] = value.io_worker;
    node["process_worker"] = value.process_worker;
    node["args"] = ConfigConvert<std::map<std::string, std::string>>::ToNode(value.args);
    return node;
}

struct TcpServer::RunTime
{
    std::mutex shutdownMutex;
    bool stopping{false};
    std::size_t tasks{0};
    std::unordered_map<Socket*, Socket::ptr> clients;
    std::promise<void> completion;
    std::shared_future<void> future{completion.get_future().share()};
};

TcpServer::TcpServer(IOManager* worker, IOManager* io_worker, IOManager* accept_worker)
    : m_worker(worker), m_ioWorker(io_worker), m_acceptWorker(accept_worker)
{
    const auto timeout = Config::Lookup<s64>("tcp_server.read_timeout", 1200000, "TCP server read timeout");
    if (timeout && !setRecvTimeout(timeout->getValue()))
    {
        throw std::logic_error("tcp_server.read_timeout must be >= -1");
    }
}

TcpServer::~TcpServer() noexcept
{
    for (const auto& sock : m_listenSocks)
    {
        (void)sock->close();
    }
}

bool TcpServer::bind(Address::ptr address, bool ssl)
{
    std::vector<Address::ptr> fails;
    return bind(std::vector<Address::ptr>{std::move(address)}, fails, ssl);
}

bool TcpServer::bind(const std::vector<Address::ptr>& addresses, std::vector<Address::ptr>& fails, bool ssl)
{
    std::lock_guard lock(m_mutex);
    fails.clear();
    if (getState() != State::Stopped)
    {
        errno = EBUSY;
        return false;
    }
    std::vector<Socket::ptr> staged;
    for (const auto& addr : addresses)
    {
        Socket::ptr sock = createSocket(addr, ssl);
        if (!sock->bind(addr))
        {
            LOG_ERROR
            << "bind failed errno = " << errno
            << " errstr = " << strerror(errno)
            << " addr = [" << *addr << "]";
            fails.push_back(addr);
            continue;
        }
        if (!sock->listen())
        {
            LOG_ERROR
            << "listen failed errno = " << errno
            << " errstr = " << strerror(errno)
            << " addr = [" << *addr << "]";
            fails.push_back(addr);
            continue;
        }
        staged.push_back(sock);
    }
    if (!fails.empty())
    {
        staged.clear();
        return false;
    }
    m_listenSocks.insert(m_listenSocks.end(), staged.begin(), staged.end());
    for (const auto& i : m_listenSocks)
    {
        LOG_INFO
        << "type = " << (m_conf ? m_conf->type : "TCP")
        << " name = " << m_name
        << " ssl = " << ssl
        << " server bind success: " << *i;
    }
    return true;
}

bool TcpServer::loadCertificates(const std::string& cert_file, const std::string& key_file)
{
    std::lock_guard lock(m_mutex);
    for (const auto& i : m_listenSocks)
    {
        if (auto tls = std::dynamic_pointer_cast<SSLSocket>(i))
        {
            if (!tls->loadCertificates(cert_file, key_file))
            {
                return false;
            }
        }
    }
    return true;
}

bool TcpServer::start()
{
    auto self = weak_from_this().lock(); // shared_from_this() 会抛异常
    if (!self)
    {
        errno = EINVAL;
        return false;
    }
    bool succeed{true};
    std::lock_guard lock(m_mutex);
    if (getState() == State::Running)
    {
        return true;
    }
    if (getState() == State::Stopping)
    {
        errno = EBUSY;
        return false;
    }
    // (getState() == State::Stopped)
    auto runtime = std::make_shared<RunTime>();
    m_runtime = runtime;
    m_stopFuture = runtime->future;
    m_state.store(State::Running, std::memory_order_release);
    for (const auto& sock : m_listenSocks)
    {
        ++runtime->tasks;
        try
        {
            m_acceptWorker->addTask(
                [self, runtime, sock]()
                {
                    try
                    {
                        self->startAccept(sock);
                    }
                    catch (...)
                    {
                        LOG_ERROR
                        << "TcpServer accept exception errno = " << EIO << " errstr = " << strerror(EIO);
                    }
                    {
                        std::lock_guard shutdown_lock(runtime->shutdownMutex);
                        (void)sock->close();
                    }
                    self->finishTask(runtime);
                });
        }
        catch (...)
        {
            --runtime->tasks;
            succeed = false;
            break;
        }
    }
    if (!succeed)
    {
        if (runtime->tasks == 0)
        {
            completeRuntimeLocked(runtime);
        }

        stop();
        errno = ENOMEM;
    }
    return succeed;
}

bool TcpServer::stop()
{
}

std::shared_future<void> TcpServer::getStopFuture() const
{
}

bool TcpServer::setRecvTimeout(s64 milliseconds)
{
}
std::string TcpServer::getName() const
{
}
void TcpServer::setName(const std::string& name)
{
}
TcpServerConf::ptr TcpServer::getConf() const
{
}
void TcpServer::setConf(TcpServerConf::const_ptr conf)
{
}
void TcpServer::setConf(const TcpServerConf& conf)
{
}
std::vector<Socket::ptr> TcpServer::getListenSocks() const
{
}
std::size_t TcpServer::getClientCount() const
{
}
std::string TcpServer::toString(const std::string& prefix) const
{
}
void TcpServer::handleClient(Socket::ptr client)
{
}
void TcpServer::startAccept(Socket::ptr sock)
{
    std::shared_ptr<RunTime> runtime;
    {
        std::lock_guard lock(m_mutex);
        runtime = m_runtime;
    }
    constexpr u32 INIT_DELAY = 1000U;
    constexpr u32 MAX_DELAY = 1000000U;
    u32 delay = INIT_DELAY; // 如果出现文件描述符冲突，应该让出 delay 的 CPU 时间
    while (!shouldStop())
    {
        Socket::ptr client;
        if (auto tls = std::dynamic_pointer_cast<SSLSocket>(sock))
        {
            client = tls->acceptTransport();
        }
        else
        {
            client = sock->accept();
        }
        if (client)
        {
            delay = INIT_DELAY;
            dispatchClient(runtime, std::move(client));
            continue;
        }
        if (errno == EMFILE)
        {
            (void)::usleep(delay);
            delay = std::min(delay * 2, MAX_DELAY);
        }
    }
}

Socket::ptr TcpServer::createSocket(const Address::ptr& address, bool ssl)
{
    return ssl ? SSLSocket::CreateTCP(address)
               : Socket::CreateTCP(address);
}

void TcpServer::dispatchClient(const std::shared_ptr<RunTime>& runtime, Socket::ptr client)
{
    auto self = shared_from_this();
    {
        std::lock_guard lock(m_mutex);
        if (runtime->stopping)
        {
            (void)client->close();
            return;
        }
        runtime->clients.emplace(client.get(), client);
        ++runtime->tasks;
    }
    try
    {
        client->setRecvTimeout(getRecvTimeout());
        m_ioWorker->addTask(
            [self, runtime, client]()
            {
                try
                {
                    if (!self->shouldStop())
                    {
                        bool ready{true};
                        if (auto tls = std::dynamic_pointer_cast<SSLSocket>(client))
                        {
                            ready = tls->acceptHandshake();
                        }
                        if (ready && !self->shouldStop())
                        {
                            self->handleClient(client);
                        }
                    }
                }
                catch (...)
                {
                    LOG_ERROR
                    << "TcpServer client task exception errno = " << EIO << " errstr = " << strerror(EIO);
                }
                {
                    std::lock_guard shutdown_lock(runtime->shutdownMutex);
                    (void)client->close();
                }
                {
                    std::lock_guard lock(self->m_mutex);
                    runtime->clients.erase(client.get());
                }
                self->finishTask(runtime);
            });
    }
    catch (...)
    {
        {
            std::lock_guard shutdown_lock(runtime->shutdownMutex);
            (void)client->close();
        }
        {
            std::lock_guard lock(m_mutex);
            runtime->clients.erase(client.get());
        }
        finishTask(runtime);
        LOG_ERROR
        << "TcpServer dispatch client errno = " << ENOMEM << " errstr = " << strerror(ENOMEM);
    }
}

void TcpServer::finishTask(const std::shared_ptr<RunTime>& runtime)
{
}
void TcpServer::completeRuntimeLocked(const std::shared_ptr<RunTime>& runtime)
{
}

} // namespace pans
