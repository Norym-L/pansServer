#ifndef PANS_INCLUDE_PANS_ENDIAN_SWAP_H
#define PANS_INCLUDE_PANS_ENDIAN_SWAP_H

#include <bit>
#include <cstddef>
#include <concepts>
#include <type_traits>
#include <cstdint>
#include <ios>

namespace pans
{
template<std::integral T>
    requires(!std::same_as<T, bool>)
[[nodiscard]] constexpr T byteswap(T input) noexcept
{
    using U = std::make_unsigned_t<T>;
    if constexpr (sizeof(T) == 1)
    {
        return input;
    }
#if defined(__GNUC__) || defined(__clang__)
    else if constexpr (sizeof(T) == 2)
    {
        return std::bit_cast<T>(static_cast<U>(__builtin_bswap16(std::bit_cast<U>(input))));
    }
    else if constexpr (sizeof(T) == 4)
    {
        return std::bit_cast<T>(static_cast<U>(__builtin_bswap32(std::bit_cast<U>(input))));
    }
    else if constexpr (sizeof(T) == 8)
    {
        return std::bit_cast<T>(static_cast<U>(__builtin_bswap64(std::bit_cast<U>(input))));
    }
#endif
    else
    {
        U value = std::bit_cast<U>(input), result = 0;
        for (size_t i = 0; i < sizeof(T); ++i)
        {
            result = static_cast<U>((result << 8) | (value & 0xff));
        }
        return std::bit_cast<T>(result);
    }
}

template<std::integral T>
[[nodiscard]] constexpr T byteswapOnLittleEndian(T value) noexcept
{
    if constexpr (std::endian::native == std::endian::little)
    {
        return byteswap(value);
    }
    else
    {
        return value;
    }
}

template<std::integral T>
[[nodiscard]] constexpr T byteswapOnBigEndian(T value) noexcept
{
    if constexpr (std::endian::native == std::endian::big)
    {
        return byteswap(value);
    }
    else
    {
        return value;
    }
}

} // namespace pans

#endif