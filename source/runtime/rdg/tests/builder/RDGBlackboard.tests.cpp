// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "builder/RDGBlackboard.hpp"
#include "containers/maps/Map.hpp"
#include "containers/strings/String.hpp"   // IWYU pragma: keep
#include "core/RDGEnums.hpp"
#include "core/RDGHandle.hpp"
#include "core/RDGTypes.hpp"
#include "diagnostics/Assert.hpp"
#include "hashing/HashOf.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "RDGForward.hpp"
#include <cstdint>
#include <gtest/gtest.h>
#include <type_traits>
#include <utility>

namespace gp::rdg::tests
{

namespace
{

struct SceneTargetsBlackboard
{
    GP_RDG_BLACKBOARD_STRUCT(SceneTargetsBlackboard);

    RDGTextureHandle sceneDepth{};
    RDGTextureHandle sceneColorHDR{};
    RDGBufferHandle clusterLightGrid{};
    gp::UInt32 viewportWidth{ 0u };
    gp::UInt32 viewportHeight{ 0u };
};

struct ShadowCascadeBlackboard
{
    GP_RDG_BLACKBOARD_STRUCT(ShadowCascadeBlackboard);

    RDGTextureHandle shadowMap{};
    gp::UInt32 cascadeIndex{ 0u };
    gp::Float32 splitDepth{ 0.0f };
};

struct alignas(64) CacheAlignedBlackboard
{
    GP_RDG_BLACKBOARD_STRUCT(CacheAlignedBlackboard);

    gp::UInt64 frameIndex{ 0ULL };
    gp::UInt64 counter{ 0ULL };
};

struct UnannotatedPodStruct
{
    gp::UInt32 value{ 0u };
};

struct NonTrivialStringBlackboard
{
    GP_RDG_BLACKBOARD_STRUCT(NonTrivialStringBlackboard);

    gp::String name{};
};

struct VirtualBlackboard
{
    GP_RDG_BLACKBOARD_STRUCT(VirtualBlackboard);

    virtual ~VirtualBlackboard() = default;
    gp::UInt32 value{ 0u };
};

struct CustomDestructorBlackboard
{
    GP_RDG_BLACKBOARD_STRUCT(CustomDestructorBlackboard);

    ~CustomDestructorBlackboard() noexcept
    {
        value = 0u;
    }

