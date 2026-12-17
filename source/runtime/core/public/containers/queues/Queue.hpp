// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "concepts/Concepts.hpp"
#include "containers/ContainerForward.hpp"
#include "containers/details/CircularRingOps.hpp"
#include "containers/views/VectorView.hpp"   // IWYU pragma: keep
#include "CoreMinimal.hpp"
#include "diagnostics/AssertionMacros.hpp"
#include "maths/base/Bitwise.hpp"
#include "memory/allocators/AlignedHeapAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/AllocatorConcepts.hpp"
#include "memory/allocators/FixedBufferAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/HeapAllocator.hpp"            // IWYU pragma: keep
#include "memory/allocators/InlineAllocator.hpp"          // IWYU pragma: keep
#include "memory/allocators/PolymorphicAllocator.hpp"     // IWYU pragma: keep
#include "memory/allocators/ThreadScratchAllocator.hpp"   // IWYU pragma: keep
#include "memory/Memory.hpp"
#include "memory/MemoryBase.hpp"
#include "memory/utils/MemoryOps.hpp"
#include "templates/Optional.hpp"
#include <compare>
#include <concepts>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <new>   // IWYU pragma: keep
#include <type_traits>
#include <utility>

namespace gp
{

/// @brief Allocator-aware single-threaded First-In, First-Out (FIFO) circular ring-buffer queue (ADR-0070).
/// @details Stores all elements in a single contiguous buffer whose capacity is always `0` or a power of two. Logical
///          FIFO offset `i` maps to physical slot `m_data[(m_head + i) & (m_capacity - 1)]`, replacing integer
///          division with a single bitwise AND on every push, pop, and peek. Integrates sized
///          `gp::concepts::IsAllocator` arenas (ADR-0042), bitwise relocation (`gp::concepts::IsRelocatable`) for
///          in-place `LinearAllocator` / `InlineAllocator` growth, zero-copy `gp::VectorView` read and write spans
///          (ADR-0056), split-ring batch `enqueueRange` / `enqueueRangeMove` / `dequeueRange` / `discard`, defaulted
///          and uninitialized slot reservation, `gp::Optional<InT>` fallible value pops, full C++23 `constexpr`
///          evaluation, and non-asserting `try*` operations for fixed-budget `gp::FixedQueue` storage.
/// @note Single-threaded container with zero atomics or locks. For cross-thread concurrent transport, use
///       `gp::SPSCRingBuffer` (ADR-0025), `gp::thread::WorkStealingDeque`, or `gp::thread::MPMCRingQueue` (ADR-0051).
/// @tparam InT Element type stored in the queue (cannot be `const` or a reference).
/// @tparam InAllocator Engine memory allocator satisfying `gp::concepts::IsAllocator`.
template <typename InT, typename InAllocator>
class Queue
{
    static_assert(!gp::concepts::IsConst<InT>, "gp::Queue element type InT cannot be const.");
    static_assert(!gp::concepts::IsReference<InT>, "gp::Queue element type InT cannot be a reference.");
    static_assert(
        gp::concepts::IsAllocator<InAllocator>, "gp::Queue requires InAllocator to satisfy gp::concepts::IsAllocator."
    );

private:
    template <typename InOtherT, typename InOtherAllocator>
    friend class Queue;

public:
    using ValueType = InT;
    using AllocatorType = InAllocator;
    using SizeType = gp::USize;
    using DifferenceType = gp::ISize;
    using Reference = ValueType&;
    using ConstReference = const ValueType&;
    using Pointer = ValueType*;
    using ConstPointer = const ValueType*;
    using ViewType = gp::VectorView<ValueType>;
    using ConstViewType = gp::ConstVectorView<ValueType>;

    /// @brief Minimum non-zero power-of-two capacity allocated on first heap growth.
    static constexpr SizeType kDefaultInitialCapacity = 4u;

    /// @brief Byte alignment requested from `m_allocator` for the backing ring buffer.
    static constexpr gp::UInt32 kAllocAlignment = static_cast<gp::UInt32>(
        alignof(InT) > gp::memory::kMinimumAlignment ? alignof(InT) : gp::memory::kMinimumAlignment
    );

    /// @brief Largest power-of-two element capacity that fits in an embedded SBO buffer (`0` for heap/arena
    ///        allocators).
    static constexpr SizeType kInlineElementCapacity = container::detail::resolveRingInlineCapacity<InAllocator, InT>();

    /// @brief True when `InAllocator` is a fixed-capacity buffer allocator with no heap fallback.
    static constexpr bool kIsFixedAllocator = container::detail::isFixedRingAllocator<InAllocator>();

    /// @brief Largest power-of-two element capacity representable without byte-size multiplication overflow.
    static constexpr SizeType kMaxCapacity =
        gp::math::roundDownToPowerOfTwo(std::numeric_limits<SizeType>::max() / sizeof(InT));

public:
    /// @brief Constructs an empty queue (`nullptr`, head `0`, size `0`, capacity `0`) with zero allocations.
    [[nodiscard]] constexpr Queue() noexcept = default;

    /// @brief Constructs an empty queue bound to a copy of `allocator`.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] constexpr explicit Queue(const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {}

    /// @brief Constructs an empty queue by moving `allocator`.
    /// @param[in,out] allocator Allocator instance to move from.
    [[nodiscard]] constexpr explicit Queue(InAllocator&& allocator) noexcept
        requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(allocator))
    {}

    /// @brief Constructs a queue containing `count` copies of `value`.
    /// @param[in] count Number of elements to enqueue.
    /// @param[in] value Prototype value copied into each slot.
    [[nodiscard]] constexpr Queue(const SizeType count, const InT& value) noexcept
    {
        assign(count, value);
    }

    /// @brief Constructs a queue containing `count` copies of `value` using `allocator`.
    /// @param[in] count Number of elements to enqueue.
    /// @param[in] value Prototype value copied into each slot.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] constexpr Queue(const SizeType count, const InT& value, const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {
        assign(count, value);
    }

    /// @brief Constructs a queue from a contiguous read-only view in FIFO order.
    /// @param[in] view Contiguous slice of elements to enqueue from front to back.
    [[nodiscard]] constexpr explicit Queue(const ConstViewType view) noexcept
    {
        assign(view);
    }

    /// @brief Constructs a queue from a contiguous read-only view using `allocator`.
    /// @param[in] view Contiguous slice of elements to enqueue from front to back.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] constexpr Queue(const ConstViewType view, const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {
        assign(view);
    }

    /// @brief Constructs a queue from an iterator range `[first, last)` in FIFO order.
    /// @tparam InInputIt Input iterator yielding elements convertible to `InT`.
    /// @param[in] first Start of the source range.
    /// @param[in] last End of the source range.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>)
    [[nodiscard]] constexpr Queue(InInputIt first, InInputIt last) noexcept
    {
        assign(first, last);
    }

    /// @brief Constructs a queue from an iterator range `[first, last)` using `allocator`.
    /// @tparam InInputIt Input iterator yielding elements convertible to `InT`.
    /// @param[in] first Start of the source range.
    /// @param[in] last End of the source range.
    /// @param[in] allocator Allocator instance to copy.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt> && std::is_copy_constructible_v<InAllocator>)
    [[nodiscard]] constexpr Queue(InInputIt first, InInputIt last, const InAllocator& allocator) noexcept
        : m_allocator(allocator)
    {
        assign(first, last);
    }

    /// @brief Constructs a queue from an initializer list (first element becomes `front()`).
    /// @param[in] init Initializer list of elements enqueued in order.
    [[nodiscard]] constexpr Queue(const std::initializer_list<InT> init) noexcept
    {
        assign(init);
    }

    /// @brief Constructs a queue from an initializer list using `allocator`.
    /// @param[in] init Initializer list of elements enqueued in order.
    /// @param[in] allocator Allocator instance to copy.
    [[nodiscard]] constexpr Queue(const std::initializer_list<InT> init, const InAllocator& allocator) noexcept
        requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(allocator)
    {
        assign(init);
    }

    /// @brief Copy constructor when `InAllocator` is copy-constructible.
    /// @param[in] other Source queue to copy.
    [[nodiscard]] constexpr Queue(const Queue& other) noexcept requires std::is_copy_constructible_v<InAllocator>
        : m_allocator(other.m_allocator)
    {
        copyElementsFrom(other);
    }

    /// @brief Copy constructor when `InAllocator` is non-copyable (such as `InlineAllocator` or
    ///        `FixedBufferAllocator`).
    /// @param[in] other Source queue to copy into a default-constructed allocator.
    [[nodiscard]] constexpr Queue(const Queue& other) noexcept
        requires(!std::is_copy_constructible_v<InAllocator> && std::is_default_constructible_v<InAllocator>)
    {
        copyElementsFrom(other);
    }

    /// @brief Cross-allocator copy constructor from any `Queue` sharing element type `InT`.
    /// @tparam InOtherAllocator Source queue's allocator type.
    /// @param[in] other Source queue whose elements are copied in FIFO order.
    template <gp::concepts::IsAllocator InOtherAllocator>
    requires(!gp::concepts::IsSameAs<InAllocator, InOtherAllocator> && std::is_default_constructible_v<InAllocator>)
    [[nodiscard]] constexpr explicit Queue(const Queue<InT, InOtherAllocator>& other) noexcept
    {
        copyElementsFrom(other);
    }

    /// @brief Cross-allocator copy constructor with explicit destination allocator.
    /// @tparam InOtherAllocator Source queue's allocator type.
    /// @param[in] other Source queue whose elements are copied in FIFO order.
    /// @param[in] allocator Destination allocator instance to copy.
    template <gp::concepts::IsAllocator InOtherAllocator>
    requires(!gp::concepts::IsSameAs<InAllocator, InOtherAllocator> && std::is_copy_constructible_v<InAllocator>)
    [[nodiscard]] constexpr Queue(const Queue<InT, InOtherAllocator>& other, const InAllocator& allocator) noexcept
        : m_allocator(allocator)
    {
        copyElementsFrom(other);
    }

    /// @brief Move constructor when `InAllocator` is move-constructible.
    /// @details Steals the backing buffer in O(1) if allocators compare equal; otherwise moves elements into
    ///          `m_allocator` and resets `other`.
    /// @param[in,out] other Source queue left empty after the move.
    [[nodiscard]] constexpr Queue(Queue&& other) noexcept requires std::is_move_constructible_v<InAllocator>
        : m_allocator(std::move(other.m_allocator))
    {
        if (m_allocator == other.m_allocator)
        {
            stealFrom(other);
        }
        else
        {
            moveElementsFrom(other);
            other.reset();
        }
    }

    /// @brief Move constructor when `InAllocator` is non-movable (such as `InlineAllocator` or
    ///        `FixedBufferAllocator`).
    /// @param[in,out] other Source queue left empty after the move.
    [[nodiscard]] constexpr Queue(Queue&& other) noexcept
        requires(!std::is_move_constructible_v<InAllocator> && std::is_default_constructible_v<InAllocator>)
    {
        moveElementsFrom(other);
        other.reset();
    }

    /// @brief Destroys all active elements and returns the ring buffer to `m_allocator`.
    constexpr ~Queue() noexcept
    {
        reset();
    }

