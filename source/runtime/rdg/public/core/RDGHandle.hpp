// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Memory.hpp"
#include "containers/handles/Handle.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "diagnostics/Assert.hpp"          // IWYU pragma: keep
#include "hashing/HashMix.hpp"
#include "RDGBase.hpp"
#include "RDGForward.hpp"   // IWYU pragma: export
#include <compare>

namespace gp::rdg
{

/// @brief Compact 4-byte frame-local RDG handle packing a 20-bit node index and a 12-bit graph epoch.
/// @details Valid strictly for the duration of a single `RDGBuilder` frame graph. The upper 12 bits store the owning
///          graph's monotonically incremented `graphEpoch` (`[1 .. kMaxGraphEpoch]`), allowing `RDGBuilder` and
///          `RDGPassBuilder` to reject stale handles carried over from previous frames in O(1) time without widening
///          handle storage beyond 4 bytes.
/// @tparam InTag Empty phantom tag distinguishing texture, buffer, view, pass, and acceleration structure handles.
template <typename InTag>
struct RDGHandle
{
    /// @brief Phantom domain tag differentiating this handle specialization from other RDG handle types.
    using TagType = InTag;

    /// @brief Sentinel raw bit pattern denoting an invalid or default-constructed RDG handle.
    static constexpr gp::UInt32 kInvalidRaw = 0xFFFFFFFFu;

    /// @brief Number of low bits dedicated to the per-frame resource/pass index.
    static constexpr gp::UInt32 kIndexBits = 20u;

    /// @brief Bitmask extracting the 20-bit node index from `raw`.
    static constexpr gp::UInt32 kIndexMask = 0x000FFFFFu;

    /// @brief Maximum valid node index (`1,048,574`), reserving `0x000FFFFFu` for `kInvalidRaw`.
    static constexpr gp::UInt32 kMaxIndex = 0x000FFFFEu;

    /// @brief Number of high bits dedicated to the frame graph epoch counter.
    static constexpr gp::UInt32 kEpochBits = 12u;

    /// @brief Bitmask covering the 12-bit graph epoch field.
    static constexpr gp::UInt16 kEpochMask = 0x0FFFu;

    /// @brief Maximum valid active graph epoch (`4,094`), reserving `0x0FFFu` for `kInvalidRaw` and `0` for
    /// uninitialized.
    static constexpr gp::UInt16 kMaxGraphEpoch = 0x0FFEu;

    /// @brief Packed 32-bit representation: `[31:20] = graphEpoch`, `[19:0] = index`.
    gp::UInt32 raw{ kInvalidRaw };

public:
    /// @brief Returns the canonical invalid handle for this tag type.
    /// @return Default-constructed invalid `RDGHandle`.
    [[nodiscard]] static constexpr RDGHandle invalid() noexcept
    {
        return RDGHandle{};
    }

    /// @brief Packs `index` and `graphEpoch` into a validated 4-byte `RDGHandle`.
    /// @note Triggers `GP_CHECK` in checked builds if `index > kMaxIndex` or `graphEpoch` is out of `[1,
    /// kMaxGraphEpoch]`.
    /// @param[in] index Zero-based node index in `[0, kMaxIndex]`.
    /// @param[in] graphEpoch Active frame graph epoch in `[1, kMaxGraphEpoch]`.
    /// @return Packed valid `RDGHandle`, or `invalid()` if inputs exceed representable bounds.
    [[nodiscard]] static constexpr RDGHandle make(const gp::UInt32 index, const gp::UInt16 graphEpoch) noexcept
    {
        if (index > kMaxIndex || graphEpoch == 0u || graphEpoch > kMaxGraphEpoch) [[unlikely]]
        {
            if !consteval
            {
                GP_CHECKF(
                    false,
                    "RDGHandle::make() out of bounds: index=%u (max=%u), epoch=%u (max=%u).",
                    index,
                    kMaxIndex,
                    static_cast<gp::UInt32>(graphEpoch),
                    static_cast<gp::UInt32>(kMaxGraphEpoch)
                );
            }
            return invalid();
        }

        return RDGHandle{ (static_cast<gp::UInt32>(graphEpoch) << kIndexBits) | (index & kIndexMask) };
    }

