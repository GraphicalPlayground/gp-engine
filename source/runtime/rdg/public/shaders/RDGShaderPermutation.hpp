// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "containers/arrays/Vector.hpp"
#include "CoreMinimal.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "shaders/ShaderTypes.hpp"
#include <type_traits>

namespace gp::rdg
{

/// @brief Maximum compile-time shader permutations allowed in a single registered permutation set.
/// @details Keeps permutation matrices bounded and prevents accidental combinatorial explosions in shader builds.
inline constexpr gp::UInt32 kMaxShaderPermutationsPerSet = 4096u;

/// @brief Preprocessor macro emitted by a compile-time shader permutation dimension.
struct ShaderDefine
{
public:
    /// @brief Macro identifier passed to the shader compiler (null-terminated static string).
    const char* name{ nullptr };

    /// @brief Integer value bound to `name` (`0` or `1` for boolean dimensions).
    gp::Int32 value{ 0 };

    /// @brief Compares two defines for identical name pointer and value.
    /// @param[in] rhs Define to compare against.
    /// @return True when both name and value match.
    [[nodiscard]] constexpr bool operator==(const ShaderDefine& rhs) const noexcept = default;
};

/// @brief Compile-time boolean shader permutation dimension (`false` -> 0, `true` -> 1).
/// @tparam InIsSpecialization When true, the dimension emits a pipeline specialization constant instead of a shader
///         preprocessor define.
template <bool InIsSpecialization = false>
struct ShaderPermutationBool
{
public:
    using ValueType = bool;

    static constexpr gp::UInt32 kPermutationCount = 2u;
    static constexpr gp::UInt32 kCompilePermutationCount = InIsSpecialization ? 1u : kPermutationCount;
    static constexpr gp::UInt32 kSpecializationCount = InIsSpecialization ? 1u : 0u;
    static constexpr gp::UInt32 kSpecializationVariantCount = InIsSpecialization ? kPermutationCount : 1u;
    static constexpr bool kIsMultiDimensional = false;
    static constexpr bool kIsSpecialization = InIsSpecialization;

    /// @brief Converts a boolean value to its dense dimension ID (`0` or `1`).
    /// @param[in] value Dimension value.
    /// @return `1u` for true, `0u` for false.
    [[nodiscard]] static constexpr gp::UInt32 toDimensionValueId(const ValueType value) noexcept
    {
        return value ? 1u : 0u;
    }

    /// @brief Reconstructs a boolean value from its dense dimension ID.
    /// @param[in] id Dense dimension ID in `[0, 2)`.
    /// @return `true` when `id == 1u`, `false` otherwise.
    [[nodiscard]] static constexpr ValueType fromDimensionValueId(const gp::UInt32 id) noexcept
    {
        if !consteval
        {
            GP_CHECKF(id < kPermutationCount, "Invalid boolean shader permutation id %u.", id);
        }
        return id != 0u;
    }

    /// @brief Converts a boolean value to the integer preprocessor define value (`0` or `1`).
    /// @param[in] value Dimension value.
    /// @return `1` for true, `0` for false.
    [[nodiscard]] static constexpr gp::Int32 toDefineValue(const ValueType value) noexcept
    {
        return value ? 1 : 0;
    }

    /// @brief Converts a boolean value to its 32-bit pipeline specialization constant word.
    /// @param[in] value Dimension value.
    /// @return `1u` for true, `0u` for false.
    [[nodiscard]] static constexpr rhi::shader::SpecializationKey toSpecializationValue(const ValueType value) noexcept
    {
        return value ? 1u : 0u;
    }
};

/// @brief Compile-time contiguous integer or enum-class shader permutation dimension.
/// @tparam InValueType Integer or contiguous `enum class` value type.
/// @tparam InDimensionSize Number of valid values in `[InFirstValue, InFirstValue + InDimensionSize)`.
/// @tparam InFirstValue First valid integer value (default `0`).
/// @tparam InIsSpecialization When true, emits a pipeline specialization constant instead of a preprocessor define.
template <typename InValueType, gp::Int32 InDimensionSize, gp::Int32 InFirstValue = 0, bool InIsSpecialization = false>
struct ShaderPermutationInt
{
public:
    static_assert(InDimensionSize > 0, "ShaderPermutationInt dimension size must be positive.");