public:
    /// @brief Copy assignment operator.
    /// @param[in] other Source queue to copy from.
    /// @return Reference to `*this`.
    constexpr Queue& operator=(const Queue& other) noexcept
    {
        if (this != &other)
        {
            clear();
            copyElementsFrom(other);
        }
        return *this;
    }

    /// @brief Move assignment operator.
    /// @details Steals `other`'s buffer in O(1) when allocators compare equal; otherwise moves elements into
    ///          `m_allocator` and resets `other`.
    /// @param[in,out] other Source queue left empty after the move.
    /// @return Reference to `*this`.
    constexpr Queue& operator=(Queue&& other) noexcept
    {
        if (this == &other)
        {
            return *this;
        }

        if (m_allocator == other.m_allocator)
        {
            reset();
            stealFrom(other);
            return *this;
        }

        clear();
        moveElementsFrom(other);
        other.reset();
        return *this;
    }

    /// @brief Initializer-list assignment operator.
    /// @param[in] init Initializer list replacing the current contents.
    /// @return Reference to `*this`.
    constexpr Queue& operator=(const std::initializer_list<InT> init) noexcept
    {
        assign(init);
        return *this;
    }

    /// @brief Replaces queue contents with `count` copies of `value`.
    /// @details Stages `value` before clearing to stay safe when `value` aliases an element inside `*this`.
    /// @param[in] count Number of copies to store.
    /// @param[in] value Prototype value copied into each slot.
    constexpr void assign(const SizeType count, const InT& value) noexcept
    {
        const InT copyValue(value);
        clear();
        if (count == 0u)
        {
            return;
        }

        if (!tryReserve(count)) [[unlikely]]
        {
            GP_ASSERT(false, "Queue::assign() allocation failed.");
            return;
        }

        for (SizeType i = 0u; i < count; ++i)
        {
            constructAt(m_data + i, copyValue);
        }
        m_head = 0u;
        m_size = count;
    }

    /// @brief Replaces queue contents with elements copied from `source[0 .. count-1]`.
    /// @details Handles self-aliasing views inside `[m_data, m_data + m_capacity)` in place without reallocation.
    /// @param[in] source Pointer to the source element array (may be `nullptr` if `count == 0`).
    /// @param[in] count Number of elements to copy.
    constexpr void assign(const ConstPointer source, const SizeType count) noexcept
    {
        if (count == 0u)
        {
            clear();
            return;
        }

        GP_ASSERT(source != nullptr, "Queue::assign() received nullptr with non-zero count.");
        if (source == nullptr) [[unlikely]]
        {
            clear();
            return;
        }

        if (isPointerInBuffer(source)) [[unlikely]]
        {
            // Self-aliasing slice inside our own contiguous ring buffer: destroy elements outside
            // `[srcPhysical, srcPhysical + count)` and update `m_head` / `m_size` with zero allocations.
            const SizeType srcPhysical = static_cast<SizeType>(source - m_data);
            const SizeType currentMask = mask();
            const SizeType srcLogicalStart = (srcPhysical - m_head) & currentMask;
            GP_ASSERT(
                srcLogicalStart <= m_size && count <= (m_size - srcLogicalStart),
                "Queue::assign() self-aliasing slice exceeds live queue bounds."
            );

            if constexpr (!gp::concepts::IsTriviallyDestructible<InT>)
            {
                for (SizeType i = 0u; i < srcLogicalStart; ++i)
                {
                    destructAt(m_data + ((m_head + i) & currentMask));
                }
                for (SizeType i = srcLogicalStart + count; i < m_size; ++i)
                {
                    destructAt(m_data + ((m_head + i) & currentMask));
                }
            }

            m_head = srcPhysical;
            m_size = count;
            return;
        }

        clear();
        if (!tryReserve(count)) [[unlikely]]
        {
            GP_ASSERT(false, "Queue::assign() allocation failed.");
            return;
        }

        copyConstructSpan(m_data, source, count);
        m_head = 0u;
        m_size = count;
    }

    /// @brief Replaces queue contents with elements copied from `view`.
    /// @param[in] view Contiguous read-only slice of source elements.
    constexpr void assign(const ConstViewType view) noexcept
    {
        assign(view.data(), view.size());
    }

    /// @brief Replaces queue contents with elements from iterator range `[first, last)`.
    /// @tparam InInputIt Input iterator yielding elements convertible to `InT`.
    /// @param[in] first Start of the source range.
    /// @param[in] last End of the source range.
    template <typename InInputIt>
    requires(!gp::concepts::IsIntegral<InInputIt>) constexpr void assign(InInputIt first, InInputIt last) noexcept
    {
        if constexpr (
            std::contiguous_iterator<InInputIt> &&
            gp::concepts::IsSameAs<std::remove_cv_t<std::iter_value_t<InInputIt>>, InT>
        )
        {
            const DifferenceType dist = last - first;
            if (dist <= 0)
            {
                clear();
                return;
            }
            assign(std::to_address(first), static_cast<SizeType>(dist));
            return;
        }

        clear();
        if constexpr (std::forward_iterator<InInputIt>)
        {
            const DifferenceType dist = std::distance(first, last);
            if (dist > 0)
            {
                (void)tryReserve(static_cast<SizeType>(dist));
            }
        }
        for (; first != last; ++first)
        {
            (void)emplace(*first);
        }
    }

    /// @brief Replaces queue contents with elements from an initializer list.
    /// @param[in] init Initializer list of elements.
    constexpr void assign(const std::initializer_list<InT> init) noexcept
    {
        assign(init.begin(), static_cast<SizeType>(init.size()));
    }

public:
    /// @brief Accesses the oldest (front) element ready for dequeue.
    /// @return Mutable reference to the front element.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Reference front() noexcept
    {
        GP_ASSERT(m_size > 0u, "Queue::front() called on an empty queue.");
        return m_data[m_head];
    }

    /// @brief Accesses the oldest (front) element ready for dequeue (`const` overload).
    /// @return Const reference to the front element.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstReference front() const noexcept
    {
        GP_ASSERT(m_size > 0u, "Queue::front() called on an empty queue.");
        return m_data[m_head];
    }

    /// @brief Accesses the most recently enqueued (back) element.
    /// @return Mutable reference to the back element.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Reference back() noexcept
    {
        GP_ASSERT(m_size > 0u, "Queue::back() called on an empty queue.");
        return m_data[physicalIndex(m_size - 1u)];
    }

    /// @brief Accesses the most recently enqueued (back) element (`const` overload).
    /// @return Const reference to the back element.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstReference back() const noexcept
    {
        GP_ASSERT(m_size > 0u, "Queue::back() called on an empty queue.");
        return m_data[physicalIndex(m_size - 1u)];
    }

    /// @brief Returns a pointer to the front element without removing it, or `nullptr` if empty.
    /// @return Pointer to the front element or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Pointer tryFront() noexcept
    {
        return (m_size > 0u) ? (m_data + m_head) : nullptr;
    }

    /// @brief Returns a const pointer to the front element without removing it, or `nullptr` if empty.
    /// @return Const pointer to the front element or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstPointer tryFront() const noexcept
    {
        return (m_size > 0u) ? (m_data + m_head) : nullptr;
    }

    /// @brief Alias for `tryFront()` matching AAA queue conventions.
    /// @return Pointer to the front element or `nullptr` if empty.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Pointer peek() noexcept
    {
        return tryFront();
    }

    /// @brief Alias for `tryFront() const` matching AAA queue conventions.
    /// @return Const pointer to the front element or `nullptr` if empty.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstPointer peek() const noexcept
    {
        return tryFront();
    }

    /// @brief Copies the front element into `outValue` without removing it if the queue is non-empty.
    /// @param[out] outValue Receives a copy of the front element on success.
    /// @return True if an element was copied, false if the queue is empty.
    [[nodiscard]] constexpr bool tryPeek(InT& outValue) const noexcept requires std::is_copy_assignable_v<InT>
    {
        if (m_size == 0u)
        {
            return false;
        }
        outValue = m_data[m_head];
        return true;
    }

    /// @brief Returns a pointer to the back element without removing it, or `nullptr` if empty.
    /// @return Pointer to the back element or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr Pointer tryBack() noexcept
    {
        return (m_size > 0u) ? (m_data + physicalIndex(m_size - 1u)) : nullptr;
    }

    /// @brief Returns a const pointer to the back element without removing it, or `nullptr` if empty.
    /// @return Const pointer to the back element or `nullptr`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr ConstPointer tryBack() const noexcept
    {
        return (m_size > 0u) ? (m_data + physicalIndex(m_size - 1u)) : nullptr;
    }

