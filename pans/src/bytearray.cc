#include <cstring>
#include <fstream>
#include <functional>

#include <pans/bytearray.h>

namespace pans
{
ByteArray::ByteArray(const size_t initial_capacity, const std::endian order)
    : m_byteOrder(order)
{
    if (order != std::endian::big && order != std::endian::little)
    {
        throw std::invalid_argument("Unsupported byte order");
    }
    m_data.reserve(initial_capacity);
}

ByteArray::ByteArray(ByteArray&& other) noexcept
{
    swap(other);
}

ByteArray& ByteArray::operator=(ByteArray&& other) noexcept
{
    if (this != &other)
    {
        ByteArray temp(std::move(other));
        swap(temp);
    }
    return *this;
}

std::span<char> ByteArray::prepare(const size_t count)
{
    requireIdle();
    if (count > maxSize() - size())
    {
        throw std::length_error("ByteArray size limit");
    }
    if (!acceptable(count) && m_readPos != 0 && count <= m_data.capacity() - size()) // 需要移动
    {
        const auto remaining = size();
        std::memmove(m_data.data(), m_data.data() + m_readPos, remaining);
        m_readPos = 0;
        m_writePos = remaining;
    }
    if (count > m_data.size() - m_writePos) // 需要扩容
    {
        if (count > maxSize() - m_writePos)
        {
            throw std::length_error("ByteArray size limit");
        }
        m_data.resize(m_writePos + count);
    }
    m_hasReservation = true;
    return std::span<char>(m_data).subspan(m_writePos, count);
}

std::span<const char> ByteArray::view(const size_t offset, const size_t count) const
{
    if (offset > size() || count > size() - offset)
    {
        throw std::out_of_range("ByteArray view");
    }
    return readable().subspan(offset, count);
}

void ByteArray::commit(const size_t count)
{
    if (!m_hasReservation)
    {
        throw std::logic_error("Invalid ByteArray commit");
    }
    m_writePos += count;
    m_hasReservation = false;
}

/**
 * @brief 在末尾追加数据
 *
 * @param data 追加的数据
 */
void ByteArray::append(std::span<const char> data)
{
    if (data.empty())
    {
        return;
    }
    requireIdle();
    if (data.size() > maxSize() - size())
    {
        throw std::length_error("ByteArray size limit");
    }
    std::vector<char> snapshot;
    data = snapshotSource(data, data.size(), snapshot);
    auto target = prepare(data.size());
    std::memcpy(target.data(), data.data(), data.size());
    commit(data.size());
}

void ByteArray::consume(const size_t count)
{
    requireIdle();
    if (count > size())
    {
        throw std::out_of_range("ByteArray consume");
    }
    m_readPos += count;
    if (empty())
    {
        m_readPos = 0;
        m_writePos = 0;
    }
}

void ByteArray::clear()
{
    requireIdle();
    m_readPos = 0;
    m_writePos = 0;
}

void ByteArray::requireIdle() const
{
    if (m_hasReservation)
    {
        throw std::logic_error("ByteArray reservation outstanding");
    }
}

std::span<const char> ByteArray::snapshotSource(std::span<const char> source, const size_t write_count, std::vector<char>& snapshot) const
{
    const std::less<const char*> less;
    if (!source.empty()
        && !m_data.empty()
        && !less(source.data(), m_data.data())
        && less(source.data(), m_data.data() + m_data.size()))
    {
        const auto source_offset = static_cast<size_t>(source.data() - m_data.data());
        const bool overlaps = source_offset < m_writePos
                                  ? source.size() > m_writePos - source_offset
                                  : source_offset - m_writePos < write_count;
        if (!acceptable(write_count) || overlaps)
        {
            snapshot.assign(source.begin(), source.end());
            source = snapshot;
        }
    }
    return source;
}

void ByteArray::swap(ByteArray& other) noexcept
{
    m_data.swap(other.m_data);
    std::swap(m_byteOrder, other.m_byteOrder);
    std::swap(m_readPos, other.m_readPos);
    std::swap(m_writePos, other.m_writePos);
    std::swap(m_hasReservation, other.m_hasReservation);
}

namespace
{

/**
 * @brief 编码无符号整数；
 * 存储格式：1/0-0000000 （最高位为 1 表示后面还有字节，0 表示这是结束字节）
 * @param value 需要编码的数字
 * @param bytes 编码结果
 * @return ssize_t 结果bytes的有效位数
 */
ssize_t EncodeVarUInt(u64 value, std::array<char, 10>& bytes)
{
    size_t count = 0;
    do
    {
        const auto byte = static_cast<unsigned char>(value & 0x7f); // & 0111 1111
        value >>= 7;
        bytes[count++] = static_cast<char>(byte | (value != 0 ? 0x80 : 0));
    }
    while (value != 0);
    return count;
}
} // namespace

void BinaryWriter::writeBytes(std::span<const char> data)
{
    m_buffer.append(data);
}

void BinaryWriter::writeVarUInt(const u64 value)
{
    std::array<char, 10> bytes{};
    const auto count = EncodeVarUInt(value, bytes);
    writeBytes(std::span<const char>(bytes).first(count));
}

void BinaryWriter::writeVarInt(const s64 value)
{
    const auto bits = std::bit_cast<u64>(value);
    /* ZigZag算法, 把符号位换到最后
      变换前     变换后
        0    ->    0
       -1    ->    1
        1    ->    2
       -2    ->    3
       压缩接近0的数字
    */
    writeVarUInt((bits << 1) ^ (u64(0) - (bits >> 63)));
}

void BinaryWriter::writeString(std::string_view text) {}

BinaryReader::BinaryReader(const ByteArray& buffer, size_t offset, size_t count) {}

std::span<const char> BinaryReader::readBytes(size_t count) {}

void BinaryReader::seek(size_t position) {}

void BinaryReader::skip(size_t count) {}

void BinaryReader::readBytes(std::span<char> destination) {}

u64 BinaryReader::readVarUInt() {}

s64 BinaryReader::readVarInt() {}

std::string_view BinaryReader::readString() {}

std::string bytearray::ToString(std::span<const char> data) {}

std::string bytearray::ToHexString(std::span<const char> data, size_t bytes_per_line) {}

ByteArray bytearray::ReadFile(const std::filesystem::path& path, size_t max_size) {}

void bytearray::AppendFromFile(ByteArray& destination, const std::filesystem::path& path, size_t max_size) {}

void bytearray::WriteFile(const std::filesystem::path& path, std::span<const char> data) {}
} // namespace pans