    gp::UInt32 value{ 1u };
};

// Compile-time verification: valid POD structs pass, non-POD / virtual / unannotated types are rejected.
static_assert(IsRDGBlackboardStruct<SceneTargetsBlackboard>, "Valid POD blackboard struct must satisfy concept.");
static_assert(IsRDGBlackboardStruct<ShadowCascadeBlackboard>, "Valid POD blackboard struct must satisfy concept.");
static_assert(IsRDGBlackboardStruct<CacheAlignedBlackboard>, "Over-aligned POD struct must satisfy concept.");
static_assert(!IsRDGBlackboardStruct<UnannotatedPodStruct>, "Struct without GP_RDG_BLACKBOARD_STRUCT must fail.");
static_assert(!IsRDGBlackboardStruct<NonTrivialStringBlackboard>, "Non-trivially copyable struct must fail.");
static_assert(!IsRDGBlackboardStruct<VirtualBlackboard>, "Polymorphic struct with vtable must fail.");
static_assert(!IsRDGBlackboardStruct<CustomDestructorBlackboard>, "Non-trivially destructible struct must fail.");
static_assert(!IsRDGBlackboardStruct<const SceneTargetsBlackboard>, "Const-qualified struct must fail.");
static_assert(!IsRDGBlackboardStruct<SceneTargetsBlackboard&>, "Reference-qualified struct must fail.");
static_assert(
    SceneTargetsBlackboard::kBlackboardTypeId != ShadowCascadeBlackboard::kBlackboardTypeId,
    "Distinct blackboard struct names must produce distinct compile-time type IDs."
);

// Compile-time verification for 4-byte RDGHandle bit packing and tag safety.
static_assert(!std::is_same_v<RDGTextureHandle, RDGBufferHandle>, "Distinct RDG handle tags must be distinct types.");
static_assert(
    !std::is_convertible_v<RDGTextureHandle, RDGBufferHandle>, "Distinct RDG handle tags must not be convertible."
);

constexpr bool testConstexprRDGHandlePacking() noexcept
{
    const RDGTextureHandle invalid{};
    if (invalid.isValid() || static_cast<bool>(invalid))
    {
        return false;
    }

    const RDGTextureHandle minHandle = RDGTextureHandle::make(0u, 1u);
    if (!minHandle.isValid() || minHandle.getIndex() != 0u || minHandle.getGraphEpoch() != 1u)
    {
        return false;
    }

    const RDGTextureHandle maxHandle =
        RDGTextureHandle::make(RDGTextureHandle::kMaxIndex, RDGTextureHandle::kMaxGraphEpoch);
    if (!maxHandle.isValid() || maxHandle.getIndex() != RDGTextureHandle::kMaxIndex ||
        maxHandle.getGraphEpoch() != RDGTextureHandle::kMaxGraphEpoch)
    {
        return false;
    }

    if (advanceRDGGraphEpoch(0u) != 1u || advanceRDGGraphEpoch(1u) != 2u ||
        advanceRDGGraphEpoch(RDGTextureHandle::kMaxGraphEpoch) != 1u)
    {
        return false;
    }

    return minHandle.matchesEpoch(1u) && !minHandle.matchesEpoch(2u) && !invalid.matchesEpoch(1u);
}

static_assert(testConstexprRDGHandlePacking(), "RDGHandle constexpr packing or epoch validation failed.");

struct ScopedAssertCapture final
{
    static inline gp::UInt32 s_hitCount{ 0u };
    static inline gp::diagnostics::AssertKind s_lastKind{ gp::diagnostics::AssertKind::Check };

    gp::diagnostics::AssertHandlerFn m_previous{ nullptr };

    ScopedAssertCapture() noexcept
    {
        s_hitCount = 0u;
        s_lastKind = gp::diagnostics::AssertKind::Check;
        m_previous = gp::diagnostics::setAssertHandler(&ScopedAssertCapture::handleAssert);
    }

    ~ScopedAssertCapture() noexcept
    {
        static_cast<void>(gp::diagnostics::setAssertHandler(m_previous));
    }