public:
    /// @brief Attempts to construct an element in place at the back of the queue without asserting on OOM.
    /// @details Ideal for bounded `FixedQueue` or fixed-arena budgets. When growth is required for a move-constructible
    ///          `InT`, stages the new element before growing so arguments aliasing live queue storage remain valid.
    /// @tparam InArgs Constructor argument types forwarded to `InT`.
    /// @param[in,out] args Constructor arguments.
    /// @return Pointer to the newly constructed back element, or `nullptr` if allocation/growth failed.
    template <typename... InArgs>
    requires std::is_constructible_v<InT, InArgs...> [[nodiscard]] constexpr Pointer
        tryEmplace(InArgs&&... args) noexcept(std::is_nothrow_constructible_v<InT, InArgs...>)
    {
        if (m_size == m_capacity) [[unlikely]]
        {
            if constexpr (std::is_move_constructible_v<InT>)
            {
                InT staged(std::forward<InArgs>(args)...);
                if (!tryGrowForCapacity(m_size + 1u)) [[unlikely]]
                {
                    return nullptr;
                }
                const SizeType writeIdx = physicalIndex(m_size);
                constructAt(m_data + writeIdx, std::move(staged));
                ++m_size;
                return m_data + writeIdx;
            }
            else
            {
                if (!tryGrowForCapacity(m_size + 1u)) [[unlikely]]
                {
                    return nullptr;
                }
            }
        }

        const SizeType writeIdx = physicalIndex(m_size);
        constructAt(m_data + writeIdx, std::forward<InArgs>(args)...);
        ++m_size;
        return m_data + writeIdx;
    }

    /// @brief Constructs an element in place at the back of the queue.
    /// @tparam InArgs Constructor argument types forwarded to `InT`.
    /// @param[in,out] args Constructor arguments.
    /// @return Reference to the newly constructed back element.
    template <typename... InArgs>
    requires std::is_constructible_v<InT, InArgs...>
    constexpr Reference emplace(InArgs&&... args) noexcept(std::is_nothrow_constructible_v<InT, InArgs...>)
    {
        const Pointer slot = tryEmplace(std::forward<InArgs>(args)...);
        GP_ASSERT(slot != nullptr, "Queue::emplace() allocation failed.");
        return *slot;
    }

    /// @brief Attempts to default-construct one element at the back of the queue without zeroing trivial types.
    /// @details Compiles to a zero-cost slot advance for trivially constructible types at runtime (ADR-0055).
    /// @return Pointer to the newly reserved back slot, or `nullptr` if growth failed.
    [[nodiscard]] constexpr Pointer tryEnqueueDefaulted() noexcept requires std::is_default_constructible_v<InT>
    {
        if (m_size == m_capacity) [[unlikely]]
        {
            if (!tryGrowForCapacity(m_size + 1u)) [[unlikely]]
            {
                return nullptr;
            }
        }

        const SizeType writeIdx = physicalIndex(m_size);
        defaultConstructSpan(m_data + writeIdx, 1u);
        ++m_size;
        return m_data + writeIdx;
    }

    /// @brief Default-constructs one element at the back of the queue without zeroing trivial types.
    /// @return Reference to the newly reserved back element.
    constexpr Reference enqueueDefaulted() noexcept requires std::is_default_constructible_v<InT>
    {
        const Pointer slot = tryEnqueueDefaulted();
        GP_ASSERT(slot != nullptr, "Queue::enqueueDefaulted() allocation failed.");
        return *slot;
    }

    /// @brief Attempts to default-construct `count` elements at the back of the queue (all-or-nothing).
    /// @param[in] count Number of elements to append.
    /// @return True if all `count` slots were added, false if capacity could not be reserved.
    [[nodiscard]] constexpr bool tryEnqueueDefaulted(const SizeType count) noexcept
        requires std::is_default_constructible_v<InT>
    {
        if (count == 0u) [[unlikely]]
        {
            return true;
        }
        if (count > (kMaxCapacity - m_size)) [[unlikely]]
        {
            return false;
        }

        const SizeType required = m_size + count;
        if (required > m_capacity && !tryGrowForCapacity(required)) [[unlikely]]
        {
            return false;
        }

        const SizeType startPhysical = physicalIndex(m_size);
        const container::detail::RingSpanSizes spans =
            container::detail::splitRingCount(startPhysical, count, m_capacity);
        defaultConstructSpan(m_data + startPhysical, spans.firstCount);
        if (spans.secondCount > 0u) [[unlikely]]
        {
            defaultConstructSpan(m_data, spans.secondCount);
        }
        m_size += count;
        return true;
    }

    /// @brief Default-constructs `count` elements at the back of the queue without zeroing trivial types.
    /// @param[in] count Number of elements to append.
    constexpr void enqueueDefaulted(const SizeType count) noexcept requires std::is_default_constructible_v<InT>
    {
        const bool ok = tryEnqueueDefaulted(count);
        GP_ASSERT(ok, "Queue::enqueueDefaulted(count) allocation failed.");
    }

    /// @brief Attempts to reserve one uninitialized slot at the back of the queue for immediate caller overwrite.
    /// @return Pointer to the uninitialized back slot, or `nullptr` if growth failed.
    [[nodiscard]] constexpr Pointer tryEnqueueUninitialized() noexcept
        requires gp::concepts::IsTriviallyConstructible<InT>
    {
        return tryEnqueueDefaulted();
    }

    /// @brief Reserves one uninitialized slot at the back of the queue for immediate caller overwrite.
    /// @return Reference to the uninitialized back slot.
    constexpr Reference enqueueUninitialized() noexcept requires gp::concepts::IsTriviallyConstructible<InT>
    {
        const Pointer slot = tryEnqueueUninitialized();
        GP_ASSERT(slot != nullptr, "Queue::enqueueUninitialized() allocation failed.");
        return *slot;
    }

    /// @brief Attempts to reserve `count` uninitialized slots at the back of the queue (all-or-nothing).
    /// @param[in] count Number of raw slots to advance.
    /// @return True if all `count` slots were reserved, false if capacity could not be grown.
    [[nodiscard]] constexpr bool tryEnqueueUninitialized(const SizeType count) noexcept
        requires gp::concepts::IsTriviallyConstructible<InT>
    {
        return tryEnqueueDefaulted(count);
    }

    /// @brief Reserves `count` uninitialized slots at the back of the queue.
    /// @param[in] count Number of raw slots to advance.
    constexpr void enqueueUninitialized(const SizeType count) noexcept
        requires gp::concepts::IsTriviallyConstructible<InT>
    {
        const bool ok = tryEnqueueUninitialized(count);
        GP_ASSERT(ok, "Queue::enqueueUninitialized(count) allocation failed.");
    }

    /// @brief Attempts to copy-enqueue `value` at the back of the queue without asserting on OOM.
    /// @param[in] value Element value to copy.
    /// @return True if enqueued, false if the allocator could not satisfy growth.
    [[nodiscard]] constexpr bool tryEnqueue(const InT& value) noexcept
    {
        return tryEmplace(value) != nullptr;
    }

    /// @brief Attempts to move-enqueue `value` at the back of the queue without asserting on OOM.
    /// @param[in,out] value Element value to move from.
    /// @return True if enqueued, false if the allocator could not satisfy growth.
    [[nodiscard]] constexpr bool tryEnqueue(InT&& value) noexcept
    {
        return tryEmplace(std::move(value)) != nullptr;
    }

    /// @brief Appends a copy of `value` to the back of the queue.
    /// @param[in] value Element value to copy.
    constexpr void enqueue(const InT& value) noexcept
    {
        (void)emplace(value);
    }

    /// @brief Appends `value` to the back of the queue by move.
    /// @param[in,out] value Element value to move from.
    constexpr void enqueue(InT&& value) noexcept
    {
        (void)emplace(std::move(value));
    }

    /// @brief Alias for `enqueue(const InT&)` matching C++/EASTL naming.
    /// @param[in] value Element value to copy.
    constexpr void push(const InT& value) noexcept
    {
        enqueue(value);
    }

    /// @brief Alias for `enqueue(InT&&)` matching C++/EASTL naming.
    /// @param[in,out] value Element value to move from.
    constexpr void push(InT&& value) noexcept
    {
        enqueue(std::move(value));
    }

    /// @brief Attempts to enqueue `count` contiguous elements from `source` in FIFO order (all-or-nothing).
    /// @details Uses up to two split-ring `constructItems` (`copyMemory` for `IsBitwiseCopyable<InT>`) transfers and
    ///          safely tracks self-aliasing slices inside `[m_data, m_data + m_capacity)` across growth.
    /// @param[in] source Pointer to the source element array (may be `nullptr` if `count == 0`).
    /// @param[in] count Number of elements to enqueue.
    /// @return True if all `count` elements were enqueued, false if capacity could not be reserved.
    [[nodiscard]] constexpr bool tryEnqueueRange(const ConstPointer source, const SizeType count) noexcept
    {
        if (count == 0u) [[unlikely]]
        {
            return true;
        }

        if (source == nullptr || count > (kMaxCapacity - m_size)) [[unlikely]]
        {
            return false;
        }

        const bool selfAliases = isPointerInBuffer(source);
        SizeType aliasLogicalOffset = 0u;
        if (selfAliases) [[unlikely]]
        {
            const SizeType srcPhysical = static_cast<SizeType>(source - m_data);
            aliasLogicalOffset = (srcPhysical - m_head) & mask();
        }

        const SizeType required = m_size + count;
        const bool needsGrowth = required > m_capacity;
        if (needsGrowth)
        {
            if (!tryGrowForCapacity(required)) [[unlikely]]
            {
                return false;
            }
        }

        const ConstPointer resolvedSource = (selfAliases && needsGrowth) ? (m_data + aliasLogicalOffset) : source;
        writeSplitRingConstruct(physicalIndex(m_size), resolvedSource, count);
        m_size += count;
        return true;
    }

    /// @brief Attempts to enqueue all elements from `view` in FIFO order (all-or-nothing).
    /// @param[in] view Contiguous read-only slice of source elements.
    /// @return True if all elements were enqueued, false if capacity could not be reserved.
    [[nodiscard]] constexpr bool tryEnqueueRange(const ConstViewType view) noexcept
    {
        return tryEnqueueRange(view.data(), view.size());
    }

    /// @brief Enqueues `count` contiguous elements from `source` in FIFO order.
    /// @param[in] source Pointer to the source element array (may be `nullptr` if `count == 0`).
    /// @param[in] count Number of elements to enqueue.
    constexpr void enqueueRange(const ConstPointer source, const SizeType count) noexcept
    {
        const bool ok = tryEnqueueRange(source, count);
        GP_ASSERT(ok, "Queue::enqueueRange() allocation or argument check failed.");
    }

    /// @brief Enqueues all elements from `view` in FIFO order.
    /// @param[in] view Contiguous read-only slice of source elements.
    constexpr void enqueueRange(const ConstViewType view) noexcept
    {
        enqueueRange(view.data(), view.size());
    }

    /// @brief Attempts to move-enqueue `count` contiguous elements from `source` in FIFO order (all-or-nothing).
    /// @details Uses up to two split-ring `moveConstructItems` transfers, supporting move-only element types such as
    ///          `gp::UniquePtr<T>`. Source elements remain in valid moved-from states.
    /// @param[in,out] source Pointer to the mutable source element array (may be `nullptr` if `count == 0`).
    /// @param[in] count Number of elements to move-enqueue.
    /// @return True if all `count` elements were enqueued, false if capacity could not be reserved.
    [[nodiscard]] constexpr bool tryEnqueueRangeMove(const Pointer source, const SizeType count) noexcept
        requires std::is_move_constructible_v<InT>
    {
        if (count == 0u) [[unlikely]]
        {
            return true;
        }

        if (source == nullptr || count > (kMaxCapacity - m_size)) [[unlikely]]
        {
            return false;
        }

        const bool selfAliases = isPointerInBuffer(source);
        SizeType aliasLogicalOffset = 0u;
        if (selfAliases) [[unlikely]]
        {
            const SizeType srcPhysical = static_cast<SizeType>(source - m_data);
            aliasLogicalOffset = (srcPhysical - m_head) & mask();
        }

        const SizeType required = m_size + count;
        const bool needsGrowth = required > m_capacity;
        if (needsGrowth)
        {
            if (!tryGrowForCapacity(required)) [[unlikely]]
            {
                return false;
            }
        }

        const Pointer resolvedSource = (selfAliases && needsGrowth) ? (m_data + aliasLogicalOffset) : source;
        writeSplitRingMoveConstruct(physicalIndex(m_size), resolvedSource, count);
        m_size += count;
        return true;
    }

    /// @brief Attempts to move-enqueue all elements from mutable `view` in FIFO order (all-or-nothing).
    /// @param[in,out] view Mutable view of source elements to move from.
    /// @return True if all elements were enqueued, false if capacity could not be reserved.
    [[nodiscard]] constexpr bool tryEnqueueRangeMove(const ViewType view) noexcept
        requires std::is_move_constructible_v<InT>
    {
        return tryEnqueueRangeMove(view.data(), view.size());
    }

    /// @brief Move-enqueues `count` contiguous elements from `source` in FIFO order.
    /// @param[in,out] source Pointer to the mutable source element array (may be `nullptr` if `count == 0`).
    /// @param[in] count Number of elements to move-enqueue.
    constexpr void enqueueRangeMove(const Pointer source, const SizeType count) noexcept
        requires std::is_move_constructible_v<InT>
    {
        const bool ok = tryEnqueueRangeMove(source, count);
        GP_ASSERT(ok, "Queue::enqueueRangeMove() allocation or argument check failed.");
    }

    /// @brief Move-enqueues all elements from mutable `view` in FIFO order.
    /// @param[in,out] view Mutable view of source elements to move from.
    constexpr void enqueueRangeMove(const ViewType view) noexcept requires std::is_move_constructible_v<InT>
    {
        enqueueRangeMove(view.data(), view.size());
    }

    /// @brief Removes and destroys the front element of the queue.
    constexpr void dequeue() noexcept
    {
        GP_ASSERT(m_size > 0u, "Queue::dequeue() called on an empty queue.");
        destructAt(m_data + m_head);
        --m_size;
        m_head = (m_size == 0u) ? 0u : ((m_head + 1u) & mask());
    }

    /// @brief Alias for `dequeue()` matching C++/EASTL naming.
    constexpr void pop() noexcept
    {
        dequeue();
    }

    /// @brief Moves out and returns the front element by value, removing it from the queue.
    /// @return The popped front element.
    [[nodiscard]] constexpr InT dequeueValue() noexcept requires std::is_move_constructible_v<InT>
    {
        GP_ASSERT(m_size > 0u, "Queue::dequeueValue() called on an empty queue.");
        InT result(std::move(m_data[m_head]));
        destructAt(m_data + m_head);
        --m_size;
        m_head = (m_size == 0u) ? 0u : ((m_head + 1u) & mask());
        return result;
    }

    /// @brief Removes and returns the front element wrapped in `gp::Optional<InT>`, or `gp::nullopt` if empty.
    /// @details Supports move-constructible-only types that are neither default-constructible nor move-assignable.
    /// @return Popped front element, or `gp::nullopt` when the queue is empty.
    [[nodiscard]] gp::Optional<InT> tryDequeueValue() noexcept requires std::is_move_constructible_v<InT>
    {
        if (m_size == 0u)
        {
            return gp::nullopt;
        }
        gp::Optional<InT> result(std::move(m_data[m_head]));
        destructAt(m_data + m_head);
        --m_size;
        m_head = (m_size == 0u) ? 0u : ((m_head + 1u) & mask());
        return result;
    }

    /// @brief Alias for `tryDequeueValue()`.
    /// @return Popped front element, or `gp::nullopt` when the queue is empty.
    [[nodiscard]] gp::Optional<InT> tryPopValue() noexcept requires std::is_move_constructible_v<InT>
    {
        return tryDequeueValue();
    }

    /// @brief Moves the front element into `outValue` and removes it if the queue is non-empty.
    /// @param[out] outValue Receives the dequeued front element on success.
    /// @return True if an element was dequeued, false if the queue was empty.
    [[nodiscard]] constexpr bool tryDequeue(InT& outValue) noexcept requires std::is_move_assignable_v<InT>
    {
        if (m_size == 0u)
        {
            return false;
        }
        outValue = std::move(m_data[m_head]);
        destructAt(m_data + m_head);
        --m_size;
        m_head = (m_size == 0u) ? 0u : ((m_head + 1u) & mask());
        return true;
    }

    /// @brief Alias for `tryDequeue(InT&)` matching `gp::Deque::tryPopFront` / `gp::SPSCRingBuffer::tryPop`.
    /// @param[out] outValue Receives the dequeued front element on success.
    /// @return True if an element was dequeued, false if the queue was empty.
    [[nodiscard]] constexpr bool tryPop(InT& outValue) noexcept requires std::is_move_assignable_v<InT>
    {
        return tryDequeue(outValue);
    }

    /// @brief Drains up to `maxCount` elements from the front into initialized `destination` storage in FIFO order.
    /// @details Uses up to two split-ring `copyMemory` transfers for `IsBitwiseCopyable<InT>` types at runtime, or
    ///          move-assigns and destroys each element otherwise.
    /// @param[out] destination Pointer to an initialized output array (may be `nullptr` if `maxCount == 0`).
    /// @param[in] maxCount Maximum number of elements to dequeue.
    /// @return Actual number of elements dequeued (`min(maxCount, size())`).
    [[nodiscard]] constexpr SizeType dequeueRange(const Pointer destination, const SizeType maxCount) noexcept
        requires(gp::concepts::IsBitwiseCopyable<InT> || std::is_move_assignable_v<InT>)
    {
        if (maxCount == 0u || m_size == 0u) [[unlikely]]
        {
            return 0u;
        }

        GP_ASSERT(destination != nullptr, "Queue::dequeueRange() received nullptr with non-zero maxCount.");
        GP_ASSERT(
            !isPointerInBuffer(destination), "Queue::dequeueRange() destination cannot alias live queue storage."
        );
        if (destination == nullptr) [[unlikely]]
        {
            return 0u;
        }

        const SizeType toDrain = (maxCount < m_size) ? maxCount : m_size;
        const container::detail::RingSpanSizes spans = container::detail::splitRingCount(m_head, toDrain, m_capacity);

        if consteval
        {
            for (SizeType i = 0u; i < spans.firstCount; ++i)
            {
                destination[i] = std::move(m_data[m_head + i]);
                std::destroy_at(m_data + m_head + i);
            }
            for (SizeType i = 0u; i < spans.secondCount; ++i)
            {
                destination[spans.firstCount + i] = std::move(m_data[i]);
                std::destroy_at(m_data + i);
            }
        }
        else
        {
            if constexpr (gp::concepts::IsBitwiseCopyable<InT>)
            {
                gp::memory::copyMemory(destination, m_data + m_head, spans.firstCount * sizeof(InT));
                if (spans.secondCount > 0u)
                {
                    gp::memory::copyMemory(destination + spans.firstCount, m_data, spans.secondCount * sizeof(InT));
                }
            }
            else
            {
                for (SizeType i = 0u; i < spans.firstCount; ++i)
                {
                    destination[i] = std::move(m_data[m_head + i]);
                    gp::memory::destructItem(m_data + m_head + i);
                }
                for (SizeType i = 0u; i < spans.secondCount; ++i)
                {
                    destination[spans.firstCount + i] = std::move(m_data[i]);
                    gp::memory::destructItem(m_data + i);
                }
            }
        }

        m_size -= toDrain;
        m_head = (m_size == 0u) ? 0u : ((m_head + toDrain) & mask());
        return toDrain;
    }

    /// @brief Drains up to `destination.size()` elements from the front into `destination` in FIFO order.
    /// @param[out] destination Mutable view of initialized destination slots.
    /// @return Actual number of elements dequeued.
    [[nodiscard]] constexpr SizeType dequeueRange(const ViewType destination) noexcept
        requires(gp::concepts::IsBitwiseCopyable<InT> || std::is_move_assignable_v<InT>)
    {
        return dequeueRange(destination.data(), destination.size());
    }

    /// @brief Destroys and drops up to `count` elements from the front of the queue in FIFO order.
    /// @details Executes in O(1) time for trivially destructible types at runtime and destructs across at most two
    ///          contiguous spans for non-trivial types.
    /// @param[in] count Maximum number of front elements to discard.
    /// @return Actual number of elements discarded (`min(count, size())`).
    constexpr SizeType discard(const SizeType count) noexcept
    {
        if (count == 0u || m_size == 0u) [[unlikely]]
        {
            return 0u;
        }

        const SizeType toDrop = (count < m_size) ? count : m_size;
        const container::detail::RingSpanSizes spans = container::detail::splitRingCount(m_head, toDrop, m_capacity);
        destructSpan(m_data + m_head, spans.firstCount);
        if (spans.secondCount > 0u)
        {
            destructSpan(m_data, spans.secondCount);
        }

        m_size -= toDrop;
        m_head = (m_size == 0u) ? 0u : ((m_head + toDrop) & mask());
        return toDrop;
    }