    using ValueType = InValueType;

    static constexpr gp::UInt32 kPermutationCount = static_cast<gp::UInt32>(InDimensionSize);
    static constexpr gp::UInt32 kCompilePermutationCount = InIsSpecialization ? 1u : kPermutationCount;
    static constexpr gp::UInt32 kSpecializationCount = InIsSpecialization ? 1u : 0u;
    static constexpr gp::UInt32 kSpecializationVariantCount = InIsSpecialization ? kPermutationCount : 1u;
    static constexpr gp::Int32 kFirstValue = InFirstValue;
    static constexpr ValueType kMinValue = static_cast<ValueType>(InFirstValue);
    static constexpr ValueType kMaxValue = static_cast<ValueType>(InFirstValue + InDimensionSize - 1);
    static constexpr bool kIsMultiDimensional = false;
    static constexpr bool kIsSpecialization = InIsSpecialization;

    /// @brief Converts a dimension value to its dense ID in `[0, kPermutationCount)`.
    /// @param[in] value Value in `[kMinValue, kMaxValue]`.
    /// @return Dense zero-based dimension ID.
    [[nodiscard]] static constexpr gp::UInt32 toDimensionValueId(const ValueType value) noexcept
    {
        const gp::Int32 offset = static_cast<gp::Int32>(value) - InFirstValue;
        if !consteval
        {
            GP_CHECKF(
                offset >= 0 && offset < InDimensionSize,
                "Shader permutation integer value %d out of range [%d, %d].",
                static_cast<gp::Int32>(value),
                InFirstValue,
                InFirstValue + InDimensionSize - 1
            );
        }
        return static_cast<gp::UInt32>(offset);
    }

    /// @brief Reconstructs a dimension value from its dense ID.
    /// @param[in] id Dense dimension ID in `[0, kPermutationCount)`.
    /// @return Reconstructed value in `[kMinValue, kMaxValue]`.
    [[nodiscard]] static constexpr ValueType fromDimensionValueId(const gp::UInt32 id) noexcept
    {
        if !consteval
        {
            GP_CHECKF(id < kPermutationCount, "Invalid integer shader permutation id %u.", id);
        }
        return static_cast<ValueType>(static_cast<gp::Int32>(id) + InFirstValue);
    }

    /// @brief Converts a dimension value to the integer preprocessor define value.
    /// @param[in] value Dimension value.
    /// @return Underlying integer value.
    [[nodiscard]] static constexpr gp::Int32 toDefineValue(const ValueType value) noexcept
    {
        return static_cast<gp::Int32>(toDimensionValueId(value)) + InFirstValue;
    }

    /// @brief Converts a dimension value to its 32-bit pipeline specialization constant word.
    /// @param[in] value Dimension value.
    /// @return Underlying integer encoded as `SpecializationKey`.
    [[nodiscard]] static constexpr rhi::shader::SpecializationKey toSpecializationValue(const ValueType value) noexcept
    {
        return static_cast<rhi::shader::SpecializationKey>(toDefineValue(value));
    }
};

/// @brief Compile-time sparse integer shader permutation dimension accepting an explicit set of discrete values.
/// @tparam InIsSpecialization When true, emits a pipeline specialization constant instead of a preprocessor define.
/// @tparam InValues Explicit list of allowed integer values.
template <bool InIsSpecialization, gp::Int32... InValues>
struct ShaderPermutationSparseInt
{
public:
    using ValueType = gp::Int32;

    static constexpr gp::UInt32 kPermutationCount = 0u;
    static constexpr gp::UInt32 kCompilePermutationCount = 1u;
    static constexpr gp::UInt32 kSpecializationCount = 0u;
    static constexpr gp::UInt32 kSpecializationVariantCount = 1u;
    static constexpr bool kIsMultiDimensional = false;
    static constexpr bool kIsSpecialization = InIsSpecialization;

