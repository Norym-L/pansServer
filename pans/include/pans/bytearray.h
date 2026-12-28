#ifndef PANS_INCLUDE_PANS_BYTEARRAY_H
#define PANS_INCLUDE_PANS_BYTEARRAY_H

#include <bit>
#include <cstring>
#include <filesystem>
#include <span>
#include <vector>

#include <pans/types.h>
#include <pans/endian_swap.h>

namespace pans
{
class ByteArray
{
    friend class BinaryWriter;
    friend class BinaryReader;

public:
    static constexpr size_t DEFAULT_SIZE = 4 * 1024;
    using ptr = std::shared_ptr<ByteArray>;

    explicit ByteArray(size_t initial_capacity = DEFAULT_SIZE, std::endian order = std::endian::big);

    ByteArray(const ByteArray&) = delete;
    ByteArray& operator=(const ByteArray&) = delete;

    ByteArray(ByteArray&& other) noexcept;
    ByteArray& operator=(ByteArray&& other) noexcept;

    /**
     * @brief 获取可读的数据
     *
     * @return std::span<const char> 可读的内存
     */
    [[nodiscard]] std::span<const char> readable() const noexcept
    {
        return std::span<const char>(m_data).subspan(m_readPos, m_writePos - m_readPos);
    }

    [[nodiscard]] size_t size() const noexcept { return m_writePos - m_readPos; }
    [[nodiscard]] std::endian byteOrder() const noexcept { return m_byteOrder; }
    [[nodiscard]] bool empty() const noexcept { return size() == 0; }
    /* 检查是否有预留缓冲区没提交 */
    [[nodiscard]] bool hasReservation() const noexcept { return m_hasReservation; }

    /**
     * @brief 是否不需要移动或扩容就可以接受数据
     *
     * @param count 存入字节数
     * @return true 不需要移动或扩容
     * @return false 需要移动或扩容
     */
    [[nodiscard]] bool acceptable(const size_t count) const noexcept
    {
        return !hasReservation() && count <= m_data.capacity() - m_writePos;
    }

    /**
     * @brief 准备一块可以存入数据的内存
     *
     * @param count 需要的内存大小
     * @return std::span<char> 可写入数据的内存视图
     */
    [[nodiscard]] std::span<char> prepare(size_t count);

    /**
     * @brief 获取内存视图
     *
     * @param offset 可读内存开始的偏移量
     * @param count 视图大小
     * @return std::span<const char> 内存视图
     */
    [[nodiscard]] std::span<const char> view(size_t offset, size_t count) const;
    [[nodiscard]] size_t maxSize() const noexcept { return m_data.max_size(); }

    /* 提交 */
    void commit(size_t count);
    void append(std::span<const char> data);
    /* 消费 */
    void consume(size_t count);
    void clear();

private:
    void requireIdle() const;

    /**
     * @brief 检查 写入的数据 与 写入位置 是否有重叠并返回可安全写入的数据源
     *
     * @param source 写入源
     * @param write_count 写入大小
     * @param snapshot 外部寄存变量
     * @return std::span<const char> 可安全写入的数据源
     */
    [[nodiscard]] std::span<const char> snapshotSource(std::span<const char> source, size_t write_count, std::vector<char>& snapshot) const;
    void swap(ByteArray& other) noexcept;

private:
    std::endian m_byteOrder = std::endian::big; // 缓冲区字节序
    std::vector<char> m_data;
    size_t m_readPos{0};          // 有效数据起始位置
    size_t m_writePos{0};         // 写起始位置
    bool m_hasReservation{false}; // 是否准备写入
}; // class ByteArray

template<typename T>
concept BinaryInteger = std::integral<T> && !std::same_as<T, bool>;

template<typename T>
concept BinaryUnsignedInteger = std::unsigned_integral<T> && !std::same_as<T, bool>;

class BinaryWriter
{
public:
    explicit BinaryWriter(ByteArray& buffer) noexcept
        : m_buffer(buffer)
    {}

    void writeBytes(std::span<const char> data);

    template<BinaryInteger T>
    void writeFixedInt(T value)
    {
        auto target = m_buffer.prepare(sizeof(T));
        if constexpr (sizeof(T) > 1)
        {
            if (m_buffer.byteOrder() != std::endian::native)
            {
                value = pans::byteswap(value);
            }
        }
        std::memcpy(target.data(), &value, sizeof(T));
        m_buffer.commit(sizeof(T));
    }

    /* 写入无符号整数 */
    void writeVarUInt(u64 value);
    /* 写入有符号整数 */
    void writeVarInt(s64 value);

    template<BinaryUnsignedInteger T>
        requires(sizeof(T) <= sizeof(u64))
    void writeVarUInt(const T value)
    {
        writeVarUInt(static_cast<u64>(value));
    }

    template<BinaryInteger T>
        requires(sizeof(T) <= sizeof(s64))
    void writeVarInt(const T value)
    {
        writeVarInt(static_cast<s64>(value));
    }

    template<BinaryUnsignedInteger T>
        requires(sizeof(T) > sizeof(u64))
    void writeVarUInt() = delete;

    template<BinaryInteger T>
        requires(sizeof(T) > sizeof(s64))
    void writeVarInt() = delete;

    /* 写入字符串 */
    void writeString(std::string_view text);