public:
    /// @brief Returns the active element count.
    /// @return Number of queued elements.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType size() const noexcept
    {
        return m_size;
    }

    /// @brief Returns the byte size of active elements (`size() * sizeof(InT)`).
    /// @return Active payload size in bytes.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType sizeInBytes() const noexcept
    {
        return m_size * sizeof(InT);
    }

    /// @brief Returns the current power-of-two capacity in elements.
    /// @return Allocated slot capacity (`0` or a power of two).
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType capacity() const noexcept
    {
        return m_capacity;
    }

    /// @brief Returns the number of elements that can be enqueued without reallocating.
    /// @return `capacity() - size()`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType freeSpace() const noexcept
    {
        return m_capacity - m_size;
    }

    /// @brief Returns the largest power-of-two capacity representable without byte-size overflow.
    /// @return Maximum power-of-two element capacity.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType maxSize() const noexcept
    {
        return kMaxCapacity;
    }

    /// @brief Checks whether the queue contains zero elements.
    /// @return True if `size() == 0`, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isEmpty() const noexcept
    {
        return m_size == 0u;
    }

    /// @brief Checks whether the current allocated ring capacity is completely full.
    /// @return True if `capacity() > 0 && size() == capacity()`, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isFull() const noexcept
    {
        return m_capacity > 0u && m_size == m_capacity;
    }

    /// @brief Attempts to ensure capacity is at least `minCapacity` (rounded up to a power of two) without asserting.
    /// @param[in] minCapacity Minimum required element capacity.
    /// @return True if `capacity() >= minCapacity`, false if capacity overflows or allocation fails.
    [[nodiscard]] constexpr bool tryReserve(const SizeType minCapacity) noexcept
    {
        if (minCapacity <= m_capacity)
        {
            return true;
        }

        const SizeType targetCapacity = normalizeCapacity(minCapacity);
        if (targetCapacity == 0u) [[unlikely]]
        {
            return false;
        }
        return tryReallocateBuffer(targetCapacity);
    }

    /// @brief Ensures capacity is at least `minCapacity` (rounded up to a power of two).
    /// @param[in] minCapacity Minimum required element capacity.
    constexpr void reserve(const SizeType minCapacity) noexcept
    {
        const bool ok = tryReserve(minCapacity);
        GP_ASSERT(ok, "Queue::reserve() allocation or capacity check failed.");
    }

    /// @brief Shrinks the backing allocation to the smallest power of two fitting `size()`, or frees it if empty.
    constexpr void shrinkToFit() noexcept
    {
        if (m_size == 0u)
        {
            reset();
            return;
        }

        const SizeType targetCapacity = normalizeCapacity(m_size);
        if (targetCapacity > 0u && targetCapacity < m_capacity)
        {
            (void)tryReallocateBuffer(targetCapacity);
        }
    }

    /// @brief Destroys all queued elements while retaining the allocated ring buffer capacity.
    constexpr void clear() noexcept
    {
        if (m_size > 0u)
        {
            const container::detail::RingSpanSizes spans =
                container::detail::splitRingCount(m_head, m_size, m_capacity);
            destructSpan(m_data + m_head, spans.firstCount);
            if (spans.secondCount > 0u)
            {
                destructSpan(m_data, spans.secondCount);
            }
            m_size = 0u;
        }
        m_head = 0u;
    }

    /// @brief Destroys all queued elements and returns the ring buffer to `m_allocator`.
    constexpr void reset() noexcept
    {
        clear();
        if (m_data != nullptr)
        {
            deallocateRaw(m_data, m_capacity);
            m_data = nullptr;
        }
        m_capacity = 0u;
        m_head = 0u;
    }

