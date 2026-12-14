// Copyright (c) - Graphical Playground. All rights reserved.
// For more information, see https://graphical-playground/legal
// mailto:support AT graphical-playground DOT com

#pragma once

#include "CoreMinimal.hpp"
#include "platforms/base/system/Thread.hpp"
#include "templates/Function.hpp"
#include <utility>

namespace gp::platform
{

/// @brief RAII OS thread that runs one callable and joins on destruction.
/// @details `gp::platform::Thread` takes a plain `entry(void*)` function pointer so that thread creation never
///          allocates ([ADR-0021], [ADR-0023]). Most call sites, mainly concurrency tests and tools, want to run a
///          capturing lambda. `ScopedThread` stores the lambda in a `gp::UniqueFunction` (inline storage, no
///          allocation for small captures) and passes `this` as the thread's `userData`.
/// @note The object is neither copyable nor movable: the running thread holds a pointer to it. Keep several workers
///       in a fixed array, or in a `gp::Vector<gp::UniquePtr<ScopedThread>>`.
class ScopedThread final
{
public:
    /// @brief Callable type run on the new thread.
    using Callable = gp::UniqueFunction<void(), 64u>;

public:
    /// @brief Constructs an idle object; call `start()` to launch a thread.
    ScopedThread() noexcept = default;

    /// @brief Starts a thread that runs `callable`.
    /// @param[in] callable Work to run on the new thread.
    /// @param[in] name Debugger-visible thread name.
    explicit ScopedThread(Callable callable, const char* const name = "GP_ScopedThread") noexcept
    {
        static_cast<void>(start(std::move(callable), name));
    }

    /// @brief Joins the thread if it is still running.
    ~ScopedThread() noexcept
    {
        join();
    }

    ScopedThread(const ScopedThread&) = delete;
    ScopedThread& operator=(const ScopedThread&) = delete;
    ScopedThread(ScopedThread&&) = delete;
    ScopedThread& operator=(ScopedThread&&) = delete;

public:
    /// @brief Starts a thread that runs `callable` (the object must be idle).
    /// @param[in] callable Work to run on the new thread.
    /// @param[in] name Debugger-visible thread name.
    /// @return True if the OS thread was created.
    [[nodiscard]] bool start(Callable callable, const char* const name = "GP_ScopedThread") noexcept
    {
        if (m_thread.isJoinable() || !callable.isBound())
        {
            return false;
        }
        m_callable = std::move(callable);

        ThreadDesc desc{};
        desc.name = name;
        desc.entry = &ScopedThread::run;
        desc.userData = this;
        return m_thread.start(desc) == ThreadResult::Success;
    }

    /// @brief Blocks until the thread finishes (no-op if it never started or was already joined).
    void join() noexcept
    {
        if (m_thread.isJoinable())
        {
            static_cast<void>(m_thread.join());
        }
    }

    /// @brief Reports whether a thread is running or finished but not yet joined.
    /// @return True while the thread is joinable.
    [[nodiscard]] bool isJoinable() const noexcept
    {
        return m_thread.isJoinable();
    }

private:
    /// @brief Thread entry trampoline: runs the stored callable.
    /// @param[in] userData The owning `ScopedThread`.
    /// @return Always 0.
    static gp::UInt32 run(void* const userData) noexcept
    {
        static_cast<ScopedThread*>(userData)->m_callable();
        return 0u;
    }

private:
    Callable m_callable{};
    Thread m_thread{};
};

}   // namespace gp::platform
