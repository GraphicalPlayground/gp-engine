// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#include "containers/queues/Queue.hpp"
#include "containers/strings/String.hpp"
#include "hashing/HashOf.hpp"
#include "hashing/XxHash.hpp"
#include "memory/allocators/AlignedHeapAllocator.hpp"
#include "memory/allocators/FixedBufferAllocator.hpp"
#include "memory/allocators/InlineAllocator.hpp"
#include "memory/allocators/LinearAllocator.hpp"
#include "memory/allocators/PolymorphicAllocator.hpp"
#include "memory/allocators/ThreadScratchAllocator.hpp"
#include "memory/pointers/UniquePtr.hpp"
#include <compare>
#include <gtest/gtest.h>
#include <initializer_list>
#include <iterator>
#include <utility>

namespace gp::tests
{

namespace
{

struct QueueTracker
{
    static inline gp::Int32 s_constructCount{ 0 };
    static inline gp::Int32 s_copyCount{ 0 };
    static inline gp::Int32 s_moveCount{ 0 };
    static inline gp::Int32 s_copyAssignCount{ 0 };
    static inline gp::Int32 s_moveAssignCount{ 0 };
    static inline gp::Int32 s_destructCount{ 0 };

    static void reset() noexcept
    {
        s_constructCount = 0;
        s_copyCount = 0;
        s_moveCount = 0;
        s_copyAssignCount = 0;
        s_moveAssignCount = 0;
        s_destructCount = 0;
    }

    static gp::Int32 totalCreated() noexcept
    {
        return s_constructCount + s_copyCount + s_moveCount;
    }

    gp::Int32 id{ 0 };
    gp::Int32 tag{ 0 };
    bool alive{ true };

    QueueTracker() noexcept
        : id(0)
        , tag(0)
    {
        ++s_constructCount;
    }

    explicit QueueTracker(const gp::Int32 inId, const gp::Int32 inTag = 0) noexcept
        : id(inId)
        , tag(inTag)
    {
        ++s_constructCount;
    }

    QueueTracker(const QueueTracker& other) noexcept
        : id(other.id)
        , tag(other.tag)
    {
        ++s_copyCount;
    }

    QueueTracker(QueueTracker&& other) noexcept
        : id(other.id)
        , tag(other.tag)
    {
        other.id = -1;
        other.tag = -1;
        ++s_moveCount;
    }

    QueueTracker& operator=(const QueueTracker& other) noexcept
    {
        id = other.id;
        tag = other.tag;
        ++s_copyAssignCount;
        return *this;
    }

    QueueTracker& operator=(QueueTracker&& other) noexcept
    {
        id = other.id;
        tag = other.tag;
        other.id = -1;
        other.tag = -1;
        ++s_moveAssignCount;
        return *this;
    }

    ~QueueTracker() noexcept
    {
        alive = false;
        ++s_destructCount;
    }

    [[nodiscard]] bool operator==(const QueueTracker& other) const noexcept
    {
        return id == other.id && tag == other.tag;
    }

    [[nodiscard]] std::strong_ordering operator<=>(const QueueTracker& other) const noexcept
    {
        const std::strong_ordering idCmp = (id <=> other.id);
        if (idCmp != 0)
        {
            return idCmp;
        }
        return tag <=> other.tag;
    }
};

struct ImmovableQueueItem
{
    static inline gp::Int32 s_liveCount{ 0 };

    gp::Int32 value{ 0 };

    explicit ImmovableQueueItem(const gp::Int32 inValue) noexcept
        : value(inValue)
    {
        ++s_liveCount;
    }

    ImmovableQueueItem(const ImmovableQueueItem&) = delete;
    ImmovableQueueItem& operator=(const ImmovableQueueItem&) = delete;
    ImmovableQueueItem(ImmovableQueueItem&&) = delete;
    ImmovableQueueItem& operator=(ImmovableQueueItem&&) = delete;

    ~ImmovableQueueItem() noexcept
    {
        --s_liveCount;
    }
};

struct MoveConstructOnlyItem
{
    const gp::Int32 value;

    explicit MoveConstructOnlyItem(const gp::Int32 inValue) noexcept
        : value(inValue)
    {}

    MoveConstructOnlyItem(const MoveConstructOnlyItem&) = delete;
    MoveConstructOnlyItem& operator=(const MoveConstructOnlyItem&) = delete;

    MoveConstructOnlyItem(MoveConstructOnlyItem&& other) noexcept
        : value(other.value)
    {}

    MoveConstructOnlyItem& operator=(MoveConstructOnlyItem&&) = delete;
    ~MoveConstructOnlyItem() noexcept = default;
};

struct LargeRelocatablePod
{
    gp::UInt64 words[12]{};

    static LargeRelocatablePod make(const gp::UInt64 seed) noexcept
    {
        LargeRelocatablePod item{};
        for (gp::USize i = 0u; i < 12u; ++i)
        {
            item.words[i] = seed * 100u + static_cast<gp::UInt64>(i);
        }
        return item;
    }

    [[nodiscard]] bool operator==(const LargeRelocatablePod& other) const noexcept
    {
        for (gp::USize i = 0u; i < 12u; ++i)
        {
            if (words[i] != other.words[i])
            {
                return false;
            }
        }
        return true;
    }
};

static_assert(sizeof(LargeRelocatablePod) == 96u, "LargeRelocatablePod must exceed the 64-byte stack swap chunk.");
static_assert(gp::concepts::IsRelocatable<LargeRelocatablePod>, "LargeRelocatablePod must be relocatable.");
static_assert(!gp::concepts::IsRelocatable<QueueTracker>, "QueueTracker must be non-relocatable.");

struct SimpleInputIterator
{
    using iterator_category = std::input_iterator_tag;
    using value_type = gp::Int32;
    using difference_type = gp::ISize;
    using pointer = const gp::Int32*;
    using reference = const gp::Int32&;

    const gp::Int32* ptr{ nullptr };

    [[nodiscard]] const gp::Int32& operator*() const noexcept
    {
        return *ptr;
    }

    SimpleInputIterator& operator++() noexcept
    {
        ++ptr;
        return *this;
    }

    SimpleInputIterator operator++(int) noexcept
    {
        const SimpleInputIterator copy{ ptr };
        ++ptr;
        return copy;
    }

    [[nodiscard]] bool operator==(const SimpleInputIterator& other) const noexcept
    {
        return ptr == other.ptr;
    }
};

struct PolymorphicLinearAdapter final : public gp::memory::IAllocator
{
    gp::memory::LinearAllocator arena;

    explicit PolymorphicLinearAdapter(const gp::USize capacityBytes) noexcept
        : arena(capacityBytes)
    {}

    [[nodiscard]] virtual void* allocate(const gp::USize sizeInBytes, const gp::UInt32 alignment) noexcept override
    {
        return arena.allocate(sizeInBytes, alignment);
    }

    [[nodiscard]] virtual void* reallocate(
        void* ptr, const gp::USize oldSizeInBytes, const gp::USize newSizeInBytes, const gp::UInt32 alignment
    ) noexcept override
    {
        return arena.reallocate(ptr, oldSizeInBytes, newSizeInBytes, alignment);
    }

    virtual void deallocate(void* ptr, const gp::USize sizeInBytes, const gp::UInt32 alignment) noexcept override
    {
        arena.deallocate(ptr, sizeInBytes, alignment);
    }

    [[nodiscard]] virtual gp::USize
        getActualAllocationSize(const gp::USize requestedSize, const gp::UInt32 alignment) const noexcept override
    {
        return arena.getActualAllocationSize(requestedSize, alignment);
    }