    /// @brief Checks whether this handle holds a non-sentinel bit pattern.
    /// @return True if `raw != kInvalidRaw`, false otherwise.
    [[nodiscard]] constexpr bool isValid() const noexcept
    {
        return raw != kInvalidRaw;
    }

    /// @brief Explicit boolean conversion testing structural handle validity.
    /// @return True if `isValid()` is true, false otherwise.
    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return isValid();
    }

    /// @brief Extracts the 20-bit node index stored in the low bits of `raw`.
    /// @return Zero-based node index (`kIndexMask` when invalid).
    [[nodiscard]] constexpr gp::UInt32 getIndex() const noexcept
    {
        return raw & kIndexMask;
    }

    /// @brief Extracts the 12-bit frame graph epoch stored in the high bits of `raw`.
    /// @return Graph epoch value (`kEpochMask` when invalid).
    [[nodiscard]] constexpr gp::UInt16 getGraphEpoch() const noexcept
    {
        return static_cast<gp::UInt16>(raw >> kIndexBits);
    }

    /// @brief Checks whether this handle is structurally valid and belongs to `expectedEpoch`.
    /// @param[in] expectedEpoch Active frame graph epoch to match against.
    /// @return True if `isValid()` and `getGraphEpoch() == expectedEpoch`, false otherwise.
    [[nodiscard]] constexpr bool matchesEpoch(const gp::UInt16 expectedEpoch) const noexcept
    {
        return isValid() && expectedEpoch != 0u && getGraphEpoch() == expectedEpoch;
    }

    /// @brief Resets this handle to `kInvalidRaw`.
    constexpr void invalidate() noexcept
    {
        raw = kInvalidRaw;
    }

    /// @brief Computes an avalanche-mixed 64-bit hash over `raw`.
    /// @return 64-bit hash suitable for `gp::Map`, `gp::Set`, and `gp::hashing::hashOf()`.
    [[nodiscard]] constexpr gp::UInt64 hash() const noexcept
    {
        return gp::hashing::avalancheMix64(static_cast<gp::UInt64>(raw));
    }

    /// @brief Streams `raw` into any `gp::hashing` streaming accumulator.
    /// @tparam InHasher Concrete streaming hasher type.
    /// @param[in,out] hasher Target accumulator.
    template <typename InHasher>
    constexpr void hashAppend(InHasher& hasher) const noexcept
    {
        hasher.append(raw);
    }

    /// @brief Compares two handles for exact raw bit equality.
    /// @param[in] rhs Right-hand handle.
    /// @return True if both handles encode the same index and graph epoch, false otherwise.
    [[nodiscard]] constexpr bool operator==(const RDGHandle& rhs) const noexcept = default;

    /// @brief Three-way comparison ordering handles by their packed `raw` bit representation.
    /// @param[in] rhs Right-hand handle.
    /// @return `std::strong_ordering` result.
    [[nodiscard]] constexpr std::strong_ordering operator<=>(const RDGHandle& rhs) const noexcept = default;
};

/// @brief Advances a 12-bit RDG graph epoch counter within `[1, RDGHandle<TextureTag>::kMaxGraphEpoch]`.
/// @details Skips `0` and `0xFFF` on wraparound so every active frame epoch is distinct from both zero-initialized
/// state
///          and `kInvalidRaw`.
/// @param[in] currentEpoch Previous frame's graph epoch (`0` before the first frame).
/// @return Next valid non-zero graph epoch in `[1, 0xFFE]`.
[[nodiscard]] constexpr gp::UInt16 advanceRDGGraphEpoch(const gp::UInt16 currentEpoch) noexcept
{
    if (currentEpoch == 0u || currentEpoch >= RDGHandle<TextureTag>::kMaxGraphEpoch)
    {
        return 1u;
    }
    return static_cast<gp::UInt16>(currentEpoch + 1u);
}