public:
    /// @brief Checks whether all active elements occupy one contiguous memory range without wrapping.
    /// @return True if empty or `m_head + m_size <= m_capacity`, false if wrapped around the buffer end.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isLinear() const noexcept
    {
        return m_size == 0u || (m_head + m_size) <= m_capacity;
    }

    /// @brief Rearranges all active elements contiguously starting at slot `0` (`m_head == 0`).
    /// @details Shifts un-wrapped spans left in place. When wrapped for an `IsRelocatable<InT>` type at runtime,
    ///          rearranges the ring completely in place with zero heap allocation and zero reads from uninitialized
    ///          gap slots.
    constexpr void linearize() noexcept
    {
        if (m_size == 0u)
        {
            m_head = 0u;
            return;
        }

        if (m_head == 0u)
        {
            return;
        }

        if (isLinear())
        {
            if constexpr (gp::concepts::IsRelocatable<InT> || std::is_move_constructible_v<InT>)
            {
                relocateSpan(m_data, m_data + m_head, m_size);
                m_head = 0u;
            }
            else
            {
                GP_ASSERT(false, "Queue::linearize() cannot move a non-movable element type.");
            }
            return;
        }

        if not consteval
        {
            if constexpr (gp::concepts::IsRelocatable<InT>)
            {
                const container::detail::RingSpanSizes spans =
                    container::detail::splitRingCount(m_head, m_size, m_capacity);
                const SizeType gap = m_capacity - m_size;

                if (gap == 0u)
                {
                    container::detail::rotateRelocatableLeft(m_data, m_capacity, m_head);
                    m_head = 0u;
                }
                else if (m_size <= gap)
                {
                    container::detail::linearizeWrappedRelocatableLargeGap(
                        m_data, m_head, m_size, spans.firstCount, spans.secondCount
                    );
                    m_head = 0u;
                }
                else
                {
                    gp::memory::moveMemory(m_data + gap, m_data, spans.secondCount * sizeof(InT));
                    container::detail::rotateRelocatableLeft(m_data + gap, m_size, spans.secondCount);
                    gp::memory::moveMemory(m_data, m_data + gap, m_size * sizeof(InT));
                    m_head = 0u;
                }
                return;
            }
        }

        const bool ok = tryReallocateBuffer(m_capacity);
        GP_ASSERT(ok, "Queue::linearize() reallocation failed.");
    }

    /// @brief Outputs up to two contiguous mutable `gp::VectorView` spans covering all live elements in FIFO order.
    /// @details Enables zero-copy streaming I/O, DMA staging, or batch inspection without linearizing.
    /// @param[out] outFirst View covering `[m_head .. min(m_head + m_size, m_capacity))`.
    /// @param[out] outSecond View covering wrapped elements `[0 .. secondCount)`, or empty if un-wrapped.
    constexpr void getSpans(ViewType& outFirst, ViewType& outSecond) noexcept
    {
        if (m_size == 0u)
        {
            outFirst = ViewType{};
            outSecond = ViewType{};
            return;
        }

        const container::detail::RingSpanSizes spans = container::detail::splitRingCount(m_head, m_size, m_capacity);
        outFirst = ViewType(m_data + m_head, spans.firstCount);
        outSecond = (spans.secondCount > 0u) ? ViewType(m_data, spans.secondCount) : ViewType{};
    }

    /// @brief Outputs up to two contiguous read-only `gp::ConstVectorView` spans covering all live elements in FIFO
    ///        order.
    /// @param[out] outFirst Read-only view covering `[m_head .. min(m_head + m_size, m_capacity))`.
    /// @param[out] outSecond Read-only view covering wrapped elements `[0 .. secondCount)`, or empty if un-wrapped.
    constexpr void getSpans(ConstViewType& outFirst, ConstViewType& outSecond) const noexcept
    {
        if (m_size == 0u)
        {
            outFirst = ConstViewType{};
            outSecond = ConstViewType{};
            return;
        }

        const container::detail::RingSpanSizes spans = container::detail::splitRingCount(m_head, m_size, m_capacity);
        outFirst = ConstViewType(m_data + m_head, spans.firstCount);
        outSecond = (spans.secondCount > 0u) ? ConstViewType(m_data, spans.secondCount) : ConstViewType{};
    }

    /// @brief Outputs up to two contiguous mutable `gp::VectorView` spans covering uninitialized free tail slots.
    /// @details Designed for two-phase zero-copy DMA, file I/O, or socket reads directly into the ring buffer: write
    ///          `N <= outFirst.size() + outSecond.size()` trivial elements into these spans, then call
    ///          `commitWrite(N)`.
    /// @param[out] outFirst Writable view starting at the physical tail slot.
    /// @param[out] outSecond Writable wrapped view starting at slot `0`, or empty if free space does not wrap.
    constexpr void getWriteSpans(ViewType& outFirst, ViewType& outSecond) noexcept
        requires gp::concepts::IsTriviallyConstructible<InT>
    {
        const SizeType freeCount = m_capacity - m_size;
        if (freeCount == 0u)
        {
            outFirst = ViewType{};
            outSecond = ViewType{};
            return;
        }

        const SizeType tailPhysical = physicalIndex(m_size);
        const container::detail::RingSpanSizes spans =
            container::detail::splitRingCount(tailPhysical, freeCount, m_capacity);
        outFirst = ViewType(m_data + tailPhysical, spans.firstCount);
        outSecond = (spans.secondCount > 0u) ? ViewType(m_data, spans.secondCount) : ViewType{};
    }

    /// @brief Ensures at least `minFreeSpace` free tail slots exist and outputs their writable `gp::VectorView` spans.
    /// @param[in] minFreeSpace Minimum number of free tail slots required.
    /// @param[out] outFirst Writable view starting at the physical tail slot.
    /// @param[out] outSecond Writable wrapped view starting at slot `0`, or empty if free space does not wrap.
    /// @return True if `freeSpace() >= minFreeSpace`, false if growth failed (leaving outputs empty).
    [[nodiscard]] constexpr bool
        tryPrepareWrite(const SizeType minFreeSpace, ViewType& outFirst, ViewType& outSecond) noexcept
        requires gp::concepts::IsTriviallyConstructible<InT>
    {
        if (minFreeSpace > (kMaxCapacity - m_size)) [[unlikely]]
        {
            outFirst = ViewType{};
            outSecond = ViewType{};
            return false;
        }

        const SizeType required = m_size + minFreeSpace;
        if (required > m_capacity)
        {
            if (!tryGrowForCapacity(required)) [[unlikely]]
            {
                outFirst = ViewType{};
                outSecond = ViewType{};
                return false;
            }
        }

        getWriteSpans(outFirst, outSecond);
        return true;
    }

    /// @brief Publishes `count` trivial elements previously written into the spans returned by `getWriteSpans()`.
    /// @param[in] count Number of elements written into the free tail spans (`<= freeSpace()`).
    constexpr void commitWrite(const SizeType count) noexcept requires gp::concepts::IsTriviallyConstructible<InT>
    {
        GP_ASSERT(count <= freeSpace(), "Queue::commitWrite() count exceeds available freeSpace().");
        m_size += count;
    }

    /// @brief Returns a single contiguous mutable view over the queue when `isLinear()` is true.
    /// @note Call `linearize()` first if the ring may be wrapped.
    /// @return Contiguous `gp::VectorView<InT>` covering all queued elements.
    [[nodiscard]] constexpr ViewType asView() noexcept
    {
        GP_ASSERT(isLinear(), "Queue::asView() requires a linearized queue (call linearize() first).");
        return (m_size > 0u) ? ViewType(m_data + m_head, m_size) : ViewType{};
    }

    /// @brief Returns a single contiguous read-only view over the queue when `isLinear()` is true.
    /// @note Call `linearize()` first if the ring may be wrapped.
    /// @return Contiguous `gp::ConstVectorView<InT>` covering all queued elements.
    [[nodiscard]] constexpr ConstViewType asView() const noexcept
    {
        GP_ASSERT(isLinear(), "Queue::asView() requires a linearized queue (call linearize() first).");
        return (m_size > 0u) ? ConstViewType(m_data + m_head, m_size) : ConstViewType{};
    }

