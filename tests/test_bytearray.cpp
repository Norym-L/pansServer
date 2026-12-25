#include <chrono>
#include <random>
#include <type_traits>

#include <pans/bytearray.h>
#include <pans/logger/log.h>
#include <pans/macros.h>

namespace
{
auto g_logger = PANS_LOG_ROOT();
}

template<typename T, bool Varint = false>
bool Test(size_t len, size_t base_len, const char* name)
{
    std::mt19937_64 random(12345);
    const auto run_id = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    std::vector<T> vec{0, std::numeric_limits<T>::min(), std::numeric_limits<T>::max()};
    vec.reserve(len);
    while (vec.size() < len)
    {
        using U = std::make_unsigned_t<T>;
        vec.push_back(std::bit_cast<T>(static_cast<U>(random())));
    }
    pans::ByteArray ba(base_len);
    pans::BinaryWriter writer(ba);
    for (const auto& value : vec)
    {
        if constexpr (!Varint)
        {
            writer.writeFixedInt(value);
        }
        else if constexpr (std::is_signed_v<T>)
        {
            writer.writeVarInt(value);
        }
        else
        {
            writer.writeVarUInt(value);
        }
    }
    const auto read = [](pans::BinaryReader& input) -> T
    {
        if constexpr (!Varint)
        {
            return input.readFixedInt<T>();
        }
        else if constexpr (std::is_signed_v<T>)
        {
            return input.readVarInt();
        }
        else
        {
            return input.readVarUInt();
        }
    };

    pans::BinaryReader reader(ba);
    for (const auto& expected : vec)
    {
        const T value = read(reader);
        ASSERT_RETVAL(value == expected, false);
    }
    ASSERT_RETVAL(reader.remaining() == 0, false);
    const auto filename = std::filesystem::temp_directory_path() / ("pans-bytearray-" + run_id + ".dat");
    pans::bytearray::WriteFile(filename, ba.readable());

    const auto ba2 = pans::bytearray::ReadFile(filename);
    std::filesystem::remove(filename);
    ASSERT_RETVAL(pans::bytearray::ToString(ba.readable()) == pans::bytearray::ToString(ba2.readable()), false);
    pans::BinaryReader reader2(ba2);
    for (const auto& expected : vec)
    {
        const T value = read(reader2);
        ASSERT_RETVAL(value == expected, false);
    }
    ASSERT_RETVAL(reader2.remaining() == 0, false);

    LOG_INFO
    << name << " len = " << vec.size() << " base_len = " << base_len << " size = " << ba.size() << " memory/file OK";
    return true;
}

int main()
{
    for (size_t round = 1, base_len = 1; round <= 5; ++round, base_len *= 10)
    {
        const auto start = std::chrono::steady_clock::now();

        Test<int8_t>(100000, base_len, "Fixed int8_t");
        Test<uint8_t>(100000, base_len, "Fixed uint8_t");
        Test<int16_t>(100000, base_len, "Fixed int16_t");
        Test<uint16_t>(100000, base_len, "Fixed uint16_t");
        Test<int32_t>(100000, base_len, "Fixed int32_t");
        Test<uint32_t>(100000, base_len, "Fixed uint32_t");
        Test<int64_t>(100000, base_len, "Fixed int64_t");
        Test<uint64_t>(100000, base_len, "Fixed uint64_t");

        Test<int8_t, true>(100000, base_len, "Fixed int8_t");
        Test<uint8_t, true>(100000, base_len, "Fixed uint8_t");
        Test<int16_t, true>(100000, base_len, "Fixed int16_t");
        Test<uint16_t, true>(100000, base_len, "Fixed uint16_t");
        Test<int32_t, true>(100000, base_len, "Fixed int32_t");
        Test<uint32_t, true>(100000, base_len, "Fixed uint32_t");
        Test<int64_t, true>(100000, base_len, "Fixed int64_t");
        Test<uint64_t, true>(100000, base_len, "Fixed uint64_t");

        const auto elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

        LOG_INFO
        << "round = " << round << " base_len = " << base_len << " elapsed_ms = " << elapsed_ms;
        LOG_INFO
        << "------------------------------------------------------------------------------------------------";
    }
    return EXIT_SUCCESS;
}