    /* 写入浮点数 */
    template<std::floating_point T>
        requires(sizeof(T) == 4 || sizeof(T) == 8)
    void writeFloat(const T value)
    {
        using U = std::conditional_t<sizeof(T) == 4, u32, u64>;
        writeFixedInt(std::bit_cast<U>(value));
    }

private:
    ByteArray& m_buffer;
}; // class BinaryWriter

class BinaryReader
{
public:
    explicit BinaryReader(const ByteArray& buffer) noexcept
        : m_data(buffer.readable()), m_byteOrder(buffer.byteOrder())
    {}

    BinaryReader(const ByteArray& buffer, size_t offset, size_t count = std::dynamic_extent);

    [[nodiscard]] size_t position() const noexcept { return m_position; }
    /* 未读字节数 */
    [[nodiscard]] size_t remaining() const noexcept { return m_data.size() - m_position; }
    [[nodiscard]] std::span<const char> readBytes(size_t count);
    /* 游标跳转 */
    void seek(size_t position);
    /* 游标后移 */
    void skip(size_t count);
    /**
     * @brief 读取数据（读取 destination.size() 长度）
     *
     * @param destination 写入目标
     */
    void readBytes(std::span<char> destination);

    /**
     * @brief 读取定长整数
     *
     * @tparam T 整数的类型
     * @return T 读取的整数
     */
    template<BinaryInteger T>
    [[nodiscard]] T readFixedInt()
    {
        auto bytes = readBytes(sizeof(T));
        T value;
        std::memcpy(&value, bytes.data(), sizeof(T));
        if constexpr (sizeof(T) > 1)
        {
            if (m_byteOrder != std::endian::native)
            {
                value = pans::byteswap(value);
            }
        }
        return value;
    }

    /**
     * @brief 读取变长无符号整数
     *
     * @return u64 返回整数统一使用 u64
     */
    [[nodiscard]] u64 readVarUInt();

    /**
     * @brief 读取变长有符号整数
     *
     * @return s64 返回整数统一使用 s64
     */
    [[nodiscard]] s64 readVarInt();

     /**
      * @brief 读取变长无符号整数
      *
      * @tparam T 读取类型
      */
    template<BinaryUnsignedInteger T>
        requires(sizeof(T) <= sizeof(u64))
    [[nodiscard]] T readVarUInt()
    {
        const auto saved_position = m_position;
        const auto value = readVarUInt();
        if (value > std::numeric_limits<T>::max())
        {
            m_position = saved_position;
            throw std::invalid_argument("Varint target overflow");
        }
        return static_cast<T>(value);
    }

    /**
     * @brief 读取变长有符号整数
     *
     * @tparam T 读取类型
     */
    template<std::signed_integral T>
        requires(sizeof(T) <= sizeof(s64))
    [[nodiscard]] T readVarInt()
    {
        const auto saved_position = m_position;
        const auto value = readVarInt();
        if (value < std::numeric_limits<T>::min() || value > std::numeric_limits<T>::max())
        {
            m_position = saved_position;
            throw std::invalid_argument("ZigZag target overflow");
        }
        return static_cast<T>(value);
    }

    /**
        @brief 读取 <长度><内容>
        "abc" -> 0x30000000abc
    */
    [[nodiscard]] std::string_view readString();

    /**
     * @brief 读取浮点数
     *
     * @tparam T 浮点数类型
     */
    template<std::floating_point T>
        requires(sizeof(T) == 4 || sizeof(T) == 8)
    [[nodiscard]] T readFloat()
    {
        using U = std::conditional_t<sizeof(T) == 4, u32, u64>;
        return std::bit_cast<T>(readFixedInt<U>());
    }

private:
    std::span<const char> m_data;
    std::endian m_byteOrder;
    size_t m_position{0}; // 当前读的位置
};

namespace bytearray
{
    /**
     * @brief 转换成字符串
     *
     * @param data 内存视图
     * @return std::string 字符串
     */
[[nodiscard]] std::string ToString(std::span<const char> data);

/**
 * @brief 转化为 16进制 字符串
 *
 * @param data 内存视图
 * @param bytes_per_line 每行 16进制数 个数
 * @return std::string 字符串
 */
[[nodiscard]] std::string ToHexString(std::span<const char> data, size_t bytes_per_line = 0);

/**
 * @brief 读取文件
 *
 * @param path 文件路径
 * @param max_size 最大读取字节数（不会大于 ByteArray::DEFAULT_SIZE = 4 * 1024）
 * @return ByteArray 内存缓冲区
 */
[[nodiscard]] ByteArray ReadFile(const std::filesystem::path& path, size_t max_size = std::numeric_limits<size_t>::max());

/**
 * @brief 向缓冲区添加读取的文件
 *
 * @param destination 目标缓冲区
 * @param path 文件路径
 * @param max_size 最大读取字节数（不会大于 destination 中空闲的字节数）
 */
void AppendFromFile(ByteArray& destination, const std::filesystem::path& path, size_t max_size = std::numeric_limits<size_t>::max());

/**
 * @brief 将数据写入文件
 *
 * @param path 文件路径
 * @param data 数据内存视图
 */
void WriteFile(const std::filesystem::path& path, std::span<const char> data);
} // namespace bytearray
} // namespace pans

#endif
