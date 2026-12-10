// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "core/RDGTypes.hpp"
#include "CoreMinimal.hpp"
#include "diagnostics/Assert.hpp"   // IWYU pragma: keep
#include "hashing/Fnv1a.hpp"        // IWYU pragma: keep
#include "memory/allocators/IAllocator.hpp"
#include "memory/Memory.hpp"
#include "RDGBase.hpp"      // IWYU pragma: keep
#include "RDGForward.hpp"   // IWYU pragma: export
#include <new>              // IWYU pragma: keep
#include <type_traits>      // IWYU pragma: keep
#include <utility>

/// @brief Declares compile-time RTTI-free blackboard identity metadata inside a POD blackboard struct.
/// @details Computes a deterministic 64-bit FNV-1a type identifier from `StructName` at compile time so blackboard
///          lookups work identically across dynamically reloaded module DLL boundaries with zero C++ RTTI (`/GR-`).
/// @param StructName Unqualified name of the enclosing blackboard struct.
#define GP_RDG_BLACKBOARD_STRUCT(StructName)                                                                           \
    static constexpr gp::UInt64 kBlackboardTypeId = gp::hashing::Fnv1a64::hash(#StructName);                           \
    static constexpr const char* kBlackboardTypeName = #StructName

namespace gp::rdg
{

/// @brief Concept constraining types eligible for storage inside `RDGBlackboard`.
/// @details Enforces cross-DLL ABI safety and zero-destructor frame-arena lifetimes: every blackboard struct must be
///          trivially copyable, standard layout, trivially destructible (no vtables, no heap-owning containers, no
///          destructors), and annotated with `GP_RDG_BLACKBOARD_STRUCT(StructName)`.
/// @tparam InT Candidate blackboard payload type.
template <typename InT>
concept IsRDGBlackboardStruct =
    !gp::concepts::IsConst<InT> && !gp::concepts::IsReference<InT> && gp::concepts::IsTriviallyCopyable<InT> &&
    gp::concepts::IsStandardLayout<InT> && gp::concepts::IsTriviallyDestructible<InT> && requires {
        {
            InT::kBlackboardTypeId
        } -> gp::concepts::IsConvertibleTo<gp::UInt64>;
        {
            InT::kBlackboardTypeName
        } -> gp::concepts::IsConvertibleTo<const char*>;
    };

/// @brief RTTI-free, frame-arena-allocated POD blackboard for decoupling RDG render features and multi-view passes.
/// @details Allocates both its internal entry table and every registered POD payload exclusively out of the active
///          frame's `gp::memory::IAllocator` arena (`LinearAllocator` / `PagedLinearAllocator`). Entries are keyed by
///          `(kBlackboardTypeId, viewId)`, enabling both frame-global entries (`kGlobalViewId`) and isolated per-view
///          entries (`createForView<T>(viewId)`) for shadow cascades, reflections, and split-screen views.
///          Because all payloads are trivially destructible POD structs, frame teardown requires zero destructors and
///          zero cross-DLL heap frees.
/// @note Not thread-safe; populated during the single-threaded RDG Setup phase and read-only during Compile/Execute.
class RDGBlackboard final
{
private:
    /// @brief Flat index record mapping `(typeId, viewId)` to an arena-allocated POD payload.
    struct Entry final
    {
        gp::UInt64 typeId{ 0ULL };
        RDGViewId viewId{ kGlobalViewId };
        gp::UInt32 sizeInBytes{ 0u };
        void* payload{ nullptr };
        const char* typeName{ nullptr };
    };

    static constexpr gp::UInt32 kDefaultInitialEntryCapacity = 32u;

public:
    /// @brief Default-constructs an unbound blackboard with zero allocations.
    constexpr RDGBlackboard() noexcept = default;

    /// @brief Constructs a blackboard bound immediately to `frameArena`.
    /// @param[in,out] frameArena Per-frame arena allocator backing all blackboard entries and payloads.
    /// @param[in] initialEntryCapacity Initial flat entry table capacity (pre-allocated lazily on first create if `0`).
    explicit RDGBlackboard(
        gp::memory::IAllocator& frameArena, const gp::UInt32 initialEntryCapacity = kDefaultInitialEntryCapacity
    ) noexcept
    {
        initialize(frameArena, initialEntryCapacity);
    }

    RDGBlackboard(const RDGBlackboard&) = delete;
    RDGBlackboard& operator=(const RDGBlackboard&) = delete;

    /// @brief Move constructor transferring non-owning arena pointers and entry table state.
    /// @param[in,out] other Source blackboard left unbound and empty.
    constexpr RDGBlackboard(RDGBlackboard&& other) noexcept
        : m_frameArena(other.m_frameArena)
        , m_entries(other.m_entries)
        , m_entryCount(other.m_entryCount)
        , m_entryCapacity(other.m_entryCapacity)
    {
        other.m_frameArena = nullptr;
        other.m_entries = nullptr;
        other.m_entryCount = 0u;
        other.m_entryCapacity = 0u;
    }

    /// @brief Move assignment operator transferring non-owning arena pointers and entry table state.
    /// @param[in,out] other Source blackboard left unbound and empty.
    /// @return Reference to `*this`.
    constexpr RDGBlackboard& operator=(RDGBlackboard&& other) noexcept
    {
        if (this != &other)
        {
            m_frameArena = other.m_frameArena;
            m_entries = other.m_entries;
            m_entryCount = other.m_entryCount;
            m_entryCapacity = other.m_entryCapacity;

            other.m_frameArena = nullptr;
            other.m_entries = nullptr;
            other.m_entryCount = 0u;
            other.m_entryCapacity = 0u;
        }
        return *this;
    }

    /// @brief Destructor (no-op; all payloads are trivially destructible and reclaimed when `frameArena` resets).
    constexpr ~RDGBlackboard() noexcept = default;

public:
    /// @brief Binds this blackboard to a fresh per-frame `frameArena` and clears any previous frame's entries.
    /// @param[in,out] frameArena Active frame's linear or paged-linear arena allocator.
    /// @param[in] initialEntryCapacity Optional initial flat table capacity pre-allocated from `frameArena`.
    void initialize(
        gp::memory::IAllocator& frameArena, const gp::UInt32 initialEntryCapacity = kDefaultInitialEntryCapacity
    ) noexcept
    {
        m_frameArena = &frameArena;
        m_entries = nullptr;
        m_entryCount = 0u;
        m_entryCapacity = 0u;

        if (initialEntryCapacity > 0u)
        {
            static_cast<void>(growEntryTable(initialEntryCapacity));
        }
    }

    /// @brief Clears all entry bindings and detaches from the current frame arena without invoking heap frees.
    constexpr void reset() noexcept
    {
        m_frameArena = nullptr;
        m_entries = nullptr;
        m_entryCount = 0u;
        m_entryCapacity = 0u;
    }

    /// @brief Clears registered entries while keeping the currently allocated entry table inside `m_frameArena`.
    constexpr void clear() noexcept
    {
        m_entryCount = 0u;
    }

public:
    /// @section Frame-Global Blackboard Access (`viewId == kGlobalViewId`)

    /// @brief Allocates and constructs a frame-global `InT` entry in `m_frameArena` without asserting on failure.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @tparam InArgs Constructor arguments forwarded to `InT`.
    /// @param[in,out] args Constructor arguments used to initialize the entry.
    /// @return Pointer to the created entry, or `nullptr` if uninitialized, duplicate, or out of arena memory.
    template <typename InT, typename... InArgs>
    [[nodiscard]] InT* tryCreate(InArgs&&... args) noexcept
    {
        return tryCreateForView<InT>(kGlobalViewId, std::forward<InArgs>(args)...);
    }

    /// @brief Allocates and constructs a frame-global `InT` entry in `m_frameArena`, asserting on duplicate or OOM.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @tparam InArgs Constructor arguments forwarded to `InT`.
    /// @param[in,out] args Constructor arguments used to initialize the entry.
    /// @return Mutable reference to the newly created entry.
    template <typename InT, typename... InArgs>
    [[nodiscard]] InT& create(InArgs&&... args) noexcept
    {
        return createForView<InT>(kGlobalViewId, std::forward<InArgs>(args)...);
    }

    /// @brief Looks up a mutable frame-global `InT` entry, returning `nullptr` if absent.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @return Pointer to the entry, or `nullptr` if not registered.
    template <typename InT>
    [[nodiscard]] InT* tryGet() noexcept
    {
        return tryGetForView<InT>(kGlobalViewId);
    }

    /// @brief Looks up a const frame-global `InT` entry, returning `nullptr` if absent.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @return Const pointer to the entry, or `nullptr` if not registered.
    template <typename InT>
    [[nodiscard]] const InT* tryGet() const noexcept
    {
        return tryGetForView<InT>(kGlobalViewId);
    }

    /// @brief Returns a mutable reference to an existing frame-global `InT` entry (asserts present).
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @return Mutable reference to the registered entry.
    template <typename InT>
    [[nodiscard]] InT& get() noexcept
    {
        return getForView<InT>(kGlobalViewId);
    }

    /// @brief Returns a const reference to an existing frame-global `InT` entry (asserts present).
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @return Const reference to the registered entry.
    template <typename InT>
    [[nodiscard]] const InT& get() const noexcept
    {
        return getForView<InT>(kGlobalViewId);
    }

    /// @brief Checks whether a frame-global `InT` entry has been created on this blackboard.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @return True if present, false otherwise.
    template <typename InT>
    [[nodiscard]] bool has() const noexcept
    {
        return hasForView<InT>(kGlobalViewId);
    }

public:
    /// @section Multi-View Blackboard Access (Isolated per `RDGViewId`)

    /// @brief Allocates and constructs a view-scoped `InT` entry in `m_frameArena` without asserting on failure.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @tparam InArgs Constructor arguments forwarded to `InT`.
    /// @param[in] viewId Target view identifier (`kGlobalViewId` for frame-global, or `0..N` per camera/cascade/eye).
    /// @param[in,out] args Constructor arguments used to initialize the entry.
    /// @return Pointer to the created entry, or `nullptr` if uninitialized, duplicate, or out of arena memory.
    template <typename InT, typename... InArgs>
    [[nodiscard]] InT* tryCreateForView(const RDGViewId viewId, InArgs&&... args) noexcept
    {
        validateBlackboardType<InT>();

        if (m_frameArena == nullptr) [[unlikely]]
        {
            return nullptr;
        }

        const gp::UInt64 typeId = static_cast<gp::UInt64>(InT::kBlackboardTypeId);
        if (findEntryIndex(typeId, viewId) != kInvalidEntryIndex) [[unlikely]]
        {
            return nullptr;
        }

        if (m_entryCount >= m_entryCapacity) [[unlikely]]
        {
            const gp::UInt32 nextCapacity =
                (m_entryCapacity == 0u) ? kDefaultInitialEntryCapacity : (m_entryCapacity * 2u);
            if (!growEntryTable(nextCapacity)) [[unlikely]]
            {
                return nullptr;
            }
        }

        const gp::UInt32 alignment = static_cast<gp::UInt32>(
            alignof(InT) > gp::memory::kMinimumAlignment ? alignof(InT) : gp::memory::kMinimumAlignment
        );
        void* const rawMem = m_frameArena->allocate(sizeof(InT), alignment);
        if (rawMem == nullptr) [[unlikely]]
        {
            return nullptr;
        }

        InT* const typedPayload = ::new (rawMem) InT(std::forward<InArgs>(args)...);
        Entry& slot = m_entries[m_entryCount++];
        slot.typeId = typeId;
        slot.viewId = viewId;
        slot.sizeInBytes = static_cast<gp::UInt32>(sizeof(InT));
        slot.payload = typedPayload;
        slot.typeName = InT::kBlackboardTypeName;
        return typedPayload;
    }

    /// @brief Allocates and constructs a view-scoped `InT` entry in `m_frameArena`, asserting on duplicate or OOM.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @tparam InArgs Constructor arguments forwarded to `InT`.
    /// @param[in] viewId Target view identifier.
    /// @param[in,out] args Constructor arguments used to initialize the entry.
    /// @return Mutable reference to the newly created entry.
    template <typename InT, typename... InArgs>
    [[nodiscard]] InT& createForView(const RDGViewId viewId, InArgs&&... args) noexcept
    {
        InT* const created = tryCreateForView<InT>(viewId, std::forward<InArgs>(args)...);
        GP_CHECKF(
            created != nullptr,
            "RDGBlackboard::createForView<%s>(viewId=%u) failed (duplicate, unbound arena, or out of memory).",
            InT::kBlackboardTypeName,
            viewId
        );
        return *created;
    }

    /// @brief Looks up a mutable view-scoped `InT` entry, returning `nullptr` if absent.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @param[in] viewId Target view identifier.
    /// @return Pointer to the entry, or `nullptr` if not registered for `viewId`.
    template <typename InT>
    [[nodiscard]] InT* tryGetForView(const RDGViewId viewId) noexcept
    {
        validateBlackboardType<InT>();

        const gp::UInt64 typeId = static_cast<gp::UInt64>(InT::kBlackboardTypeId);
        const gp::UInt32 entryIdx = findEntryIndex(typeId, viewId);
        if (entryIdx == kInvalidEntryIndex)
        {
            return nullptr;
        }

        GP_CHECK_SLOW(m_entries[entryIdx].sizeInBytes == static_cast<gp::UInt32>(sizeof(InT)));
        return static_cast<InT*>(m_entries[entryIdx].payload);
    }

    /// @brief Looks up a const view-scoped `InT` entry, returning `nullptr` if absent.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @param[in] viewId Target view identifier.
    /// @return Const pointer to the entry, or `nullptr` if not registered for `viewId`.
    template <typename InT>
    [[nodiscard]] const InT* tryGetForView(const RDGViewId viewId) const noexcept
    {
        validateBlackboardType<InT>();

        const gp::UInt64 typeId = static_cast<gp::UInt64>(InT::kBlackboardTypeId);
        const gp::UInt32 entryIdx = findEntryIndex(typeId, viewId);
        if (entryIdx == kInvalidEntryIndex)
        {
            return nullptr;
        }

        GP_CHECK_SLOW(m_entries[entryIdx].sizeInBytes == static_cast<gp::UInt32>(sizeof(InT)));
        return static_cast<const InT*>(m_entries[entryIdx].payload);
    }

    /// @brief Returns a mutable reference to an existing view-scoped `InT` entry (asserts present).
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @param[in] viewId Target view identifier.
    /// @return Mutable reference to the registered entry.
    template <typename InT>
    [[nodiscard]] InT& getForView(const RDGViewId viewId) noexcept
    {
        InT* const found = tryGetForView<InT>(viewId);
        GP_CHECKF(
            found != nullptr,
            "RDGBlackboard::getForView<%s>(viewId=%u) called for unregistered entry.",
            InT::kBlackboardTypeName,
            viewId
        );
        return *found;
    }

    /// @brief Returns a const reference to an existing view-scoped `InT` entry (asserts present).
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @param[in] viewId Target view identifier.
    /// @return Const reference to the registered entry.
    template <typename InT>
    [[nodiscard]] const InT& getForView(const RDGViewId viewId) const noexcept
    {
        const InT* const found = tryGetForView<InT>(viewId);
        GP_CHECKF(
            found != nullptr,
            "RDGBlackboard::getForView<%s>(viewId=%u) called for unregistered entry.",
            InT::kBlackboardTypeName,
            viewId
        );
        return *found;
    }

    /// @brief Checks whether a view-scoped `InT` entry exists for `viewId`.
    /// @tparam InT POD struct annotated with `GP_RDG_BLACKBOARD_STRUCT`.
    /// @param[in] viewId Target view identifier.
    /// @return True if present, false otherwise.
    template <typename InT>
    [[nodiscard]] bool hasForView(const RDGViewId viewId) const noexcept
    {
        validateBlackboardType<InT>();
        return findEntryIndex(static_cast<gp::UInt64>(InT::kBlackboardTypeId), viewId) != kInvalidEntryIndex;
    }

public:
    /// @brief Queries whether this blackboard is bound to a valid frame arena allocator.
    /// @return True if initialized with an arena, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isInitialized() const noexcept
    {
        return m_frameArena != nullptr;
    }

    /// @brief Returns the number of currently registered blackboard entries across all views.
    /// @return Active entry count.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt32 getEntryCount() const noexcept
    {
        return m_entryCount;
    }

    /// @brief Returns the current flat entry table capacity in entries.
    /// @return Allocated entry slot capacity inside `m_frameArena`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr gp::UInt32 getEntryCapacity() const noexcept
    {
        return m_entryCapacity;
    }

private:
    static constexpr gp::UInt32 kInvalidEntryIndex = 0xFFFFFFFFu;

    /// @brief Enforces POD + `GP_RDG_BLACKBOARD_STRUCT` constraints at compile time on every template entry point.
    template <typename InT>
    static constexpr void validateBlackboardType() noexcept
    {
        static_assert(!gp::concepts::IsConst<InT>, "RDGBlackboard payload type cannot be const.");
        static_assert(!gp::concepts::IsReference<InT>, "RDGBlackboard payload type cannot be a reference.");
        static_assert(
            gp::concepts::IsTriviallyCopyable<InT>,
            "RDGBlackboard payload type must be trivially copyable (no heap-owning containers or custom copy logic)."
        );
        static_assert(
            gp::concepts::IsStandardLayout<InT>,
            "RDGBlackboard payload type must have standard layout for cross-DLL ABI safety."
        );
        static_assert(
            gp::concepts::IsTriviallyDestructible<InT>,
            "RDGBlackboard payload type must be trivially destructible for zero-overhead frame-arena reset."
        );
        static_assert(
            IsRDGBlackboardStruct<InT>, "RDGBlackboard payload type must declare GP_RDG_BLACKBOARD_STRUCT(StructName)."
        );
    }

    /// @brief Linearly searches the compact flat entry array for an exact `(typeId, viewId)` match.
    [[nodiscard]] gp::UInt32 findEntryIndex(const gp::UInt64 typeId, const RDGViewId viewId) const noexcept
    {
        for (gp::UInt32 i = 0u; i < m_entryCount; ++i)
        {
            if (m_entries[i].typeId == typeId && m_entries[i].viewId == viewId)
            {
                return i;
            }
        }
        return kInvalidEntryIndex;
    }

    /// @brief Allocates a larger `Entry` table from `m_frameArena` and copies existing records.
    [[nodiscard]] bool growEntryTable(const gp::UInt32 newCapacity) noexcept
    {
        if (m_frameArena == nullptr || newCapacity <= m_entryCapacity)
        {
            return false;
        }

        const gp::UInt32 alignment = static_cast<gp::UInt32>(
            alignof(Entry) > gp::memory::kMinimumAlignment ? alignof(Entry) : gp::memory::kMinimumAlignment
        );
        const gp::USize bytes = static_cast<gp::USize>(newCapacity) * sizeof(Entry);
        Entry* const newEntries = static_cast<Entry*>(m_frameArena->allocate(bytes, alignment));
        if (newEntries == nullptr) [[unlikely]]
        {
            return false;
        }

        if (m_entryCount > 0u && m_entries != nullptr)
        {
            gp::memory::copyMemory(newEntries, m_entries, static_cast<gp::USize>(m_entryCount) * sizeof(Entry));
        }

        m_entries = newEntries;
        m_entryCapacity = newCapacity;
        return true;
    }

private:
    gp::memory::IAllocator* m_frameArena{ nullptr };
    Entry* m_entries{ nullptr };
    gp::UInt32 m_entryCount{ 0u };
    gp::UInt32 m_entryCapacity{ 0u };
};

}   // namespace gp::rdg