    static gp::diagnostics::AssertAction handleAssert(const gp::diagnostics::AssertContext& context) noexcept
    {
        ++s_hitCount;
        s_lastKind = context.kind;
        return gp::diagnostics::AssertAction::Continue;
    }
};

}   // namespace

TEST(RDGBlackboardTest, UninitializedRejectsCreateAndLookup)
{
    RDGBlackboard blackboard;

    EXPECT_FALSE(blackboard.isInitialized());
    EXPECT_EQ(blackboard.getEntryCount(), 0u);
    EXPECT_EQ(blackboard.tryCreate<SceneTargetsBlackboard>(), nullptr);
    EXPECT_EQ(blackboard.tryGet<SceneTargetsBlackboard>(), nullptr);
    EXPECT_FALSE(blackboard.has<SceneTargetsBlackboard>());
}

TEST(RDGBlackboardTest, CreateGetAndDuplicateRejection)
{
    alignas(64) gp::Byte arenaStorage[8192]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGBlackboardTest");

    RDGBlackboard blackboard(arena);
    ASSERT_TRUE(blackboard.isInitialized());

    const RDGTextureHandle depthHandle = RDGTextureHandle::make(7u, 1u);
    const RDGTextureHandle colorHandle = RDGTextureHandle::make(12u, 1u);

    SceneTargetsBlackboard& targets = blackboard.create<SceneTargetsBlackboard>();
    targets.sceneDepth = depthHandle;
    targets.sceneColorHDR = colorHandle;
    targets.viewportWidth = 1920u;
    targets.viewportHeight = 1080u;

    EXPECT_TRUE(blackboard.has<SceneTargetsBlackboard>());
    EXPECT_EQ(blackboard.getEntryCount(), 1u);
    EXPECT_EQ(blackboard.tryCreate<SceneTargetsBlackboard>(), nullptr);

    const RDGBlackboard& constBlackboard = blackboard;
    ASSERT_NE(constBlackboard.tryGet<SceneTargetsBlackboard>(), nullptr);
    const SceneTargetsBlackboard& fetched = constBlackboard.get<SceneTargetsBlackboard>();
    EXPECT_EQ(fetched.sceneDepth, depthHandle);
    EXPECT_EQ(fetched.sceneColorHDR, colorHandle);
    EXPECT_EQ(fetched.viewportWidth, 1920u);
    EXPECT_EQ(fetched.viewportHeight, 1080u);
    EXPECT_EQ(constBlackboard.tryGet<ShadowCascadeBlackboard>(), nullptr);
}

TEST(RDGBlackboardTest, MultiViewIsolationAndGlobalCoexistence)
{
    alignas(64) gp::Byte arenaStorage[8192]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGBlackboardMultiView");

    RDGBlackboard blackboard(arena);

    // Register global entry plus four independent per-view entries of the same struct type.
    ShadowCascadeBlackboard& globalEntry = blackboard.create<ShadowCascadeBlackboard>();
    globalEntry.cascadeIndex = 99u;
    globalEntry.splitDepth = 500.0f;

    for (gp::UInt32 viewIdx = 0u; viewIdx < 4u; ++viewIdx)
    {
        ShadowCascadeBlackboard& viewEntry = blackboard.createForView<ShadowCascadeBlackboard>(viewIdx);
        viewEntry.shadowMap = RDGTextureHandle::make(100u + viewIdx, 3u);
        viewEntry.cascadeIndex = viewIdx;
        viewEntry.splitDepth = static_cast<gp::Float32>((viewIdx + 1u) * 25u);
    }

    EXPECT_EQ(blackboard.getEntryCount(), 5u);
    EXPECT_TRUE(blackboard.has<ShadowCascadeBlackboard>());
    EXPECT_EQ(blackboard.get<ShadowCascadeBlackboard>().cascadeIndex, 99u);
    EXPECT_FLOAT_EQ(blackboard.get<ShadowCascadeBlackboard>().splitDepth, 500.0f);

    for (gp::UInt32 viewIdx = 0u; viewIdx < 4u; ++viewIdx)
    {
        ASSERT_TRUE(blackboard.hasForView<ShadowCascadeBlackboard>(viewIdx));
        const ShadowCascadeBlackboard& viewEntry = blackboard.getForView<ShadowCascadeBlackboard>(viewIdx);
        EXPECT_EQ(viewEntry.shadowMap, RDGTextureHandle::make(100u + viewIdx, 3u));
        EXPECT_EQ(viewEntry.cascadeIndex, viewIdx);
        EXPECT_FLOAT_EQ(viewEntry.splitDepth, static_cast<gp::Float32>((viewIdx + 1u) * 25u));
    }

    EXPECT_FALSE(blackboard.hasForView<ShadowCascadeBlackboard>(4u));
    EXPECT_EQ(blackboard.tryGetForView<ShadowCascadeBlackboard>(4u), nullptr);
    EXPECT_EQ(blackboard.tryCreateForView<ShadowCascadeBlackboard>(2u), nullptr);
}

TEST(RDGBlackboardTest, ZeroHeapAllocationsAlignmentAndArenaGrowth)
{
    alignas(64) gp::Byte arenaStorage[16384]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGBlackboardZeroHeap");

    // Start with a tiny initial capacity (2) so registering 12 view entries forces entry-table growth inside arena.
    RDGBlackboard blackboard(arena, 2u);
    EXPECT_EQ(blackboard.getEntryCapacity(), 2u);
    EXPECT_GT(arena.getUsedBytes(), 0u);

    CacheAlignedBlackboard& aligned = blackboard.create<CacheAlignedBlackboard>();
    aligned.frameIndex = 42ULL;
    aligned.counter = 7ULL;
    EXPECT_TRUE(arena.owns(&aligned));
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(&aligned) % 64u, 0u);