/// @brief Validates that `handle` is live and matches `expectedEpoch`, asserting in validation-enabled builds.
/// @details Enforces the frame-epoch safety invariant: passing a Frame `N-1` handle into Frame `N`'s graph fails
///          immediately via `GP_CHECKF` when `GP_ENABLE_RDG_VALIDATION` is active, and returns `false` in all builds.
/// @tparam InTag Phantom handle tag type.
/// @param[in] handle Frame-local RDG handle to check.
/// @param[in] expectedEpoch Active `RDGBuilder` graph epoch.
/// @return True if `handle.matchesEpoch(expectedEpoch)` holds, false otherwise.
template <typename InTag>
[[nodiscard]] GP_FORCEINLINE_HINT bool
    validateRDGHandleEpoch(const RDGHandle<InTag> handle, const gp::UInt16 expectedEpoch) noexcept
{
    const bool isMatching = handle.matchesEpoch(expectedEpoch);
#if GP_ENABLE_RDG_VALIDATION
    GP_CHECKF(
        isMatching,
        "Stale or invalid RDGHandle detected: handleIndex=%u, handleEpoch=%u, activeEpoch=%u.",
        handle.getIndex(),
        static_cast<gp::UInt32>(handle.getGraphEpoch()),
        static_cast<gp::UInt32>(expectedEpoch)
    );
#endif
    return isMatching;
}

/// @section Frame-Local RDG Handle Tags

/// @brief Phantom tag for virtual frame-local RDG texture handles (`RDGTextureHandle`).
struct TextureTag
{};

/// @brief Phantom tag for virtual frame-local RDG buffer handles (`RDGBufferHandle`).
struct BufferTag
{};

/// @brief Phantom tag for virtual frame-local RDG shader resource view handles (`RDGSRVHandle`).
struct SRVTag
{};

/// @brief Phantom tag for virtual frame-local RDG unordered access view handles (`RDGUAVHandle`).
struct UAVTag
{};

/// @brief Phantom tag for frame-local RDG pass handles (`RDGPassHandle`).
struct PassTag
{};

/// @brief Phantom tag for virtual frame-local RDG ray-tracing acceleration structure handles (`RDGAccelStructHandle`).
struct AccelStructTag
{};

/// @section Persistent Generational RDG Handle Tags (8-byte `gp::Handle<InTag>`)

/// @brief Phantom tag for persistent pooled texture handles (`RDGPooledTextureHandle`).
struct PooledTextureTag
{};

/// @brief Phantom tag for persistent pooled buffer handles (`RDGPooledBufferHandle`).
struct PooledBufferTag
{};

/// @brief Phantom tag for persistent runtime shader registry handles (`ShaderAssetHandle`).
struct ShaderAssetTag
{};

/// @brief Phantom tag for persistent runtime shader permutation set handles (`ShaderPermutationSetHandle`).
struct ShaderPermutationSetTag
{};

/// @brief Phantom tag for persistent runtime pipeline state cache handles (`PipelineHandle`).
struct PipelineTag
{};

static_assert(sizeof(RDGTextureHandle) == 4u, "RDGHandle must be exactly 4 bytes.");
static_assert(alignof(RDGTextureHandle) == 4u, "RDGHandle must be 4-byte aligned.");
static_assert(gp::concepts::IsTriviallyCopyable<RDGTextureHandle>, "RDGHandle must be trivially copyable.");
static_assert(gp::concepts::IsStandardLayout<RDGTextureHandle>, "RDGHandle must have standard layout.");
static_assert(gp::concepts::IsRelocatable<RDGTextureHandle>, "RDGHandle must be bitwise relocatable.");

static_assert(sizeof(RDGPooledTextureHandle) == 8u, "Persistent RDG handle must be exactly 8 bytes.");
static_assert(sizeof(ShaderAssetHandle) == 8u, "ShaderAssetHandle must be exactly 8 bytes.");
static_assert(sizeof(PipelineHandle) == 8u, "PipelineHandle must be exactly 8 bytes.");

}   // namespace gp::rdg