public:
    /// @brief Visits every queued element in FIFO order across up to two contiguous spans with zero wraparound masking.
    /// @details Intended for telemetry, debug inspection, or in-place element mutation without popping. Callbacks must
    ///          not structurally resize or pop from `*this` during traversal.
    /// @tparam InCallable Invocable type accepting `Reference`.
    /// @param[in,out] func Callable invoked once per queued element from front to back.
    template <typename InCallable>
    requires std::invocable<InCallable&, Reference> constexpr void forEach(InCallable&& func) noexcept
    {
        const SizeType initialSize = m_size;
        ViewType firstSpan;
        ViewType secondSpan;
        getSpans(firstSpan, secondSpan);

        for (SizeType i = 0u; i < firstSpan.size(); ++i)
        {
            func(firstSpan[i]);
        }
        for (SizeType i = 0u; i < secondSpan.size(); ++i)
        {
            func(secondSpan[i]);
        }
        GP_ASSERT(m_size == initialSize, "Queue::forEach() callback must not structurally mutate the queue.");
    }

    /// @brief Visits every queued element in FIFO order (`const` overload) with zero wraparound masking.
    /// @tparam InCallable Invocable type accepting `ConstReference`.
    /// @param[in,out] func Callable invoked once per queued element from front to back.
    template <typename InCallable>
    requires std::invocable<InCallable&, ConstReference> constexpr void forEach(InCallable&& func) const noexcept
    {
        ConstViewType firstSpan;
        ConstViewType secondSpan;
        getSpans(firstSpan, secondSpan);

        for (SizeType i = 0u; i < firstSpan.size(); ++i)
        {
            func(firstSpan[i]);
        }
        for (SizeType i = 0u; i < secondSpan.size(); ++i)
        {
            func(secondSpan[i]);
        }
    }

    /// @brief Checks whether any queued element compares equal to `value`.
    /// @details Scans up to two contiguous ring spans directly so compilers can auto-vectorize without per-element
    ///          bitmask wraparound.
    /// @param[in] value Target value to search for in FIFO order.
    /// @return True if an equal element exists in the queue, false otherwise.
    [[nodiscard]] constexpr bool contains(const InT& value) const noexcept
        requires gp::concepts::IsEqualityComparable<InT>
    {
        ConstViewType firstSpan;
        ConstViewType secondSpan;
        getSpans(firstSpan, secondSpan);

        for (SizeType i = 0u; i < firstSpan.size(); ++i)
        {
            if (firstSpan[i] == value)
            {
                return true;
            }
        }
        for (SizeType i = 0u; i < secondSpan.size(); ++i)
        {
            if (secondSpan[i] == value)
            {
                return true;
            }
        }
        return false;
    }

    /// @brief Streams all elements in logical FIFO order plus trailing length framing into `hasher`.
    /// @tparam InHasher Concrete streaming hasher type (`gp::hashing::hash()` / `hashOf()`).
    /// @param[in,out] hasher Target hash accumulator.
    template <typename InHasher>
    constexpr void hashAppend(InHasher& hasher) const noexcept
    {
        ConstViewType firstSpan;
        ConstViewType secondSpan;
        getSpans(firstSpan, secondSpan);

        for (SizeType i = 0u; i < firstSpan.size(); ++i)
        {
            hasher.append(firstSpan[i]);
        }
        for (SizeType i = 0u; i < secondSpan.size(); ++i)
        {
            hasher.append(secondSpan[i]);
        }
        hasher.append(static_cast<gp::UInt64>(m_size));
    }

    /// @brief Returns a mutable reference to the bound allocator instance.
    /// @return Reference to `m_allocator`.
    [[nodiscard]] constexpr InAllocator& getAllocator() noexcept
    {
        return m_allocator;
    }

    /// @brief Returns a const reference to the bound allocator instance.
    /// @return Const reference to `m_allocator`.
    [[nodiscard]] constexpr const InAllocator& getAllocator() const noexcept
    {
        return m_allocator;
    }

    /// @brief Exchanges contents with `other` in O(1) when allocators compare equal, or via element moves otherwise.
    /// @param[in,out] other Target queue to swap with.
    constexpr void swap(Queue& other) noexcept
    {
        if (this == &other)
        {
            return;
        }

        if (m_allocator == other.m_allocator)
        {
            std::swap(m_data, other.m_data);
            std::swap(m_head, other.m_head);
            std::swap(m_size, other.m_size);
            std::swap(m_capacity, other.m_capacity);
            return;
        }

        Queue temp(std::move(*this));
        *this = std::move(other);
        other = std::move(temp);
    }