    [[nodiscard]] virtual bool owns(const void* ptr) const noexcept override
    {
        return arena.owns(ptr);
    }
};

// Compile-time invariants
static_assert(sizeof(gp::Queue<gp::Int32>) == 32u, "gp::Queue<Int32> must be 32 bytes.");
static_assert(sizeof(gp::ScratchQueue<gp::Int32>) == 32u, "gp::ScratchQueue<Int32> must be 32 bytes.");
static_assert(sizeof(gp::AlignedQueue<gp::Int32, 64u>) == 32u, "gp::AlignedQueue<Int32, 64> must be 32 bytes.");
static_assert(sizeof(gp::PolymorphicQueue<gp::Int32>) == 40u, "gp::PolymorphicQueue<Int32> must be 40 bytes.");
static_assert(gp::concepts::IsQueue<gp::Queue<gp::Int32>>, "IsQueue must match gp::Queue.");
static_assert(gp::concepts::IsQueue<gp::InlineQueue<gp::Int32, 4u>>, "IsQueue must match gp::InlineQueue.");
static_assert(gp::concepts::IsQueue<gp::FixedQueue<gp::Int32, 4u>>, "IsQueue must match gp::FixedQueue.");
static_assert(!gp::concepts::IsQueue<gp::Int32>, "IsQueue must reject non-queue types.");
static_assert(gp::concepts::IsRelocatable<gp::Queue<gp::Int32>>, "Default gp::Queue must be relocatable.");
static_assert(!gp::concepts::IsRelocatable<gp::InlineQueue<gp::Int32, 4u>>, "InlineQueue must not be relocatable.");
static_assert(!gp::concepts::IsRelocatable<gp::FixedQueue<gp::Int32, 4u>>, "FixedQueue must not be relocatable.");
static_assert(gp::Queue<gp::Int32>::kInlineElementCapacity == 0u, "Heap Queue inline capacity must be 0.");
static_assert(gp::FixedQueue<gp::Int32, 1u>::kInlineElementCapacity == 1u, "FixedQueue<1> inline capacity must be 1.");
static_assert(gp::FixedQueue<gp::Int32, 2u>::kInlineElementCapacity == 2u, "FixedQueue<2> inline capacity must be 2.");
static_assert(gp::FixedQueue<gp::Int32, 5u>::kInlineElementCapacity == 8u, "FixedQueue<5> must round up to 8.");
static_assert(gp::InlineQueue<gp::Int32, 5u>::kInlineElementCapacity == 8u, "InlineQueue<5> must round up to 8.");

[[nodiscard]] consteval bool testConstexprQueueOperations() noexcept
{
    gp::Queue<gp::Int32> queue;
    if (!queue.isEmpty() || queue.capacity() != 0u)
    {
        return false;
    }

    queue.enqueue(10);
    queue.push(20);
    (void)queue.emplace(30);
    queue.enqueueDefaulted() = 40;
    queue.enqueueUninitialized() = 50;
    if (queue.size() != 5u || queue.front() != 10 || queue.back() != 50)
    {
        return false;
    }

    if (queue.dequeueValue() != 10)
    {
        return false;
    }
    gp::Int32 popped = 0;
    if (!queue.tryDequeue(popped) || popped != 20)
    {
        return false;
    }
    if (queue.discard(1u) != 1u)
    {
        return false;
    }

    // Wrap around and grow inside constexpr
    const gp::Int32 batch[6] = { 60, 70, 80, 90, 100, 110 };
    if (!queue.tryEnqueueRange(batch, 6u))
    {
        return false;
    }
    if (queue.size() != 8u || !queue.contains(90) || queue.contains(999))
    {
        return false;
    }

    queue.linearize();
    if (!queue.isLinear() || queue.asView()[0] != 40 || queue.asView()[7] != 110)
    {
        return false;
    }

    // Self-aliasing enqueueRange and assign in constexpr
    queue.enqueueRange(queue.asView().slice(0u, 2u));
    if (queue.size() != 10u || queue.back() != 50)
    {
        return false;
    }
    queue.assign(queue.asView().slice(2u, 3u));
    if (queue.size() != 3u || queue.front() != 60 || queue.back() != 80)
    {
        return false;
    }

    // Two-phase write span & dequeueRange in constexpr
    gp::VectorView<gp::Int32> w1;
    gp::VectorView<gp::Int32> w2;
    if (!queue.tryPrepareWrite(2u, w1, w2))
    {
        return false;
    }
    if (w1.size() >= 2u)
    {
        w1[0] = 85;
        w1[1] = 88;
    }
    else
    {
        w1[0] = 85;
        w2[0] = 88;
    }
    queue.commitWrite(2u);

    gp::Int32 sum = 0;
    queue.forEach(
        [&sum](const gp::Int32& v) -> void
    {
        sum += v;
    }
    );
    if (sum != (60 + 70 + 80 + 85 + 88))
    {
        return false;
    }

    gp::Int32 drained[5]{};
    if (queue.dequeueRange(drained, 5u) != 5u || drained[0] != 60 || drained[4] != 88 || !queue.isEmpty())
    {
        return false;
    }

    // FixedQueue respects compile-time capacity cap inside constexpr too
    gp::FixedQueue<gp::Int32, 4u> fixed;
    for (gp::Int32 i = 0; i < 4; ++i)
    {
        if (!fixed.tryEnqueue(i))
        {
            return false;
        }
    }
    if (fixed.tryEnqueue(99))
    {
        return false;
    }

    return true;
}

static_assert(testConstexprQueueOperations(), "Compile-time constexpr gp::Queue evaluation failed.");

}   // namespace

// =====================================================================================================================
// Construction, Assignment & Destruction
// =====================================================================================================================

TEST(QueueTest, DefaultConstructionIsZeroAllocationEmpty)
{
    gp::Queue<gp::Int32> queue;

    EXPECT_TRUE(queue.isEmpty());
    EXPECT_FALSE(queue.isFull());
    EXPECT_TRUE(queue.isLinear());
    EXPECT_EQ(queue.size(), 0u);
    EXPECT_EQ(queue.sizeInBytes(), 0u);
    EXPECT_EQ(queue.capacity(), 0u);
    EXPECT_EQ(queue.freeSpace(), 0u);
    EXPECT_GT(queue.maxSize(), 0u);
    EXPECT_EQ(queue.tryFront(), nullptr);
    EXPECT_EQ(queue.tryBack(), nullptr);
    EXPECT_EQ(queue.peek(), nullptr);

    const gp::Queue<gp::Int32>& constQueue = queue;
    EXPECT_EQ(constQueue.tryFront(), nullptr);
    EXPECT_EQ(constQueue.tryBack(), nullptr);
    EXPECT_EQ(constQueue.peek(), nullptr);
    EXPECT_TRUE(constQueue.asView().isEmpty());

    gp::Int32 peeked = 99;
    EXPECT_FALSE(constQueue.tryPeek(peeked));
    EXPECT_EQ(peeked, 99);
}

TEST(QueueTest, ConstructorsAndAssignOverloads)
{
    const gp::Queue<gp::Int32> fillQueue(5u, 42);
    EXPECT_EQ(fillQueue.size(), 5u);
    EXPECT_EQ(fillQueue.capacity(), 8u);
    EXPECT_EQ(fillQueue.front(), 42);
    EXPECT_EQ(fillQueue.back(), 42);

    const gp::Queue<gp::Int32> emptyFill(0u, 7);
    EXPECT_TRUE(emptyFill.isEmpty());
    EXPECT_EQ(emptyFill.capacity(), 0u);

    const gp::Int32 raw[4] = { 10, 20, 30, 40 };
    const gp::ConstVectorView<gp::Int32> rawView(raw, 4u);
    gp::Queue<gp::Int32> viewQueue(rawView);
    EXPECT_EQ(viewQueue.size(), 4u);
    EXPECT_EQ(viewQueue.front(), 10);
    EXPECT_EQ(viewQueue.back(), 40);

    const gp::Queue<gp::Int32> iterQueue(SimpleInputIterator{ raw }, SimpleInputIterator{ raw + 4 });
    EXPECT_EQ(iterQueue, viewQueue);

    const gp::Queue<gp::Int32> contiguousIterQueue(raw, raw + 4);
    EXPECT_EQ(contiguousIterQueue, viewQueue);

    const gp::Queue<gp::Int32> initQueue{ 1, 2, 3, 4, 5 };
    EXPECT_EQ(initQueue.size(), 5u);
    EXPECT_EQ(initQueue.front(), 1);
    EXPECT_EQ(initQueue.back(), 5);

    viewQueue = { 9, 8, 7 };
    EXPECT_EQ(viewQueue.size(), 3u);
    EXPECT_EQ(viewQueue.front(), 9);
    EXPECT_EQ(viewQueue.back(), 7);

    viewQueue.assign(3u, 55);
    EXPECT_EQ(viewQueue.size(), 3u);
    EXPECT_EQ(viewQueue.front(), 55);
    EXPECT_EQ(viewQueue.back(), 55);

    viewQueue.assign(rawView);
    EXPECT_EQ(viewQueue.size(), 4u);
    EXPECT_EQ(viewQueue.front(), 10);
    EXPECT_EQ(viewQueue.back(), 40);

    viewQueue.assign(SimpleInputIterator{ raw + 1 }, SimpleInputIterator{ raw + 3 });
    EXPECT_EQ(viewQueue.size(), 2u);
    EXPECT_EQ(viewQueue.front(), 20);
    EXPECT_EQ(viewQueue.back(), 30);

    viewQueue.assign(0u, 1);
    EXPECT_TRUE(viewQueue.isEmpty());

    viewQueue.assign(nullptr, 0u);
    EXPECT_TRUE(viewQueue.isEmpty());
}

TEST(QueueTest, AllocatorInjectedConstructors)
{
    gp::memory::DefaultAllocator alloc;
    const gp::Int32 values[3] = { 3, 6, 9 };

    const gp::Queue<gp::Int32> qEmptyCopy(alloc);
    EXPECT_TRUE(qEmptyCopy.isEmpty());

    const gp::Queue<gp::Int32> qEmptyMove(gp::memory::DefaultAllocator{});
    EXPECT_TRUE(qEmptyMove.isEmpty());

    const gp::Queue<gp::Int32> qFill(3u, 11, alloc);
    EXPECT_EQ(qFill.size(), 3u);
    EXPECT_EQ(qFill.front(), 11);

    const gp::Queue<gp::Int32> qView(gp::ConstVectorView<gp::Int32>(values, 3u), alloc);
    EXPECT_EQ(qView.size(), 3u);
    EXPECT_EQ(qView.back(), 9);

    const gp::Queue<gp::Int32> qIter(SimpleInputIterator{ values }, SimpleInputIterator{ values + 3 }, alloc);
    EXPECT_EQ(qIter, qView);

    const gp::Queue<gp::Int32> qInit({ 3, 6, 9 }, alloc);
    EXPECT_EQ(qInit, qView);
}

// =====================================================================================================================
// Core FIFO Enqueue, Dequeue, Peek & Wrap-Around
// =====================================================================================================================

TEST(QueueTest, FifoOrderingAndWrapAroundCycling)
{
    gp::Queue<gp::Int32> queue;
    queue.reserve(4u);
    EXPECT_EQ(queue.capacity(), 4u);

    // Cycle 50 elements through a 4-slot ring without ever triggering growth.
    for (gp::Int32 step = 0; step < 50; ++step)
    {
        queue.enqueue(step * 2);
        queue.push(step * 2 + 1);
        EXPECT_EQ(queue.size(), 2u);
        EXPECT_EQ(queue.front(), step * 2);
        EXPECT_EQ(queue.back(), step * 2 + 1);

        gp::Int32 peekVal = -1;
        ASSERT_TRUE(queue.tryPeek(peekVal));
        EXPECT_EQ(peekVal, step * 2);

        gp::Int32 first = -1;
        ASSERT_TRUE(queue.tryDequeue(first));
        EXPECT_EQ(first, step * 2);

        gp::Int32 second = -1;
        ASSERT_TRUE(queue.tryPop(second));
        EXPECT_EQ(second, step * 2 + 1);
        EXPECT_TRUE(queue.isEmpty());
    }
    EXPECT_EQ(queue.capacity(), 4u);
}

TEST(QueueTest, EndpointAccessorsAndMutation)
{
    gp::Queue<gp::Int32> queue{ 10, 20, 30 };

    ASSERT_NE(queue.tryFront(), nullptr);
    ASSERT_NE(queue.tryBack(), nullptr);
    ASSERT_NE(queue.peek(), nullptr);
    EXPECT_EQ(*queue.tryFront(), 10);
    EXPECT_EQ(*queue.peek(), 10);
    EXPECT_EQ(*queue.tryBack(), 30);

    queue.front() = 100;
    queue.back() = 300;
    EXPECT_EQ(queue.front(), 100);
    EXPECT_EQ(queue.back(), 300);

    const gp::Queue<gp::Int32>& cqueue = queue;
    EXPECT_EQ(cqueue.front(), 100);
    EXPECT_EQ(cqueue.back(), 300);
    ASSERT_NE(cqueue.tryFront(), nullptr);
    ASSERT_NE(cqueue.tryBack(), nullptr);
    ASSERT_NE(cqueue.peek(), nullptr);
    EXPECT_EQ(*cqueue.tryFront(), 100);
    EXPECT_EQ(*cqueue.peek(), 100);
    EXPECT_EQ(*cqueue.tryBack(), 300);

    EXPECT_EQ(queue.dequeueValue(), 100);
    queue.dequeue();
    queue.pop();
    EXPECT_TRUE(queue.isEmpty());

    gp::Int32 dummy = 77;
    EXPECT_FALSE(queue.tryDequeue(dummy));
    EXPECT_FALSE(queue.tryPop(dummy));
    EXPECT_EQ(dummy, 77);
}

TEST(QueueTest, GrowthFromWrappedStatePreservesExactFifoOrder)
{
    gp::Queue<gp::Int32> queue;
    queue.reserve(4u);

    queue.enqueue(1);
    queue.enqueue(2);
    queue.enqueue(3);
    queue.dequeue();
    queue.dequeue();
    // head == 2, size == 1 (value 3)
    queue.enqueue(4);
    queue.enqueue(5);
    queue.enqueue(6);
    // Wrapped and full: [5, 6, 3, 4], head == 2, size == 4, cap == 4
    EXPECT_FALSE(queue.isLinear());
    EXPECT_TRUE(queue.isFull());

    queue.enqueue(7);
    EXPECT_TRUE(queue.isLinear());
    EXPECT_EQ(queue.capacity(), 8u);
    EXPECT_EQ(queue.size(), 5u);

    for (gp::Int32 expected = 3; expected <= 7; ++expected)
    {
        EXPECT_EQ(queue.dequeueValue(), expected);
    }
    EXPECT_TRUE(queue.isEmpty());
}

// =====================================================================================================================
// Batch Ring Operations (enqueueRange, tryEnqueueRange, dequeueRange, discard)
// =====================================================================================================================

TEST(QueueTest, EnqueueRangeDequeueRangeAndDiscardTrivialWrapped)
{
    gp::Queue<gp::Int32> queue;
    queue.reserve(8u);

    const gp::Int32 batchA[5] = { 1, 2, 3, 4, 5 };
    queue.enqueueRange(batchA, 5u);
    EXPECT_EQ(queue.discard(3u), 3u);   // head == 3, size == 2 ({4, 5})
    EXPECT_EQ(queue.front(), 4);

    // Enqueue 6 more items -> splits across wrap boundary (slots 5,6,7 and 0,1,2)
    const gp::Int32 batchB[6] = { 6, 7, 8, 9, 10, 11 };
    ASSERT_TRUE(queue.tryEnqueueRange(gp::ConstVectorView<gp::Int32>(batchB, 6u)));
    EXPECT_EQ(queue.size(), 8u);
    EXPECT_EQ(queue.capacity(), 8u);
    EXPECT_FALSE(queue.isLinear());

    // Partial dequeueRange across the wrap boundary
    gp::Int32 outSix[6]{};
    const gp::USize drained = queue.dequeueRange(gp::VectorView<gp::Int32>(outSix, 6u));
    EXPECT_EQ(drained, 6u);
    for (gp::USize i = 0u; i < 6u; ++i)
    {
        EXPECT_EQ(outSix[i], static_cast<gp::Int32>(4u + i));
    }
    EXPECT_EQ(queue.size(), 2u);
    EXPECT_EQ(queue.front(), 10);
    EXPECT_EQ(queue.back(), 11);

    // Requesting more than size() drains only what remains
    gp::Int32 outTail[4] = { -1, -1, -1, -1 };
    EXPECT_EQ(queue.dequeueRange(outTail, 4u), 2u);
    EXPECT_EQ(outTail[0], 10);
    EXPECT_EQ(outTail[1], 11);
    EXPECT_EQ(outTail[2], -1);
    EXPECT_TRUE(queue.isEmpty());

    // Empty edge cases
    EXPECT_EQ(queue.dequeueRange(outTail, 4u), 0u);
    EXPECT_EQ(queue.dequeueRange(nullptr, 0u), 0u);
    EXPECT_EQ(queue.discard(5u), 0u);
    EXPECT_TRUE(queue.tryEnqueueRange(nullptr, 0u));
}

TEST(QueueTest, EnqueueRangeDequeueRangeAndDiscardNonTrivialLifecycle)
{
    QueueTracker::reset();
    {
        gp::Queue<QueueTracker> queue;
        queue.reserve(4u);

        queue.emplace(1, 10);
        queue.emplace(2, 20);
        queue.emplace(3, 30);
        queue.dequeue();
        queue.dequeue();   // head == 2, size == 1 ({3})

        QueueTracker batch[4] = { QueueTracker(4, 40), QueueTracker(5, 50), QueueTracker(6, 60), QueueTracker(7, 70) };
        queue.enqueueRange(gp::ConstVectorView<QueueTracker>(batch, 4u));   // grows 4 -> 8
        EXPECT_EQ(queue.size(), 5u);
        EXPECT_EQ(queue.front().id, 3);
        EXPECT_EQ(queue.back().id, 7);

        // Wrap again before draining
        EXPECT_EQ(queue.discard(2u), 2u);   // drops 3, 4; head == 2, size == 3 ({5, 6, 7})
        QueueTracker batch2[4] = {
            QueueTracker(8, 80), QueueTracker(9, 90), QueueTracker(10, 100), QueueTracker(11, 110)
        };
        queue.enqueueRange(batch2, 4u);   // wraps around 8-slot buffer (size == 7, head == 2)
        EXPECT_FALSE(queue.isLinear());

        QueueTracker out[4];
        EXPECT_EQ(queue.dequeueRange(out, 4u), 4u);
        EXPECT_EQ(out[0].id, 5);
        EXPECT_EQ(out[1].id, 6);
        EXPECT_EQ(out[2].id, 7);
        EXPECT_EQ(out[3].id, 8);

        // Discard remaining wrapped tail (asking for more than size)
        EXPECT_EQ(queue.discard(100u), 3u);
        EXPECT_TRUE(queue.isEmpty());
    }
    EXPECT_EQ(QueueTracker::totalCreated(), QueueTracker::s_destructCount);
}

// =====================================================================================================================
// Self-Aliasing Safety
// =====================================================================================================================

TEST(QueueTest, SelfAliasingMutationsAcrossGrowthAndAssign)
{
    QueueTracker::reset();
    {
        gp::Queue<QueueTracker> queue;
        queue.reserve(4u);
        queue.emplace(10, 1);
        queue.emplace(20, 2);
        queue.emplace(30, 3);
        queue.emplace(40, 4);
        EXPECT_TRUE(queue.isFull());

        // Self-aliasing enqueue triggers reallocation 4 -> 8
        queue.enqueue(queue.front());
        EXPECT_EQ(queue.size(), 5u);
        EXPECT_EQ(queue.back().id, 10);

        // Self-aliasing emplace triggers reallocation 8 -> 16
        queue.enqueue(queue.back());
        queue.enqueue(queue.front());
        queue.enqueue(queue.back());
        EXPECT_TRUE(queue.isFull());
        QueueTracker& ref = queue.emplace(queue.front());
        EXPECT_EQ(ref.id, 10);
        EXPECT_EQ(queue.size(), 9u);

        // Self-aliasing enqueueRange(asView()) without and with growth
        queue.linearize();
        const gp::USize beforeSize = queue.size();
        queue.enqueueRange(queue.asView());   // 9 + 9 = 18 -> grows 16 -> 32
        EXPECT_EQ(queue.size(), beforeSize * 2u);
        EXPECT_EQ(queue.front().id, 10);
        EXPECT_EQ(queue.back().id, 10);

        // Self-aliasing assign(count, front())
        queue.assign(4u, queue.front());
        EXPECT_EQ(queue.size(), 4u);
        EXPECT_EQ(queue.front().id, 10);
        EXPECT_EQ(queue.back().id, 10);

        // Self-aliasing assign from a sub-span of a wrapped queue
        queue.reset();
        queue.reserve(8u);
        for (gp::Int32 i = 1; i <= 6; ++i)
        {
            queue.emplace(i, i);
        }
        queue.discard(4u);   // head == 4, size == 2 ({5, 6})
        queue.emplace(7, 7);
        queue.emplace(8, 8);
        queue.emplace(9, 9);
        queue.emplace(10, 10);
        // Wrapped: head == 4, size == 6 ({5,6,7,8} in first span, {9,10} in second span)
        gp::ConstVectorView<QueueTracker> firstSpan;
        gp::ConstVectorView<QueueTracker> secondSpan;
        const gp::Queue<QueueTracker>& cqueue = queue;
        cqueue.getSpans(firstSpan, secondSpan);
        ASSERT_EQ(firstSpan.size(), 4u);
        ASSERT_EQ(secondSpan.size(), 2u);

        // Self-aliasing enqueueRange from the wrapped secondSpan across growth (6 + 2 = 8, then + 2 -> 10 grows 8->16)
        queue.enqueueRange(secondSpan);   // {5,6,7,8,9,10,9,10}, full cap == 8
        EXPECT_EQ(queue.size(), 8u);
        cqueue.getSpans(firstSpan, secondSpan);
        queue.enqueueRange(secondSpan);   // grows 8 -> 16 while reading from wrapped secondSpan!
        EXPECT_EQ(queue.size(), 12u);
        EXPECT_EQ(queue.back().id, 10);

        // Reset to wrapped 8-slot state and verify self-aliasing assign from a sub-span
        queue.reset();
        queue.reserve(8u);
        for (gp::Int32 i = 1; i <= 6; ++i)
        {
            queue.emplace(i, i);
        }
        queue.discard(4u);
        queue.emplace(7, 7);
        queue.emplace(8, 8);
        queue.emplace(9, 9);
        queue.emplace(10, 10);
        cqueue.getSpans(firstSpan, secondSpan);
        ASSERT_EQ(firstSpan.size(), 4u);
        ASSERT_EQ(secondSpan.size(), 2u);

        queue.assign(firstSpan.slice(1u, 2u));   // keeps {6, 7} in place!
        EXPECT_EQ(queue.size(), 2u);
        EXPECT_EQ(queue.front().id, 6);
        EXPECT_EQ(queue.back().id, 7);
    }
    EXPECT_EQ(QueueTracker::totalCreated(), QueueTracker::s_destructCount);
}

// =====================================================================================================================
// Ring Spans, Linearization & ShrinkToFit (All Branch Cases)
// =====================================================================================================================

TEST(QueueTest, SpansAndLinearizeAllRelocatableBranches)
{
    // 1. Linear with head > 0
    {
        gp::Queue<gp::Int32> q;
        q.reserve(8u);
        q.enqueueRange(gp::ConstVectorView<gp::Int32>(gp::Array<gp::Int32, 5>{ 1, 2, 3, 4, 5 }));
        q.discard(2u);   // head == 2, size == 3 ({3, 4, 5})
        EXPECT_TRUE(q.isLinear());
        q.linearize();
        EXPECT_TRUE(q.isLinear());
        const gp::ConstVectorView<gp::Int32> view = q.asView();
        ASSERT_EQ(view.size(), 3u);
        EXPECT_EQ(view[0], 3);
        EXPECT_EQ(view[1], 4);
        EXPECT_EQ(view[2], 5);
    }

    // 2. Wrapped with gap == 0 (full ring, small <= 64B type)
    {
        gp::Queue<gp::Int32> q;
        q.reserve(8u);
        for (gp::Int32 i = 0; i < 8; ++i)
        {
            q.enqueue(i);
        }
        q.discard(5u);
        for (gp::Int32 i = 8; i < 13; ++i)
        {
            q.enqueue(i);
        }
        EXPECT_FALSE(q.isLinear());
        EXPECT_TRUE(q.isFull());

        gp::VectorView<gp::Int32> s1;
        gp::VectorView<gp::Int32> s2;
        q.getSpans(s1, s2);
        EXPECT_EQ(s1.size(), 3u);
        EXPECT_EQ(s2.size(), 5u);
        s1[0] = 500;

        q.linearize();
        EXPECT_TRUE(q.isLinear());
        EXPECT_EQ(q.front(), 500);
        const gp::ConstVectorView<gp::Int32> view = q.asView();
        ASSERT_EQ(view.size(), 8u);
        EXPECT_EQ(view[0], 500);
        for (gp::USize i = 1u; i < 8u; ++i)
        {
            EXPECT_EQ(view[i], static_cast<gp::Int32>(5u + i));
        }
    }

    // 3. Wrapped with gap == 0 for LargeRelocatablePod (96B > 64B stack scratch chunk)
    {
        gp::Queue<LargeRelocatablePod> q;
        q.reserve(4u);
        for (gp::UInt64 i = 0u; i < 4u; ++i)
        {
            q.enqueue(LargeRelocatablePod::make(i));
        }
        q.discard(3u);
        for (gp::UInt64 i = 4u; i < 7u; ++i)
        {
            q.enqueue(LargeRelocatablePod::make(i));
        }
        EXPECT_FALSE(q.isLinear());
        q.linearize();
        EXPECT_TRUE(q.isLinear());
        const gp::ConstVectorView<LargeRelocatablePod> view = q.asView();
        ASSERT_EQ(view.size(), 4u);
        for (gp::USize i = 0u; i < 4u; ++i)
        {
            EXPECT_EQ(view[i], LargeRelocatablePod::make(3u + i));
        }
    }

    // 4. Wrapped with size <= gap (large gap path: cap=8, head=6, size=3 -> gap=5 >= 3)
    {
        gp::Queue<gp::Int32> q;
        q.reserve(8u);
        for (gp::Int32 i = 0; i < 7; ++i)
        {
            q.enqueue(i);
        }
        q.discard(6u);   // head == 6, size == 1 ({6})
        q.enqueue(7);
        q.enqueue(8);    // head == 6, size == 3 ({6, 7, 8}), wrapped
        EXPECT_FALSE(q.isLinear());
        q.linearize();
        EXPECT_TRUE(q.isLinear());
        const gp::ConstVectorView<gp::Int32> view = q.asView();
        ASSERT_EQ(view.size(), 3u);
        EXPECT_EQ(view[0], 6);
        EXPECT_EQ(view[1], 7);
        EXPECT_EQ(view[2], 8);
    }

    // 5. Wrapped with 0 < gap < size (small gap path: cap=8, head=5, size=6 -> gap=2 < 6)
    {
        gp::Queue<gp::Int32> q;
        q.reserve(8u);
        for (gp::Int32 i = 0; i < 6; ++i)
        {
            q.enqueue(i);
        }
        q.discard(5u);   // head == 5, size == 1 ({5})
        for (gp::Int32 i = 6; i < 11; ++i)
        {
            q.enqueue(i);
        }
        EXPECT_FALSE(q.isLinear());
        q.linearize();
        EXPECT_TRUE(q.isLinear());
        const gp::ConstVectorView<gp::Int32> view = q.asView();
        ASSERT_EQ(view.size(), 6u);
        for (gp::USize i = 0u; i < 6u; ++i)
        {
            EXPECT_EQ(view[i], static_cast<gp::Int32>(5u + i));
        }
    }
}

TEST(QueueTest, LinearizeAndShrinkNonRelocatableType)
{
    QueueTracker::reset();
    {
        gp::Queue<QueueTracker> q;
        q.reserve(16u);
        for (gp::Int32 i = 0; i < 14; ++i)
        {
            q.emplace(i, i * 10);
        }
        q.discard(12u);   // head == 12, size == 2 ({12, 13})
        q.emplace(14, 140);
        q.emplace(15, 150);
        q.emplace(16, 160);   // wrapped in cap 16 (head=12, size=5)
        EXPECT_FALSE(q.isLinear());

        q.linearize();
        EXPECT_TRUE(q.isLinear());
        EXPECT_EQ(q.front().id, 12);
        EXPECT_EQ(q.back().id, 16);

        q.shrinkToFit();
        EXPECT_EQ(q.capacity(), 8u);
        EXPECT_EQ(q.size(), 5u);
        for (gp::Int32 expected = 12; expected <= 16; ++expected)
        {
            EXPECT_EQ(q.dequeueValue().id, expected);
        }
        q.shrinkToFit();
        EXPECT_EQ(q.capacity(), 0u);
    }
    EXPECT_EQ(QueueTracker::totalCreated(), QueueTracker::s_destructCount);
}

TEST(QueueTest, ShrinkToFitWrappedRelocatableAndResetClear)
{
    gp::Queue<gp::Int32> q;
    q.reserve(16u);
    for (gp::Int32 i = 0; i < 15; ++i)
    {
        q.enqueue(i);
    }
    q.discard(14u);   // head == 14, size == 1 ({14})
    q.enqueue(15);
    q.enqueue(16);    // wrapped in cap 16 (size == 3 <= cap/2)
    EXPECT_FALSE(q.isLinear());

    q.shrinkToFit();
    EXPECT_EQ(q.capacity(), 4u);
    EXPECT_TRUE(q.isLinear());
    EXPECT_EQ(q.dequeueValue(), 14);
    EXPECT_EQ(q.dequeueValue(), 15);
    EXPECT_EQ(q.dequeueValue(), 16);

    q.enqueue(99);
    q.clear();
    EXPECT_TRUE(q.isEmpty());
    EXPECT_EQ(q.capacity(), 4u);

    q.reset();
    EXPECT_TRUE(q.isEmpty());
    EXPECT_EQ(q.capacity(), 0u);
}

// =====================================================================================================================
// FixedQueue, InlineQueue, ScratchQueue, AlignedQueue, PolymorphicQueue
// =====================================================================================================================

TEST(QueueTest, FixedQueueZeroHeapAndNonAssertingOverflow)
{
    gp::FixedQueue<gp::Int32, 5u> queue;
    EXPECT_EQ(queue.capacity(), 0u);
    EXPECT_EQ((gp::FixedQueue<gp::Int32, 5u>::kInlineElementCapacity), 8u);

    for (gp::Int32 i = 0; i < 8; ++i)
    {
        EXPECT_TRUE(queue.tryEnqueue(i));
    }
    EXPECT_EQ(queue.size(), 8u);
    EXPECT_EQ(queue.capacity(), 8u);
    EXPECT_TRUE(queue.isFull());
    EXPECT_EQ(queue.freeSpace(), 0u);

    // Overflow attempts fail cleanly without asserting or corrupting state.
    EXPECT_FALSE(queue.tryEnqueue(999));
    const gp::Int32 lval = 888;
    EXPECT_FALSE(queue.tryEnqueue(lval));
    EXPECT_EQ(queue.tryEmplace(777), nullptr);
    EXPECT_FALSE(queue.tryReserve(9u));

    // Free 2 slots, then test all-or-nothing tryEnqueueRange
    EXPECT_EQ(queue.discard(2u), 2u);
    EXPECT_EQ(queue.freeSpace(), 2u);
    const gp::Int32 threeItems[3] = { 100, 101, 102 };
    EXPECT_FALSE(queue.tryEnqueueRange(threeItems, 3u));
    EXPECT_EQ(queue.size(), 6u);

    EXPECT_TRUE(queue.tryEnqueueRange(threeItems, 2u));
    EXPECT_EQ(queue.size(), 8u);
    EXPECT_EQ(queue.back(), 101);

    // Copy & move of non-copyable FixedBufferAllocator queues
    const gp::FixedQueue<gp::Int32, 5u> copyQueue(queue);
    EXPECT_EQ(copyQueue, queue);

    gp::FixedQueue<gp::Int32, 5u> movedQueue(std::move(queue));
    EXPECT_TRUE(queue.isEmpty());
    EXPECT_EQ(movedQueue, copyQueue);
}

TEST(QueueTest, FixedQueueSmallPowerOfTwoAndImmovableType)
{
    ImmovableQueueItem::s_liveCount = 0;
    {
        gp::FixedQueue<ImmovableQueueItem, 2u> queue;
        ASSERT_NE(queue.tryEmplace(10), nullptr);
        ASSERT_NE(queue.tryEmplace(20), nullptr);
        EXPECT_EQ(queue.capacity(), 2u);
        EXPECT_EQ(queue.tryEmplace(30), nullptr);
        EXPECT_EQ(queue.front().value, 10);
        EXPECT_EQ(queue.back().value, 20);
        queue.dequeue();
        ASSERT_NE(queue.tryEmplace(30), nullptr);
        EXPECT_EQ(queue.front().value, 20);
        EXPECT_EQ(queue.back().value, 30);
    }
    EXPECT_EQ(ImmovableQueueItem::s_liveCount, 0);
}

TEST(QueueTest, InlineQueueStaysInlineThenSpillsToHeap)
{
    gp::InlineQueue<gp::Int32, 4u> queue;
    for (gp::Int32 i = 0; i < 4; ++i)
    {
        queue.enqueue(i);
    }
    EXPECT_EQ(queue.capacity(), 4u);
    EXPECT_TRUE(queue.getAllocator().isInlinePointer(queue.asView().data()));

    // Spilling past 4 elements allocates from fallback heap cleanly.
    queue.enqueue(4);
    EXPECT_EQ(queue.capacity(), 8u);
    EXPECT_FALSE(queue.getAllocator().isInlinePointer(queue.asView().data()));

    for (gp::Int32 i = 0; i < 5; ++i)
    {
        EXPECT_EQ(queue.dequeueValue(), i);
    }
}

TEST(QueueTest, ScratchQueueAlignedQueueAndPolymorphicQueue)
{
    // ScratchQueue on thread-local linear arena
    {
        gp::memory::ScopedScratchMark mark;
        gp::ScratchQueue<gp::Int32> scratch;
        for (gp::Int32 i = 0; i < 32; ++i)
        {
            scratch.enqueue(i);
        }
        EXPECT_EQ(scratch.size(), 32u);
        EXPECT_EQ(scratch.front(), 0);
        EXPECT_EQ(scratch.back(), 31);
    }

    // AlignedQueue with 64-byte cache-line alignment
    {
        gp::AlignedQueue<gp::Int32, 64u> aligned;
        aligned.enqueue(1);
        aligned.enqueue(2);
        const gp::UIntPtr addr = reinterpret_cast<gp::UIntPtr>(aligned.asView().data());
        EXPECT_EQ(addr % 64u, 0u);
    }

    // PolymorphicQueue across two distinct arenas (tests unequal allocator move & swap)
    {
        PolymorphicLinearAdapter arenaA(4096u);
        PolymorphicLinearAdapter arenaB(4096u);
        gp::PolymorphicQueue<QueueTracker> qa{ gp::memory::PolymorphicAllocator(&arenaA) };
        gp::PolymorphicQueue<QueueTracker> qb{ gp::memory::PolymorphicAllocator(&arenaB) };

        QueueTracker::reset();
        qa.emplace(1, 1);
        qa.emplace(2, 2);
        qb.emplace(10, 10);
        qb.emplace(20, 20);
        qb.emplace(30, 30);

        gp::swap(qa, qb);
        EXPECT_EQ(qa.size(), 3u);
        EXPECT_EQ(qa.front().id, 10);
        EXPECT_EQ(qb.size(), 2u);
        EXPECT_EQ(qb.front().id, 1);

        // Move assignment across unequal arenas
        qa = std::move(qb);
        EXPECT_EQ(qa.size(), 2u);
        EXPECT_EQ(qa.front().id, 1);
        EXPECT_TRUE(qb.isEmpty());

        qa.reset();
        qb.reset();
        EXPECT_EQ(QueueTracker::totalCreated(), QueueTracker::s_destructCount);
    }
}

// =====================================================================================================================
// Move-Only, Copy/Move Semantics, Cross-Allocator, Contains, Hashing & Comparisons
// =====================================================================================================================

TEST(QueueTest, MoveOnlyUniquePtrSupport)
{
    gp::Queue<gp::UniquePtr<gp::Int32>> queue;
    queue.emplace(gp::makeUnique<gp::Int32>(11));
    queue.enqueue(gp::makeUnique<gp::Int32>(22));
    queue.push(gp::makeUnique<gp::Int32>(33));

    gp::UniquePtr<gp::Int32> first = queue.dequeueValue();
    ASSERT_NE(first.get(), nullptr);
    EXPECT_EQ(*first, 11);

    gp::UniquePtr<gp::Int32> second;
    ASSERT_TRUE(queue.tryDequeue(second));
    ASSERT_NE(second.get(), nullptr);
    EXPECT_EQ(*second, 22);

    gp::Queue<gp::UniquePtr<gp::Int32>> moved(std::move(queue));
    EXPECT_TRUE(queue.isEmpty());
    ASSERT_EQ(moved.size(), 1u);
    EXPECT_EQ(*moved.front(), 33);

    // Batch move-enqueue and batch move-dequeue with move-only UniquePtr elements across a wrap boundary
    gp::UniquePtr<gp::Int32> batch[3] = { gp::makeUnique<gp::Int32>(44),
                                          gp::makeUnique<gp::Int32>(55),
                                          gp::makeUnique<gp::Int32>(66) };
    moved.enqueueRangeMove(gp::VectorView<gp::UniquePtr<gp::Int32>>(batch, 3u));
    EXPECT_EQ(moved.size(), 4u);
    EXPECT_EQ(batch[0].get(), nullptr);
    EXPECT_EQ(batch[2].get(), nullptr);

    gp::UniquePtr<gp::Int32> drained[4];
    EXPECT_EQ(moved.dequeueRange(drained, 4u), 4u);
    EXPECT_TRUE(moved.isEmpty());
    EXPECT_EQ(*drained[0], 33);
    EXPECT_EQ(*drained[1], 44);
    EXPECT_EQ(*drained[2], 55);
    EXPECT_EQ(*drained[3], 66);
}

TEST(QueueTest, EnqueueRangeMoveZeroCopiesAndFixedOverflow)
{
    QueueTracker::reset();
    {
        gp::FixedQueue<QueueTracker, 4u> queue;
        QueueTracker items[3] = { QueueTracker(1, 1), QueueTracker(2, 2), QueueTracker(3, 3) };
        const gp::Int32 copiesBefore = QueueTracker::s_copyCount;

        ASSERT_TRUE(queue.tryEnqueueRangeMove(items, 3u));
        EXPECT_EQ(QueueTracker::s_copyCount, copiesBefore);
        EXPECT_EQ(queue.size(), 3u);
        EXPECT_EQ(items[0].id, -1);

        // Overflowing FixedQueue rejects all-or-nothing without moving from source
        QueueTracker extra[2] = { QueueTracker(4, 4), QueueTracker(5, 5) };
        EXPECT_FALSE(queue.tryEnqueueRangeMove(extra, 2u));
        EXPECT_EQ(extra[0].id, 4);
        EXPECT_EQ(extra[1].id, 5);
        EXPECT_EQ(queue.size(), 3u);

        EXPECT_TRUE(queue.tryEnqueueRangeMove(nullptr, 0u));
    }
    EXPECT_EQ(QueueTracker::totalCreated(), QueueTracker::s_destructCount);
}

TEST(QueueTest, ForEachVisitsLinearAndWrappedQueuesInFifoOrder)
{
    gp::Queue<gp::Int32> queue;
    queue.reserve(4u);

    // Empty forEach
    gp::Int32 emptyCount = 0;
    queue.forEach(
        [&emptyCount](gp::Int32&) -> void
    {
        ++emptyCount;
    }
    );
    EXPECT_EQ(emptyCount, 0);

    // Wrapped queue: {10, 20, 30, 40} with head == 2
    queue.enqueue(1);
    queue.enqueue(2);
    queue.discard(2u);
    queue.enqueue(10);
    queue.enqueue(20);
    queue.enqueue(30);
    queue.enqueue(40);
    EXPECT_EQ(queue.discard(2u), 2u);
    queue.enqueue(50);
    queue.enqueue(60);
    EXPECT_FALSE(queue.isLinear());

    // Mutable forEach doubles each item in FIFO order
    queue.forEach(
        [](gp::Int32& item) -> void
    {
        item *= 2;
    }
    );

    // Const forEach verifies exact FIFO order
    gp::Int32 observed[4]{};
    gp::USize idx = 0u;
    const gp::Queue<gp::Int32>& cqueue = queue;
    cqueue.forEach(
        [&observed, &idx](const gp::Int32& item) -> void
    {
        observed[idx++] = item;
    }
    );
    ASSERT_EQ(idx, 4u);
    EXPECT_EQ(observed[0], 60);
    EXPECT_EQ(observed[1], 80);
    EXPECT_EQ(observed[2], 100);
    EXPECT_EQ(observed[3], 120);
}

TEST(QueueTest, CopyMoveSwapAndCrossAllocatorEqualityOrdering)
{
    gp::Queue<gp::Int32> qA;
    qA.reserve(4u);
    qA.enqueue(0);
    qA.enqueue(1);
    qA.enqueue(2);
    qA.dequeue();
    qA.enqueue(3);   // Wrapped: {1, 2, 3}

    const gp::Queue<gp::Int32> qCopy(qA);
    EXPECT_EQ(qCopy, qA);

    const gp::InlineQueue<gp::Int32, 4u> qInline(qA);
    EXPECT_EQ(qInline, qA);
    EXPECT_EQ(qInline <=> qA, std::strong_ordering::equal);

    const gp::Queue<gp::Int32> qFromInline(qInline, gp::memory::DefaultAllocator{});
    EXPECT_EQ(qFromInline, qA);

    gp::Queue<gp::Int32> qB{ 1, 2, 4 };
    EXPECT_LT(qA, qB);
    EXPECT_GT(qB, qA);

    gp::Queue<gp::Int32> qShort{ 1, 2 };
    EXPECT_LT(qShort, qA);

    // Self-copy and self-swap are no-ops
    gp::Queue<gp::Int32>& selfRef = qA;
    qA = selfRef;
    qA.swap(selfRef);
    EXPECT_EQ(qA, qCopy);

    // O(1) swap for equal allocators
    gp::swap(qA, qB);
    EXPECT_EQ(qA.back(), 4);
    EXPECT_EQ(qB.back(), 3);

    // O(1) move construction and move assignment
    gp::Queue<gp::Int32> qMoved(std::move(qA));
    EXPECT_TRUE(qA.isEmpty());
    EXPECT_EQ(qMoved.size(), 3u);

    qA = std::move(qMoved);
    EXPECT_TRUE(qMoved.isEmpty());
    EXPECT_EQ(qA.size(), 3u);
}

TEST(QueueTest, ContainsHashAppendAndReserveOverflow)
{
    gp::Queue<gp::Int32> wrapped;
    wrapped.reserve(4u);
    wrapped.enqueue(99);
    wrapped.enqueue(10);
    wrapped.enqueue(20);
    wrapped.dequeue();
    wrapped.enqueue(30);
    wrapped.enqueue(40);   // Wrapped: {10, 20, 30, 40}
    EXPECT_FALSE(wrapped.isLinear());

    EXPECT_TRUE(wrapped.contains(10));
    EXPECT_TRUE(wrapped.contains(40));
    EXPECT_FALSE(wrapped.contains(99));

    const gp::Queue<gp::Int32> linear{ 10, 20, 30, 40 };
    EXPECT_TRUE(linear.isLinear());
    EXPECT_EQ(gp::hashing::hashOf<gp::hashing::XxHash64>(wrapped), gp::hashing::hashOf<gp::hashing::XxHash64>(linear));

    const gp::Queue<gp::Int32> different{ 10, 20, 40, 30 };
    EXPECT_NE(
        gp::hashing::hashOf<gp::hashing::XxHash64>(wrapped), gp::hashing::hashOf<gp::hashing::XxHash64>(different)
    );

    // Overflow guard on tryReserve
    EXPECT_FALSE(wrapped.tryReserve(wrapped.maxSize() + 1u));
    EXPECT_FALSE(wrapped.tryReserve(std::numeric_limits<gp::USize>::max()));
    EXPECT_EQ(wrapped.size(), 4u);
}

TEST(QueueTest, TryDequeueValueOptionalAndMoveConstructOnlyType)
{
    gp::Queue<MoveConstructOnlyItem> queue;
    EXPECT_FALSE(queue.tryDequeueValue().hasValue());
    EXPECT_FALSE(queue.tryPopValue().hasValue());

    queue.emplace(101);
    queue.emplace(202);
    queue.emplace(303);

    const gp::Optional<MoveConstructOnlyItem> first = queue.tryDequeueValue();
    ASSERT_TRUE(first.hasValue());
    EXPECT_EQ(first.value().value, 101);

    const gp::Optional<MoveConstructOnlyItem> second = queue.tryPopValue();
    ASSERT_TRUE(second.hasValue());
    EXPECT_EQ(second.value().value, 202);

    const gp::Optional<MoveConstructOnlyItem> third = queue.tryDequeueValue();
    ASSERT_TRUE(third.hasValue());
    EXPECT_EQ(third.value().value, 303);

    EXPECT_FALSE(queue.tryDequeueValue().hasValue());
    EXPECT_TRUE(queue.isEmpty());
}

TEST(QueueTest, EnqueueDefaultedAndEnqueueUninitializedSingleAndBulk)
{
    // Trivial types: single and bulk defaulted/uninitialized + FixedQueue rejection
    {
        gp::FixedQueue<gp::Int32, 4u> queue;
        queue.enqueueDefaulted() = 11;
        queue.enqueueUninitialized() = 22;
        ASSERT_TRUE(queue.tryEnqueueUninitialized(2u));
        queue.linearize();
        gp::VectorView<gp::Int32> view = queue.asView();
        ASSERT_EQ(view.size(), 4u);
        view[2] = 33;
        view[3] = 44;

        EXPECT_EQ(queue.tryEnqueueDefaulted(), nullptr);
        EXPECT_EQ(queue.tryEnqueueUninitialized(), nullptr);
        EXPECT_FALSE(queue.tryEnqueueDefaulted(1u));
        EXPECT_FALSE(queue.tryEnqueueUninitialized(1u));
        EXPECT_TRUE(queue.tryEnqueueDefaulted(0u));
        EXPECT_TRUE(queue.tryEnqueueUninitialized(0u));

        EXPECT_EQ(queue.dequeueValue(), 11);
        EXPECT_EQ(queue.dequeueValue(), 22);
        EXPECT_EQ(queue.dequeueValue(), 33);
        EXPECT_EQ(queue.dequeueValue(), 44);
    }

    // Non-trivial type across ring wrap boundary: verifies exact default constructor & destructor counts
    QueueTracker::reset();
    {
        gp::Queue<QueueTracker> queue;
        queue.reserve(4u);
        queue.emplace(1, 1);
        queue.emplace(2, 2);
        queue.emplace(3, 3);
        queue.discard(2u);   // head == 2, size == 1 ({3})

        // Appends 3 default-constructed items wrapping across slots 3, 0, 1
        queue.enqueueDefaulted(3u);
        EXPECT_EQ(queue.size(), 4u);
        EXPECT_FALSE(queue.isLinear());
        EXPECT_EQ(queue.front().id, 3);
        EXPECT_EQ(queue.back().id, 0);
        EXPECT_EQ(QueueTracker::s_constructCount, 6);
    }
    EXPECT_EQ(QueueTracker::totalCreated(), QueueTracker::s_destructCount);
}

TEST(QueueTest, TwoPhaseZeroCopyWriteSpansAndCommitWrite)
{
    gp::Queue<gp::UInt32> queue;
    gp::VectorView<gp::UInt32> w1;
    gp::VectorView<gp::UInt32> w2;

    // Empty unallocated queue exposes empty write spans
    queue.getWriteSpans(w1, w2);
    EXPECT_TRUE(w1.isEmpty());
    EXPECT_TRUE(w2.isEmpty());

    // Reserve 8 slots, seed 5, drop 3 -> head=3, size=2, tail=5 (free slots: [5,6,7] and [0,1,2])
    queue.reserve(8u);
    for (gp::UInt32 i = 1u; i <= 5u; ++i)
    {
        queue.enqueue(i);
    }
    EXPECT_EQ(queue.discard(3u), 3u);

    queue.getWriteSpans(w1, w2);
    ASSERT_EQ(w1.size(), 3u);
    ASSERT_EQ(w2.size(), 3u);
    EXPECT_EQ(w1.size() + w2.size(), queue.freeSpace());

    // Simulate zero-copy split DMA write of 5 elements across both tail spans
    w1[0] = 100u;
    w1[1] = 101u;
    w1[2] = 102u;
    w2[0] = 103u;
    w2[1] = 104u;
    queue.commitWrite(5u);

    EXPECT_EQ(queue.size(), 7u);
    EXPECT_EQ(queue.freeSpace(), 1u);
    EXPECT_FALSE(queue.isLinear());

    // tryPrepareWrite triggers growth (7 + 4 = 11 -> cap 16) and exposes >= 4 free slots
    ASSERT_TRUE(queue.tryPrepareWrite(4u, w1, w2));
    EXPECT_GE(w1.size() + w2.size(), 4u);
    EXPECT_EQ(queue.capacity(), 16u);
    w1[0] = 200u;
    w1[1] = 201u;
    queue.commitWrite(2u);

    const gp::UInt32 expected[9] = { 4u, 5u, 100u, 101u, 102u, 103u, 104u, 200u, 201u };
    gp::UInt32 actual[9]{};
    ASSERT_EQ(queue.dequeueRange(actual, 9u), 9u);
    for (gp::USize i = 0u; i < 9u; ++i)
    {
        EXPECT_EQ(actual[i], expected[i]);
    }

    // FixedQueue rejects tryPrepareWrite exceeding capacity and clears output views
    gp::FixedQueue<gp::UInt32, 4u> fixed;
    ASSERT_TRUE(fixed.tryPrepareWrite(4u, w1, w2));
    EXPECT_EQ(w1.size() + w2.size(), 4u);
    fixed.commitWrite(2u);
    EXPECT_FALSE(fixed.tryPrepareWrite(3u, w1, w2));
    EXPECT_TRUE(w1.isEmpty());
    EXPECT_TRUE(w2.isEmpty());
}

// =====================================================================================================================
// Typed Test Suite Across Primitive and Owning Engine Types
// =====================================================================================================================

template <typename InType>
class QueueTypedTest : public ::testing::Test
{
protected:
    static InType makeValue(const gp::Int32 index) noexcept
    {
        if constexpr (gp::concepts::IsSameAs<InType, gp::String>)
        {
            gp::String value("item_");
            value.pushBack(static_cast<char>('0' + (index % 10)));
            return value;
        }
        else
        {
            return static_cast<InType>(index);
        }
    }
};

using QueueTestedTypes = ::testing::Types<gp::Int32, gp::UInt64, gp::Float64, gp::String>;
TYPED_TEST_SUITE(QueueTypedTest, QueueTestedTypes);

TYPED_TEST(QueueTypedTest, EnqueueDequeueWrapAndLinearize)
{
    gp::Queue<TypeParam> queue;
    for (gp::Int32 i = 0; i < 12; ++i)
    {
        queue.enqueue(this->makeValue(i));
    }
    EXPECT_EQ(queue.size(), 12u);

    for (gp::Int32 i = 0; i < 7; ++i)
    {
        TypeParam out{};
        ASSERT_TRUE(queue.tryDequeue(out));
        EXPECT_EQ(out, this->makeValue(i));
    }

    for (gp::Int32 i = 12; i < 22; ++i)
    {
        queue.enqueue(this->makeValue(i));
    }
    EXPECT_EQ(queue.size(), 15u);

    queue.linearize();
    EXPECT_TRUE(queue.isLinear());
    const gp::ConstVectorView<TypeParam> view = queue.asView();
    ASSERT_EQ(view.size(), 15u);
    for (gp::Int32 i = 0; i < 15; ++i)
    {
        EXPECT_EQ(view[static_cast<gp::USize>(i)], this->makeValue(7 + i));
    }
}

}   // namespace gp::tests