    /// @brief Terminal overload invoked when a value is not present in the sparse value list.
    /// @param[in] value Unrecognized value.
    /// @return `0u`.
    [[nodiscard]] static constexpr gp::UInt32 toDimensionValueId(const ValueType value) noexcept
    {
        if !consteval
        {
            GP_CHECKF(false, "Unknown sparse integer shader permutation value %d.", value);
        }
        return 0u;
    }

    /// @brief Terminal overload invoked when an ID is out of range.
    /// @param[in] id Out-of-range ID.
    /// @return `0`.
    [[nodiscard]] static constexpr ValueType fromDimensionValueId(const gp::UInt32 id) noexcept
    {
        if !consteval
        {
            GP_CHECKF(false, "Invalid sparse integer shader permutation id %u.", id);
        }
        return 0;
    }
};

/// @brief Recursive specialization of `ShaderPermutationSparseInt` for non-empty value lists.
/// @tparam InIsSpecialization Specialization constant toggle.
/// @tparam InHeadValue First allowed integer value.
/// @tparam InTailValues Remaining allowed integer values.
template <bool InIsSpecialization, gp::Int32 InHeadValue, gp::Int32... InTailValues>
struct ShaderPermutationSparseInt<InIsSpecialization, InHeadValue, InTailValues...>
{
public:
    using ValueType = gp::Int32;
    using TailType = ShaderPermutationSparseInt<InIsSpecialization, InTailValues...>;

    static constexpr gp::UInt32 kPermutationCount = TailType::kPermutationCount + 1u;
    static constexpr gp::UInt32 kCompilePermutationCount = InIsSpecialization ? 1u : kPermutationCount;
    static constexpr gp::UInt32 kSpecializationCount = InIsSpecialization ? 1u : 0u;
    static constexpr gp::UInt32 kSpecializationVariantCount = InIsSpecialization ? kPermutationCount : 1u;
    static constexpr bool kIsMultiDimensional = false;
    static constexpr bool kIsSpecialization = InIsSpecialization;

    /// @brief Converts a discrete integer value to its dense ID in `[0, kPermutationCount)`.
    /// @param[in] value Value belonging to `InValues`.
    /// @return Dense zero-based dimension ID.
    [[nodiscard]] static constexpr gp::UInt32 toDimensionValueId(const ValueType value) noexcept
    {
        if (value == InHeadValue)
        {
            return kPermutationCount - 1u;
        }
        return TailType::toDimensionValueId(value);
    }

    /// @brief Reconstructs the discrete integer value from its dense ID.
    /// @param[in] id Dense dimension ID in `[0, kPermutationCount)`.
    /// @return Matching integer value from `InValues`.
    [[nodiscard]] static constexpr ValueType fromDimensionValueId(const gp::UInt32 id) noexcept
    {
        if (id == kPermutationCount - 1u)
        {
            return InHeadValue;
        }
        return TailType::fromDimensionValueId(id);
    }

    /// @brief Returns the preprocessor define value for `value`.
    /// @param[in] value Dimension value.
    /// @return Integer define value.
    [[nodiscard]] static constexpr gp::Int32 toDefineValue(const ValueType value) noexcept
    {
        return value;
    }

    /// @brief Returns the 32-bit pipeline specialization constant word for `value`.
    /// @param[in] value Dimension value.
    /// @return Integer encoded as `SpecializationKey`.
    [[nodiscard]] static constexpr rhi::shader::SpecializationKey toSpecializationValue(const ValueType value) noexcept
    {
        return static_cast<rhi::shader::SpecializationKey>(value);
    }
};

/// @brief Multi-dimensional compile-time shader permutation domain.
/// @details Composes arbitrary boolean, integer, sparse-integer, specialization, or nested domain dimensions into a
///          single strongly typed vector. Compile-time dimensions emit preprocessor defines (`collectDefines()`) and
///          index a dense `[0, kCompilePermutationCount)` table; specialization dimensions emit ordered 32-bit
///          pipeline specialization constants (`collectSpecializationConstants()`) matching Vulkan
///          `[[vk::constant_id(0)]] .. [[vk::constant_id(N-1)]]` and index `[0, kSpecializationVariantCount)`.
/// @tparam InDimensions Ordered list of permutation dimensions or nested `ShaderPermutationDomain` types.
template <typename... InDimensions>
class ShaderPermutationDomain
{
public:
    using ValueType = ShaderPermutationDomain<>;