public:
    /// @brief Compares two queues (including across allocator types) for element-wise FIFO equality.
    /// @tparam InOtherAllocator Right-hand queue's allocator type.
    /// @param[in] other Queue to compare against.
    /// @return True if sizes and every corresponding element compare equal, false otherwise.
    template <gp::concepts::IsAllocator InOtherAllocator>
    requires gp::concepts::IsEqualityComparable<InT>
    [[nodiscard]] constexpr bool operator==(const Queue<InT, InOtherAllocator>& other) const noexcept
    {
        if (m_size != other.m_size)
        {
            return false;
        }

        const SizeType maskA = mask();
        const SizeType maskB = other.mask();
        for (SizeType i = 0u; i < m_size; ++i)
        {
            if (!(m_data[(m_head + i) & maskA] == other.m_data[(other.m_head + i) & maskB]))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Performs lexicographical three-way comparison against another queue in FIFO order.
    /// @tparam InOtherAllocator Right-hand queue's allocator type.
    /// @tparam InElemT Element type alias used for concept evaluation.
    /// @param[in] other Queue to compare against.
    /// @return Three-way comparison ordering result matching `InT`.
    template <gp::concepts::IsAllocator InOtherAllocator, typename InElemT = InT>
    requires gp::concepts::IsThreeWayComparable<InElemT>
    [[nodiscard]] constexpr std::compare_three_way_result_t<InElemT>
        operator<=>(const Queue<InT, InOtherAllocator>& other) const noexcept
    {
        const SizeType commonSize = (m_size < other.m_size) ? m_size : other.m_size;
        const SizeType maskA = mask();
        const SizeType maskB = other.mask();
        for (SizeType i = 0u; i < commonSize; ++i)
        {
            const std::compare_three_way_result_t<InElemT> cmp =
                (m_data[(m_head + i) & maskA] <=> other.m_data[(other.m_head + i) & maskB]);
            if (cmp != 0)
            {
                return cmp;
            }
        }
        return m_size <=> other.m_size;
    }

private:
    /// @brief Returns the bitmask `m_capacity - 1` (or `0` when unallocated).
    /// @return Wraparound bitmask.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType mask() const noexcept
    {
        return (m_capacity > 0u) ? (m_capacity - 1u) : 0u;
    }

    /// @brief Maps a logical offset `logicalIndex` in `[0, m_capacity)` into its physical ring slot index.
    /// @param[in] logicalIndex Logical distance from `m_head`.
    /// @return Physical array index inside `m_data`.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr SizeType physicalIndex(const SizeType logicalIndex) const noexcept
    {
        return (m_head + logicalIndex) & mask();
    }

    /// @brief Checks whether `ptr` points within the currently allocated backing buffer `[m_data, m_data +
    /// m_capacity)`.
    /// @param[in] ptr Candidate pointer to test.
    /// @return True if `ptr` lies inside `m_data`, false otherwise.
    [[nodiscard]] GP_FORCEINLINE_HINT constexpr bool isPointerInBuffer(const ConstPointer ptr) const noexcept
    {
        if (m_data == nullptr || ptr == nullptr)
        {
            return false;
        }

        if consteval
        {
            for (SizeType i = 0u; i < m_capacity; ++i)
            {
                if (ptr == (m_data + i))
                {
                    return true;
                }
            }
            return false;
        }
        else
        {
            const gp::UIntPtr target = reinterpret_cast<gp::UIntPtr>(ptr);
            const gp::UIntPtr bufStart = reinterpret_cast<gp::UIntPtr>(m_data);
            const gp::UIntPtr bufEnd = bufStart + (m_capacity * sizeof(InT));
            return target >= bufStart && target < bufEnd;
        }
    }

    /// @brief Normalizes a requested element count to a valid power-of-two capacity (`0` on overflow).
    /// @param[in] minCapacity Minimum required element count.
    /// @return Power-of-two target capacity, or `0` if `minCapacity == 0` or exceeds `kMaxCapacity`.
    [[nodiscard]] constexpr SizeType normalizeCapacity(const SizeType minCapacity) const noexcept
    {
        if (minCapacity == 0u || minCapacity > kMaxCapacity)
        {
            return 0u;
        }

        if constexpr (kInlineElementCapacity > 0u)
        {
            if (minCapacity <= kInlineElementCapacity)
            {
                return kInlineElementCapacity;
            }
            if constexpr (kIsFixedAllocator)
            {
                return 0u;
            }
        }

        const SizeType clamped = (minCapacity < kDefaultInitialCapacity) ? kDefaultInitialCapacity : minCapacity;
        if (clamped > kMaxCapacity)
        {
            return 0u;
        }
        return gp::math::roundUpToPowerOfTwo(clamped);
    }

    /// @brief Allocates storage for `slotCount` elements via `std::allocator` in `constexpr` or `m_allocator` at
    ///        runtime.
    /// @param[in] slotCount Power-of-two element capacity to allocate.
    /// @return Pointer to allocated storage, or `nullptr` on failure.
    [[nodiscard]] constexpr Pointer allocateRaw(const SizeType slotCount) noexcept
    {
        if consteval
        {
            if constexpr (kIsFixedAllocator)
            {
                if (slotCount > kInlineElementCapacity)
                {
                    return nullptr;
                }
            }
            std::allocator<InT> constexprAlloc;
            return constexprAlloc.allocate(slotCount);
        }
        else
        {
            return static_cast<Pointer>(m_allocator.allocate(slotCount * sizeof(InT), kAllocAlignment));
        }
    }

    /// @brief Frees storage for `slotCount` elements via `std::allocator` in `constexpr` or `m_allocator` at runtime.
    /// @param[in] ptr Buffer pointer previously returned by `allocateRaw()`.
    /// @param[in] slotCount Exact slot capacity passed to allocation.
    constexpr void deallocateRaw(const Pointer ptr, const SizeType slotCount) noexcept
    {
        if consteval
        {
            std::allocator<InT> constexprAlloc;
            constexprAlloc.deallocate(ptr, slotCount);
        }
        else
        {
            m_allocator.deallocate(ptr, slotCount * sizeof(InT), kAllocAlignment);
        }
    }

    /// @brief Constructs one `InT` at `slot` using `std::construct_at` in `constexpr` or placement `new` at runtime.
    /// @tparam InArgs Constructor argument types.
    /// @param[out] slot Uninitialized destination slot.
    /// @param[in,out] args Constructor arguments.
    template <typename... InArgs>
    static GP_FORCEINLINE_HINT constexpr void constructAt(const Pointer slot, InArgs&&... args) noexcept
    {
        if consteval
        {
            std::construct_at(slot, std::forward<InArgs>(args)...);
        }
        else
        {
            ::new (static_cast<void*>(slot)) InT(std::forward<InArgs>(args)...);
        }
    }

    /// @brief Destructs one `InT` at `slot`.
    /// @param[in,out] slot Live element slot.
    static GP_FORCEINLINE_HINT constexpr void destructAt(const Pointer slot) noexcept
    {
        if consteval
        {
            std::destroy_at(slot);
        }
        else
        {
            gp::memory::destructItem(slot);
        }
    }

    /// @brief Destructs a contiguous span of `count` elements starting at `elements`.
    /// @param[in,out] elements Start of live range.
    /// @param[in] count Number of elements to destroy.
    static GP_FORCEINLINE_HINT constexpr void destructSpan(const Pointer elements, const SizeType count) noexcept
    {
        if (count == 0u || elements == nullptr)
        {
            return;
        }

        if consteval
        {
            for (SizeType i = 0u; i < count; ++i)
            {
                std::destroy_at(elements + i);
            }
        }
        else
        {
            gp::memory::destructItems(elements, count);
        }
    }

    /// @brief Default-constructs a contiguous span of `count` elements (`std::construct_at` in `constexpr`,
    ///        `defaultConstructItems` at runtime).
    /// @param[out] destination Uninitialized destination range.
    /// @param[in] count Number of elements to construct.
    static GP_FORCEINLINE_HINT constexpr void
        defaultConstructSpan(const Pointer destination, const SizeType count) noexcept
    {
        if (count == 0u || destination == nullptr)
        {
            return;
        }

        if consteval
        {
            for (SizeType i = 0u; i < count; ++i)
            {
                std::construct_at(destination + i);
            }
        }
        else
        {
            gp::memory::defaultConstructItems<InT>(destination, count);
        }
    }

    /// @brief Copy-constructs `count` elements from `source` into uninitialized `destination`.
    /// @param[out] destination Uninitialized destination range.
    /// @param[in] source Contiguous source elements.
    /// @param[in] count Number of elements to copy.
    static GP_FORCEINLINE_HINT constexpr void
        copyConstructSpan(const Pointer destination, const ConstPointer source, const SizeType count) noexcept
    {
        if (count == 0u || destination == nullptr || source == nullptr)
        {
            return;
        }

        if consteval
        {
            for (SizeType i = 0u; i < count; ++i)
            {
                std::construct_at(destination + i, source[i]);
            }
        }
        else
        {
            gp::memory::constructItems<InT, InT>(destination, source, count);
        }
    }

    /// @brief Move-constructs `count` elements from `source` into uninitialized `destination`.
    /// @param[out] destination Uninitialized destination range.
    /// @param[in,out] source Contiguous source elements.
    /// @param[in] count Number of elements to move.
    static GP_FORCEINLINE_HINT constexpr void
        moveConstructSpan(const Pointer destination, const Pointer source, const SizeType count) noexcept
        requires std::is_move_constructible_v<InT>
    {
        if (count == 0u || destination == nullptr || source == nullptr)
        {
            return;
        }

        if consteval
        {
            if (destination > source && destination < (source + count))
            {
                for (SizeType i = count; i > 0u; --i)
                {
                    const SizeType index = i - 1u;
                    std::construct_at(destination + index, std::move(source[index]));
                }
            }
            else
            {
                for (SizeType i = 0u; i < count; ++i)
                {
                    std::construct_at(destination + i, std::move(source[i]));
                }
            }
        }
        else
        {
            gp::memory::moveConstructItems<InT>(destination, source, count);
        }
    }

    /// @brief Destructively relocates `count` elements from `source` into `destination` (supporting left-shift
    /// overlap).
    /// @param[out] destination Destination buffer (`destination <= source` when overlapping).
    /// @param[in,out] source Source live range.
    /// @param[in] count Number of elements to relocate.
    static GP_FORCEINLINE_HINT constexpr void
        relocateSpan(const Pointer destination, const Pointer source, const SizeType count) noexcept
    {
        if (count == 0u || destination == nullptr || source == nullptr)
        {
            return;
        }

        if consteval
        {
            for (SizeType i = 0u; i < count; ++i)
            {
                std::construct_at(destination + i, std::move(source[i]));
                std::destroy_at(source + i);
            }
        }
        else
        {
            gp::memory::relocateConstructItems<InT, InT>(destination, source, count);
        }
    }

    /// @brief Attempts to grow ring capacity to fit at least `minRequired` elements.
    /// @param[in] minRequired Minimum element count needed.
    /// @return True if `m_capacity >= minRequired`, false if overflow or allocation fails.
    [[nodiscard]] constexpr bool tryGrowForCapacity(const SizeType minRequired) noexcept
    {
        if (minRequired > kMaxCapacity) [[unlikely]]
        {
            return false;
        }

        if constexpr (kIsFixedAllocator)
        {
            if (minRequired > kInlineElementCapacity) [[unlikely]]
            {
                return false;
            }
        }

        SizeType targetCap = 0u;
        if (m_capacity == 0u)
        {
            targetCap = normalizeCapacity(minRequired);
        }
        else
        {
            const SizeType doubled = (m_capacity <= (kMaxCapacity / 2u)) ? (m_capacity * 2u) : kMaxCapacity;
            targetCap = (doubled >= minRequired) ? doubled : normalizeCapacity(minRequired);
        }

        if (targetCap == 0u || targetCap < minRequired) [[unlikely]]
        {
            return false;
        }
        return tryReallocateBuffer(targetCap);
    }

    /// @brief Attempts to reallocate or linearize the ring buffer to `targetCapacity` slots at `m_head = 0`.
    /// @param[in] targetCapacity Desired power-of-two slot count (`>= m_size`).
    /// @return True on success, false if the allocator rejects the request (leaving `*this` unchanged).
    [[nodiscard]] constexpr bool tryReallocateBuffer(const SizeType targetCapacity) noexcept
    {
        GP_ASSERT(targetCapacity >= m_size && gp::math::isPowerOfTwo(targetCapacity), "Invalid Queue target capacity.");

        if (m_data == nullptr)
        {
            const Pointer freshData = allocateRaw(targetCapacity);
            if (freshData == nullptr) [[unlikely]]
            {
                return false;
            }
            m_data = freshData;
            m_capacity = targetCapacity;
            m_head = 0u;
            return true;
        }

        if not consteval
        {
            const SizeType newBytes = targetCapacity * sizeof(InT);
            if (m_size == 0u)
            {
                const Pointer resized = static_cast<Pointer>(
                    m_allocator.reallocate(m_data, m_capacity * sizeof(InT), newBytes, kAllocAlignment)
                );
                if (resized == nullptr) [[unlikely]]
                {
                    return false;
                }
                m_data = resized;
                m_capacity = targetCapacity;
                m_head = 0u;
                return true;
            }

            // Fast path for relocatable buffers: resize through `reallocate()` so `LinearAllocator`,
            // `ThreadScratchAllocator`, and `InlineAllocator` expand or shrink in place without stranding blocks.
            if constexpr (gp::concepts::IsRelocatable<InT>)
            {
                const SizeType oldCap = m_capacity;
                const bool wrapped = (m_head + m_size) > oldCap;
                const container::detail::RingSpanSizes spans =
                    container::detail::splitRingCount(m_head, m_size, oldCap);

                if (targetCapacity > oldCap)
                {
                    const Pointer resized = static_cast<Pointer>(
                        m_allocator.reallocate(m_data, oldCap * sizeof(InT), newBytes, kAllocAlignment)
                    );
                    if (resized == nullptr) [[unlikely]]
                    {
                        return false;
                    }
                    m_data = resized;
                    m_capacity = targetCapacity;

                    if (wrapped)
                    {
                        // `targetCapacity >= 2 * oldCap` and `secondCount < oldCap`, so `[oldCap, oldCap +
                        // secondCount)` never overlaps `[0, oldCap)`.
                        gp::memory::moveMemory(m_data + oldCap, m_data, spans.secondCount * sizeof(InT));
                    }
                    if (m_head > 0u)
                    {
                        gp::memory::moveMemory(m_data, m_data + m_head, m_size * sizeof(InT));
                        m_head = 0u;
                    }
                    return true;
                }

                if (!wrapped)
                {
                    if (m_head > 0u)
                    {
                        gp::memory::moveMemory(m_data, m_data + m_head, m_size * sizeof(InT));
                        m_head = 0u;
                    }
                    return tryShrinkRelocatableStorage(oldCap, targetCapacity, newBytes);
                }

                if (m_size <= (oldCap / 2u))
                {
                    container::detail::linearizeWrappedRelocatableLargeGap(
                        m_data, m_head, m_size, spans.firstCount, spans.secondCount
                    );
                    m_head = 0u;
                    return tryShrinkRelocatableStorage(oldCap, targetCapacity, newBytes);
                }
            }
        }
        else
        {
            if (m_size == 0u)
            {
                const Pointer freshData = allocateRaw(targetCapacity);
                if (freshData == nullptr) [[unlikely]]
                {
                    return false;
                }
                deallocateRaw(m_data, m_capacity);
                m_data = freshData;
                m_capacity = targetCapacity;
                m_head = 0u;
                return true;
            }
        }

        if constexpr (gp::concepts::IsRelocatable<InT> || std::is_move_constructible_v<InT>)
        {
            const Pointer newData = allocateRaw(targetCapacity);
            if (newData == nullptr) [[unlikely]]
            {
                return false;
            }

            const container::detail::RingSpanSizes spans =
                container::detail::splitRingCount(m_head, m_size, m_capacity);
            relocateSpan(newData, m_data + m_head, spans.firstCount);
            if (spans.secondCount > 0u)
            {
                relocateSpan(newData + spans.firstCount, m_data, spans.secondCount);
            }

            deallocateRaw(m_data, m_capacity);
            m_data = newData;
            m_capacity = targetCapacity;
            m_head = 0u;
            return true;
        }
        else
        {
            return false;
        }
    }

    /// @brief Shrinks an already linearized relocatable ring buffer in place when `targetCapacity < oldCap`.
    /// @param[in] oldCap Previous ring slot capacity.
    /// @param[in] targetCapacity Desired smaller power-of-two capacity.
    /// @param[in] newBytes Target byte size (`targetCapacity * sizeof(InT)`).
    /// @return True if shrunk or unchanged, false if `reallocate()` failed.
    [[nodiscard]] bool tryShrinkRelocatableStorage(
        const SizeType oldCap, const SizeType targetCapacity, const SizeType newBytes
    ) noexcept
    {
        if (targetCapacity == oldCap)
        {
            return true;
        }
        const Pointer shrunk =
            static_cast<Pointer>(m_allocator.reallocate(m_data, oldCap * sizeof(InT), newBytes, kAllocAlignment));
        if (shrunk == nullptr) [[unlikely]]
        {
            return false;
        }
        m_data = shrunk;
        m_capacity = targetCapacity;
        return true;
    }

    /// @brief Constructs `count` elements from `source` into the ring starting at `startPhysical`, splitting on wrap.
    /// @param[in] startPhysical Starting physical ring slot index.
    /// @param[in] source Contiguous source element array.
    /// @param[in] count Number of elements to construct.
    constexpr void
        writeSplitRingConstruct(const SizeType startPhysical, const ConstPointer source, const SizeType count) noexcept
    {
        const container::detail::RingSpanSizes spans =
            container::detail::splitRingCount(startPhysical, count, m_capacity);
        copyConstructSpan(m_data + startPhysical, source, spans.firstCount);
        if (spans.secondCount > 0u) [[unlikely]]
        {
            copyConstructSpan(m_data, source + spans.firstCount, spans.secondCount);
        }
    }

    /// @brief Move-constructs `count` elements from `source` into the ring starting at `startPhysical`, splitting on
    ///        wrap.
    /// @param[in] startPhysical Starting physical ring slot index.
    /// @param[in,out] source Contiguous mutable source element array.
    /// @param[in] count Number of elements to move-construct.
    constexpr void
        writeSplitRingMoveConstruct(const SizeType startPhysical, const Pointer source, const SizeType count) noexcept
        requires std::is_move_constructible_v<InT>
    {
        const container::detail::RingSpanSizes spans =
            container::detail::splitRingCount(startPhysical, count, m_capacity);
        moveConstructSpan(m_data + startPhysical, source, spans.firstCount);
        if (spans.secondCount > 0u) [[unlikely]]
        {
            moveConstructSpan(m_data, source + spans.firstCount, spans.secondCount);
        }
    }

    /// @brief Copies all elements from another queue in logical FIFO order using up to two span copies.
    /// @tparam InOtherQueue Source queue instantiation.
    /// @param[in] other Source queue to copy from.
    template <typename InOtherQueue>
    constexpr void copyElementsFrom(const InOtherQueue& other) noexcept
    {
        if (other.m_size == 0u)
        {
            return;
        }

        if (!tryReserve(other.m_size)) [[unlikely]]
        {
            GP_ASSERT(false, "Queue::copyElementsFrom() allocation failed.");
            return;
        }

        ConstViewType firstSpan;
        ConstViewType secondSpan;
        other.getSpans(firstSpan, secondSpan);

        copyConstructSpan(m_data, firstSpan.data(), firstSpan.size());
        if (!secondSpan.isEmpty())
        {
            copyConstructSpan(m_data + firstSpan.size(), secondSpan.data(), secondSpan.size());
        }
        m_head = 0u;
        m_size = other.m_size;
    }

    /// @brief Moves all elements from another queue into `*this` in logical FIFO order.
    /// @param[in,out] other Source queue to move elements from.
    constexpr void moveElementsFrom(Queue& other) noexcept
    {
        if (other.m_size == 0u)
        {
            return;
        }

        if constexpr (std::is_move_constructible_v<InT>)
        {
            if (!tryReserve(other.m_size)) [[unlikely]]
            {
                GP_ASSERT(false, "Queue::moveElementsFrom() allocation failed.");
                return;
            }

            ViewType firstSpan;
            ViewType secondSpan;
            other.getSpans(firstSpan, secondSpan);

            moveConstructSpan(m_data, firstSpan.data(), firstSpan.size());
            if (!secondSpan.isEmpty())
            {
                moveConstructSpan(m_data + firstSpan.size(), secondSpan.data(), secondSpan.size());
            }
            m_head = 0u;
            m_size = other.m_size;
        }
        else
        {
            GP_ASSERT(false, "Queue cannot move non-movable elements across unequal allocators.");
        }
    }

    /// @brief Steals internal buffer pointers from `other` in O(1) time.
    /// @param[in,out] other Source queue left empty after transfer.
    constexpr void stealFrom(Queue& other) noexcept
    {
        m_data = other.m_data;
        m_head = other.m_head;
        m_size = other.m_size;
        m_capacity = other.m_capacity;

        other.m_data = nullptr;
        other.m_head = 0u;
        other.m_size = 0u;
        other.m_capacity = 0u;
    }

private:
    Pointer m_data{ nullptr };
    SizeType m_head{ 0u };
    SizeType m_size{ 0u };
    SizeType m_capacity{ 0u };
    GP_NO_UNIQUE_ADDRESS InAllocator m_allocator{};
};

/// @brief Swaps two `Queue` instances via `lhs.swap(rhs)`.
/// @tparam InT Element type.
/// @tparam InAllocator Allocator type.
/// @param[in,out] lhs First queue.
/// @param[in,out] rhs Second queue.
template <typename InT, gp::concepts::IsAllocator InAllocator>
inline constexpr void swap(Queue<InT, InAllocator>& lhs, Queue<InT, InAllocator>& rhs) noexcept
{
    lhs.swap(rhs);
}

static_assert(
    sizeof(Queue<gp::Int32>) == 32u, "gp::Queue with stateless DefaultAllocator must occupy exactly 32 bytes."
);

}   // namespace gp

namespace gp::concepts
{

namespace detail
{

template <typename InType>
constexpr bool IsQueueV = false;

template <typename InT, typename InAllocator>
constexpr bool IsQueueV<gp::Queue<InT, InAllocator>> = true;

}   // namespace detail

/// @brief Concept satisfied by any instantiation of `gp::Queue`.
/// @tparam InType Candidate type to test.
template <typename InType>
concept IsQueue = detail::IsQueueV<std::remove_cvref_t<InType>>;

/// @brief Specialization enabling bitwise relocation of `gp::Queue` when its allocator is bitwise relocatable.
/// @tparam InT Element type.
/// @tparam InAllocator Allocator type.
template <typename InT, typename InAllocator>
struct IsRelocatableTrait<gp::Queue<InT, InAllocator>>
    : std::bool_constant<std::is_move_constructible_v<InAllocator> && IsRelocatable<InAllocator>>
{};

}   // namespace gp::concepts