    for (gp::UInt32 viewIdx = 0u; viewIdx < 12u; ++viewIdx)
    {
        ShadowCascadeBlackboard* const entry = blackboard.tryCreateForView<ShadowCascadeBlackboard>(viewIdx);
        ASSERT_NE(entry, nullptr);
        EXPECT_TRUE(arena.owns(entry));
        entry->cascadeIndex = viewIdx;
    }

    EXPECT_EQ(blackboard.getEntryCount(), 13u);
    EXPECT_GE(blackboard.getEntryCapacity(), 13u);
    EXPECT_EQ(blackboard.get<CacheAlignedBlackboard>().frameIndex, 42ULL);

    for (gp::UInt32 viewIdx = 0u; viewIdx < 12u; ++viewIdx)
    {
        ASSERT_NE(blackboard.tryGetForView<ShadowCascadeBlackboard>(viewIdx), nullptr);
        EXPECT_EQ(blackboard.getForView<ShadowCascadeBlackboard>(viewIdx).cascadeIndex, viewIdx);
    }

    // Clear resets count without touching arena; re-initializing after arena reset reclaims all memory.
    blackboard.clear();
    EXPECT_EQ(blackboard.getEntryCount(), 0u);
    EXPECT_FALSE(blackboard.has<CacheAlignedBlackboard>());

    arena.reset();
    blackboard.initialize(arena, 4u);
    EXPECT_EQ(blackboard.getEntryCount(), 0u);
    EXPECT_TRUE(arena.owns(&blackboard.create<SceneTargetsBlackboard>()));

    // Verify graceful nullptr when a tiny arena is exhausted.
    alignas(64) gp::Byte tinyStorage[64]{};
    gp::memory::LinearAllocator tinyArena(tinyStorage, sizeof(tinyStorage), "RDGBlackboardTiny");
    RDGBlackboard tinyBlackboard(tinyArena, 1u);
    EXPECT_EQ(tinyBlackboard.tryCreate<CacheAlignedBlackboard>(), nullptr);
}

TEST(RDGBlackboardTest, MoveSemanticsTransferState)
{
    alignas(64) gp::Byte arenaStorage[4096]{};
    gp::memory::LinearAllocator arena(arenaStorage, sizeof(arenaStorage), "RDGBlackboardMove");

    RDGBlackboard source(arena);
    source.create<SceneTargetsBlackboard>().viewportWidth = 2560u;

    RDGBlackboard moved(std::move(source));
    EXPECT_FALSE(source.isInitialized());
    EXPECT_EQ(source.getEntryCount(), 0u);
    EXPECT_TRUE(moved.isInitialized());
    ASSERT_TRUE(moved.has<SceneTargetsBlackboard>());
    EXPECT_EQ(moved.get<SceneTargetsBlackboard>().viewportWidth, 2560u);
}