    static constexpr bool kIsMultiDimensional = true;
    static constexpr bool kIsSpecialization = false;
    static constexpr gp::UInt32 kPermutationCount = 1u;
    static constexpr gp::UInt32 kCompilePermutationCount = 1u;
    static constexpr gp::UInt32 kSpecializationCount = 0u;
    static constexpr gp::UInt32 kSpecializationVariantCount = 1u;

    /// @brief Constructs the origin vector of an empty permutation domain.
    constexpr ShaderPermutationDomain() noexcept = default;

    /// @brief Constructs an empty domain from permutation ID `0`.
    /// @param[in] permutationId Must be `0u`.
    explicit constexpr ShaderPermutationDomain(const gp::UInt32 permutationId) noexcept
    {
        if !consteval
        {
            GP_CHECKF(permutationId == 0u, "Invalid permutation id %u for empty domain.", permutationId);
        }
    }

    /// @brief Reports a compile-time error when attempting to set a dimension absent from the domain.
    /// @tparam InDimensionToSet Missing dimension type.
    template <typename InDimensionToSet>
    constexpr void set(typename InDimensionToSet::ValueType) noexcept
    {
        static_assert(sizeof(typename InDimensionToSet::ValueType) == 0u, "Unknown shader permutation dimension.");
    }

    /// @brief Reports a compile-time error when attempting to read a dimension absent from the domain.
    /// @tparam InDimensionToGet Missing dimension type.
    /// @return Unreachable default value.
    template <typename InDimensionToGet>
    [[nodiscard]] constexpr typename InDimensionToGet::ValueType get() const noexcept
    {
        static_assert(sizeof(typename InDimensionToGet::ValueType) == 0u, "Unknown shader permutation dimension.");
        return typename InDimensionToGet::ValueType{};
    }

    /// @brief Returns the dense ID across all dimensions (`0u` for an empty domain).
    /// @return `0u`.
    [[nodiscard]] constexpr gp::UInt32 toPermutationId() const noexcept
    {
        return 0u;
    }

    /// @brief Static adapter matching scalar dimension interface so domains can be nested.
    /// @param[in] domain Domain vector.
    /// @return `0u`.
    [[nodiscard]] static constexpr gp::UInt32 toDimensionValueId(const ValueType& domain) noexcept
    {
        return domain.toPermutationId();
    }

    /// @brief Reconstructs an empty domain from ID `0u`.
    /// @param[in] permutationId Must be `0u`.
    /// @return Empty domain.
    [[nodiscard]] static constexpr ValueType fromDimensionValueId(const gp::UInt32 permutationId) noexcept
    {
        return ValueType(permutationId);
    }

    /// @brief Reconstructs an empty domain from permutation ID `0u`.
    /// @param[in] permutationId Must be `0u`.
    /// @return Empty domain.
    [[nodiscard]] static constexpr ValueType fromPermutationId(const gp::UInt32 permutationId) noexcept
    {
        return ValueType(permutationId);
    }

    /// @brief Returns the dense ID across compile-time define dimensions only (`0u` for empty domain).
    /// @return `0u`.
    [[nodiscard]] constexpr gp::UInt32 toCompilePermutationId() const noexcept
    {
        return 0u;
    }

    /// @brief Returns the dense ID across specialization dimensions only (`0u` for empty domain).
    /// @return `0u`.
    [[nodiscard]] constexpr gp::UInt32 toSpecializationId() const noexcept
    {
        return 0u;
    }

