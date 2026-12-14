// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"
#include "CoreMinimal.hpp"
#include "memory/Memory.hpp"
#include <bit>
#include <gtest/gtest.h>
#include <type_traits>

namespace gp::rendercore::tests
{

static_assert(std::endian::native == std::endian::little, "Cooked layouts are little-endian, as every GPU is.");

/// @brief Builds the expected little-endian byte image of a layout, field by field, in declaration order.
/// @details Any reordering, resizing or hidden padding in a layout struct shifts the bytes and fails the compare, so
///          these goldens pin the layout the cooker writes, the renderer uploads and the HLSL mirror reads.
class GoldenBytes
{
public:
    /// @brief Appends one byte.
    /// @param[in] value Byte to append.
    /// @return This builder, for chaining.
    GoldenBytes& u8(const UInt8 value)
    {
        m_bytes.pushBack(value);
        return *this;
    }

    /// @brief Appends a 16-bit value in little-endian order.
    /// @param[in] value Value to append.
    /// @return This builder, for chaining.
    GoldenBytes& u16(const UInt16 value)
    {
        return u8(static_cast<UInt8>(value)).u8(static_cast<UInt8>(value >> 8u));
    }

    /// @brief Appends a 32-bit value in little-endian order.
    /// @param[in] value Value to append.
    /// @return This builder, for chaining.
    GoldenBytes& u32(const UInt32 value)
    {
        return u16(static_cast<UInt16>(value)).u16(static_cast<UInt16>(value >> 16u));
    }

    /// @brief Appends a 64-bit value in little-endian order.
    /// @param[in] value Value to append.
    /// @return This builder, for chaining.
    GoldenBytes& u64(const UInt64 value)
    {
        return u32(static_cast<UInt32>(value)).u32(static_cast<UInt32>(value >> 32u));
    }

    /// @brief Appends the IEEE-754 bit pattern of a 32-bit float.
    /// @param[in] value Value to append.
    /// @return This builder, for chaining.
    GoldenBytes& f32(const Float32 value)
    {
        return u32(std::bit_cast<UInt32>(value));
    }

    /// @brief Appends zero bytes, typically explicit padding.
    /// @param[in] count Number of zero bytes to append.
    /// @return This builder, for chaining.
    GoldenBytes& zeros(const UInt32 count)
    {
        m_bytes.insert(m_bytes.end(), count, UInt8{ 0u });
        return *this;
    }

    /// @brief Compares the image against the object representation of `value`, byte by byte.
    /// @param[in] value Layout instance whose bytes must match the image.
    template <typename InType>
    void expectMatches(const InType& value) const
    {
        static_assert(std::is_trivially_copyable_v<InType>);
        ASSERT_EQ(m_bytes.size(), sizeof(InType));

        UInt8 actual[sizeof(InType)];
        gp::memory::copyMemory(actual, &value, sizeof(InType));
        for (USize i = 0u; i < sizeof(InType); ++i)
        {
            EXPECT_EQ(actual[i], m_bytes[i]) << "byte " << i;
        }
    }

private:
    gp::Vector<UInt8> m_bytes;
};

}   // namespace gp::rendercore::tests