TEST(RDGBlackboardHandleTest, StaleEpochTriggersValidationCheckAndHashingWorks)
{
    const gp::UInt16 frame1Epoch = advanceRDGGraphEpoch(0u);
    const gp::UInt16 frame2Epoch = advanceRDGGraphEpoch(frame1Epoch);

    const RDGTextureHandle frame1Tex = RDGTextureHandle::make(5u, frame1Epoch);
    const RDGTextureHandle frame2Tex = RDGTextureHandle::make(5u, frame2Epoch);

    EXPECT_NE(frame1Tex, frame2Tex);
    EXPECT_EQ(frame1Tex.getIndex(), 5u);
    EXPECT_EQ(frame1Tex.getGraphEpoch(), frame1Epoch);
    EXPECT_EQ(frame2Tex.getGraphEpoch(), frame2Epoch);

    // Map key hashing works cleanly across epochs.
    gp::Map<RDGTextureHandle, gp::UInt32> handleMap;
    handleMap.insert(frame1Tex, 100u);
    handleMap.insert(frame2Tex, 200u);
    const auto it1 = handleMap.find(frame1Tex);
    const auto it2 = handleMap.find(frame2Tex);
    ASSERT_NE(it1, handleMap.end());
    ASSERT_NE(it2, handleMap.end());
    EXPECT_EQ(it1->second, 100u);
    EXPECT_EQ(it2->second, 200u);
    EXPECT_NE(gp::hashing::hashOf(frame1Tex), gp::hashing::hashOf(frame2Tex));

    // Intercept GP_CHECKF to verify stale Frame N-1 handle asserts cleanly under validation.
    {
        ScopedAssertCapture capture;

        EXPECT_TRUE(validateRDGHandleEpoch(frame2Tex, frame2Epoch));
        EXPECT_EQ(ScopedAssertCapture::s_hitCount, 0u);

        EXPECT_FALSE(validateRDGHandleEpoch(frame1Tex, frame2Epoch));
#if GP_ENABLE_RDG_VALIDATION && GP_DO_CHECK
        EXPECT_EQ(ScopedAssertCapture::s_hitCount, 1u);
        EXPECT_EQ(ScopedAssertCapture::s_lastKind, gp::diagnostics::AssertKind::Check);
#endif

        EXPECT_FALSE(validateRDGHandleEpoch(RDGTextureHandle::invalid(), frame2Epoch));
#if GP_ENABLE_RDG_VALIDATION && GP_DO_CHECK
        EXPECT_EQ(ScopedAssertCapture::s_hitCount, 2u);
#endif
    }
}

TEST(RDGBlackboardEnumsAndTypesTest, FlagsStringViewsAndCompileResult)
{
    const RDGPassFlags flags = RDGPassFlags::Raster | RDGPassFlags::ParallelRecord | RDGPassFlags::NeverCull;
    EXPECT_NE(flags & RDGPassFlags::Raster, RDGPassFlags::None);
    EXPECT_NE(flags & RDGPassFlags::ParallelRecord, RDGPassFlags::None);
    EXPECT_EQ(flags & RDGPassFlags::AsyncCompute, RDGPassFlags::None);

    const RDGEdgeFlags edgeFlags = RDGEdgeFlags::DiscardBefore | RDGEdgeFlags::RenderTarget;
    EXPECT_NE(edgeFlags & RDGEdgeFlags::DiscardBefore, RDGEdgeFlags::None);
    EXPECT_EQ(edgeFlags & RDGEdgeFlags::IndirectArgs, RDGEdgeFlags::None);

    EXPECT_EQ(toStringView(RDGResourceLifetime::Transient), gp::StringView("Transient"));
    EXPECT_EQ(toStringView(RDGResourceKind::AccelStruct), gp::StringView("AccelStruct"));
    EXPECT_EQ(toStringView(RDGCompileStatus::CycleDetected), gp::StringView("CycleDetected"));

    RDGCompileResult result{};
    EXPECT_TRUE(result.isSuccess());
    result.status = RDGCompileStatus::Success;
    EXPECT_TRUE(result.isSuccess());
    result.status = RDGCompileStatus::CycleDetected;
    EXPECT_FALSE(result.isSuccess());

    const RDGResourceAccessEdge defaultEdge{};
    EXPECT_TRUE(defaultEdge.subresource.isWholeResource());
    EXPECT_EQ(defaultEdge.access, rhi::sync::ResourceAccess::Unknown);
}

}   // namespace gp::rdg::tests