    /// @brief Appends preprocessor defines for compile-time dimensions (no-op for empty domain).
    /// @param[in,out] outDefines Destination define list.
    void collectDefines(gp::Vector<ShaderDefine>& outDefines) const noexcept
    {
        static_cast<void>(outDefines);
    }

    /// @brief Appends specialization constants in declaration order (no-op for empty domain).
    /// @param[in,out] outConstants Destination specialization constant list.
    void collectSpecializationConstants(rhi::shader::SpecializationContainer& outConstants) const noexcept
    {
        static_cast<void>(outConstants);
    }

    /// @brief Equality comparison for empty domains (always true).
    /// @param[in] rhs Domain to compare against.
    /// @return True.
    [[nodiscard]] constexpr bool operator==(const ValueType& rhs) const noexcept
    {
        static_cast<void>(rhs);
        return true;
    }
};

/// @brief Recursive specialization of `ShaderPermutationDomain` for one or more dimensions.
/// @tparam InHeadDimension First dimension (scalar or nested `ShaderPermutationDomain`).
/// @tparam InTailDimensions Remaining dimensions.
template <typename InHeadDimension, typename... InTailDimensions>
class ShaderPermutationDomain<InHeadDimension, InTailDimensions...>
{
public:
    using ValueType = ShaderPermutationDomain<InHeadDimension, InTailDimensions...>;
    using TailType = ShaderPermutationDomain<InTailDimensions...>;

    static constexpr bool kIsMultiDimensional = true;
    static constexpr bool kIsSpecialization = false;
    static constexpr gp::UInt32 kPermutationCount = InHeadDimension::kPermutationCount * TailType::kPermutationCount;
    static constexpr gp::UInt32 kCompilePermutationCount =
        InHeadDimension::kCompilePermutationCount * TailType::kCompilePermutationCount;
    static constexpr gp::UInt32 kSpecializationCount =
        InHeadDimension::kSpecializationCount + TailType::kSpecializationCount;
    static constexpr gp::UInt32 kSpecializationVariantCount =
        InHeadDimension::kSpecializationVariantCount * TailType::kSpecializationVariantCount;

    /// @brief Constructs the domain vector at its origin (`permutationId == 0`).
    constexpr ShaderPermutationDomain() noexcept
        : m_value(InHeadDimension::fromDimensionValueId(0u))
        , m_tail()
    {}

    /// @brief Reconstructs a domain vector from its dense permutation ID in `[0, kPermutationCount)`.
    /// @param[in] permutationId Dense permutation ID.
    explicit constexpr ShaderPermutationDomain(const gp::UInt32 permutationId) noexcept
        : m_value(InHeadDimension::fromDimensionValueId(permutationId % InHeadDimension::kPermutationCount))
        , m_tail(permutationId / InHeadDimension::kPermutationCount)
    {}

    /// @brief Sets the value of `InDimensionToSet` in this domain vector.
    /// @tparam InDimensionToSet Target dimension type present in this domain.
    /// @param[in] value Value to assign.
    template <typename InDimensionToSet>
    constexpr void set(const typename InDimensionToSet::ValueType value) noexcept
    {
        if constexpr (std::is_same_v<InHeadDimension, InDimensionToSet>)
        {
            m_value = value;
        }
        else
        {
            m_tail.template set<InDimensionToSet>(value);
        }
    }

    /// @brief Reads the value of `InDimensionToGet` from this domain vector.
    /// @tparam InDimensionToGet Target dimension type present in this domain.
    /// @return Current value of `InDimensionToGet`.
    template <typename InDimensionToGet>
    [[nodiscard]] constexpr const typename InDimensionToGet::ValueType& get() const noexcept
    {
        if constexpr (std::is_same_v<InHeadDimension, InDimensionToGet>)
        {
            return m_value;
        }
        else
        {
            return m_tail.template get<InDimensionToGet>();
        }
    }

    /// @brief Packs every dimension (compile-time and specialization) into a dense ID in `[0, kPermutationCount)`.
    /// @return Dense permutation ID.
    [[nodiscard]] constexpr gp::UInt32 toPermutationId() const noexcept
    {
        return InHeadDimension::toDimensionValueId(m_value) +
               InHeadDimension::kPermutationCount * m_tail.toPermutationId();
    }

    /// @brief Static adapter matching the scalar dimension interface so domains can be nested.
    /// @param[in] domain Domain vector.
    /// @return Dense permutation ID.
    [[nodiscard]] static constexpr gp::UInt32 toDimensionValueId(const ValueType& domain) noexcept
    {
        return domain.toPermutationId();
    }

    /// @brief Reconstructs a domain vector from its dense permutation ID.
    /// @param[in] permutationId Dense permutation ID in `[0, kPermutationCount)`.
    /// @return Reconstructed domain vector.
    [[nodiscard]] static constexpr ValueType fromDimensionValueId(const gp::UInt32 permutationId) noexcept
    {
        return ValueType(permutationId);
    }

    /// @brief Reconstructs a domain vector from its dense permutation ID.
    /// @param[in] permutationId Dense permutation ID in `[0, kPermutationCount)`.
    /// @return Reconstructed domain vector.
    [[nodiscard]] static constexpr ValueType fromPermutationId(const gp::UInt32 permutationId) noexcept
    {
        return ValueType(permutationId);
    }

    /// @brief Packs only compile-time define dimensions into a dense ID in `[0, kCompilePermutationCount)`.
    /// @return Dense compile-time permutation ID.
    [[nodiscard]] constexpr gp::UInt32 toCompilePermutationId() const noexcept
    {
        if constexpr (InHeadDimension::kIsMultiDimensional)
        {
            return m_value.toCompilePermutationId() +
                   InHeadDimension::kCompilePermutationCount * m_tail.toCompilePermutationId();
        }
        else if constexpr (InHeadDimension::kIsSpecialization)
        {
            return m_tail.toCompilePermutationId();
        }
        else
        {
            return InHeadDimension::toDimensionValueId(m_value) +
                   InHeadDimension::kPermutationCount * m_tail.toCompilePermutationId();
        }
    }

    /// @brief Packs only specialization dimensions into a dense ID in `[0, kSpecializationVariantCount)`.
    /// @return Dense specialization variant ID.
    [[nodiscard]] constexpr gp::UInt32 toSpecializationId() const noexcept
    {
        if constexpr (InHeadDimension::kIsMultiDimensional)
        {
            return m_value.toSpecializationId() +
                   InHeadDimension::kSpecializationVariantCount * m_tail.toSpecializationId();
        }
        else if constexpr (InHeadDimension::kIsSpecialization)
        {
            return InHeadDimension::toDimensionValueId(m_value) +
                   InHeadDimension::kPermutationCount * m_tail.toSpecializationId();
        }
        else
        {
            return m_tail.toSpecializationId();
        }
    }

    /// @brief Appends preprocessor defines for every compile-time dimension in declaration order.
    /// @param[in,out] outDefines Destination define list.
    void collectDefines(gp::Vector<ShaderDefine>& outDefines) const noexcept
    {
        if constexpr (InHeadDimension::kIsMultiDimensional)
        {
            m_value.collectDefines(outDefines);
        }
        else if constexpr (!InHeadDimension::kIsSpecialization)
        {
            outDefines.pushBack(ShaderDefine{ InHeadDimension::kDefineName, InHeadDimension::toDefineValue(m_value) });
        }
        m_tail.collectDefines(outDefines);
    }

    /// @brief Appends 32-bit pipeline specialization constants for every specialization dimension in declaration order.
    /// @details Entry `i` corresponds directly to Vulkan `[[vk::constant_id(i)]]`.
    /// @param[in,out] outConstants Destination specialization constant container.
    void collectSpecializationConstants(rhi::shader::SpecializationContainer& outConstants) const noexcept
    {
        if constexpr (InHeadDimension::kIsMultiDimensional)
        {
            m_value.collectSpecializationConstants(outConstants);
        }
        else if constexpr (InHeadDimension::kIsSpecialization)
        {
            outConstants.pushBack(InHeadDimension::toSpecializationValue(m_value));
        }
        m_tail.collectSpecializationConstants(outConstants);
    }

    /// @brief Memberwise equality comparison across all dimensions.
    /// @param[in] rhs Domain vector to compare against.
    /// @return True when every dimension holds an equal value.
    [[nodiscard]] constexpr bool operator==(const ValueType& rhs) const noexcept
    {
        return (m_value == rhs.m_value) && (m_tail == rhs.m_tail);
    }

private:
    typename InHeadDimension::ValueType m_value{};
    TailType m_tail{};
};

}   // namespace gp::rdg

/// @brief Declares a compile-time boolean shader permutation dimension emitting `#define DefineName 0|1`.
#define GP_SHADER_PERMUTATION_BOOL(ClassName, DefineName)                                                              \
    class ClassName final : public ::gp::rdg::ShaderPermutationBool<false>                                             \
    {                                                                                                                  \
    public:                                                                                                            \
        static constexpr const char* kDefineName = DefineName;                                                         \
    }

/// @brief Declares a compile-time integer shader permutation dimension in `[0, Count)`.
#define GP_SHADER_PERMUTATION_INT(ClassName, DefineName, Count)                                                        \
    class ClassName final : public ::gp::rdg::ShaderPermutationInt<::gp::Int32, (Count), 0, false>                     \
    {                                                                                                                  \
    public:                                                                                                            \
        static constexpr const char* kDefineName = DefineName;                                                         \
    }

/// @brief Declares a compile-time integer shader permutation dimension in `[FirstValue, FirstValue + Count)`.
#define GP_SHADER_PERMUTATION_RANGE_INT(ClassName, DefineName, FirstValue, Count)                                      \
    class ClassName final : public ::gp::rdg::ShaderPermutationInt<::gp::Int32, (Count), (FirstValue), false>          \
    {                                                                                                                  \
    public:                                                                                                            \
        static constexpr const char* kDefineName = DefineName;                                                         \
    }

/// @brief Declares a compile-time contiguous `enum class` shader permutation dimension (`EnumType::Count` entries).
#define GP_SHADER_PERMUTATION_ENUM_CLASS(ClassName, DefineName, EnumType)                                              \
    class ClassName final                                                                                              \
        : public ::gp::rdg::ShaderPermutationInt<EnumType, static_cast<::gp::Int32>(EnumType::Count), 0, false>        \
    {                                                                                                                  \
    public:                                                                                                            \
        static constexpr const char* kDefineName = DefineName;                                                         \
    }

/// @brief Declares a compile-time sparse integer shader permutation dimension with explicit allowed values.
#define GP_SHADER_PERMUTATION_SPARSE_INT(ClassName, DefineName, ...)                                                   \
    class ClassName final : public ::gp::rdg::ShaderPermutationSparseInt<false, __VA_ARGS__>                           \
    {                                                                                                                  \
    public:                                                                                                            \
        static constexpr const char* kDefineName = DefineName;                                                         \
    }

/// @brief Declares a boolean pipeline specialization constant dimension (`0u` or `1u`).
#define GP_SHADER_SPECIALIZATION_BOOL(ClassName)                                                                       \
    class ClassName final : public ::gp::rdg::ShaderPermutationBool<true>                                              \
    {}

/// @brief Declares an integer pipeline specialization constant dimension in `[0, Count)`.
#define GP_SHADER_SPECIALIZATION_INT(ClassName, Count)                                                                 \
    class ClassName final : public ::gp::rdg::ShaderPermutationInt<::gp::Int32, (Count), 0, true>                      \
    {}

/// @brief Declares an integer pipeline specialization constant dimension in `[FirstValue, FirstValue + Count)`.
#define GP_SHADER_SPECIALIZATION_RANGE_INT(ClassName, FirstValue, Count)                                               \
    class ClassName final : public ::gp::rdg::ShaderPermutationInt<::gp::Int32, (Count), (FirstValue), true>           \
    {}
