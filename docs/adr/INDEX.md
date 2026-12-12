# Architecture Decision Records (ADRs)

**Table of content:**  
[Overview](#overview)  
[ADR Index](#adr-index)  
┕ [Source Tree & Build Architecture](#source-tree--build-architecture)  
┕ [Module Anatomy & Subsystem Patterns](#module-anatomy--subsystem-patterns)  
┕ [Core Systems & Concurrency Primitives](#core-systems--concurrency-primitives)  
┕ [Math & Core Types](#math--core-types)  
┕ [Platform & OS Abstraction](#platform--os-abstraction)  
┕ [Concurrency & Event Routing](#concurrency--event-routing)  
┕ [Window Management](#window-management)  
┕ [Input System Architecture](#input-system-architecture)  
┕ [Entity Component System & World Architecture](#entity-component-system--world-architecture)  
┕ [Rendering & GPU Data Architecture](#rendering--gpu-data-architecture)  
┕ [Asset Pipeline & Offline Cooking](#asset-pipeline--offline-cooking)  

## Overview

The Architectural Decision Records (ADRs) directory documents the engineering choices that shape
`gp-engine`.

Because `gp-engine` follows a deconstructive pedagogy, the why matters as much as the how. These
records are a permanent ledger of the trade-offs, constraints, and AAA precedents behind the
architecture. They explain why the codebase enforces physical module boundaries, why it avoids
allocating STL containers in favor of custom memory-safe structures, and how it abstracts OS and
hardware details without hiding them.

Each ADR is an immutable contract for the codebase. Whether you are learning the engine, adding a
module, or studying engine architecture, this index lists every decision by subsystem.

## ADR Index

### Source Tree & Build Architecture

These records define the physical layout of the repository, the declarative build system, and the
strict visibility rules that prevent the codebase from becoming a tangled "ball of mud."

- [**ADR-0001**: Adoption of Public/Private/Internal Directory Discipline for Modules](
  ./ADR-0001.md)
  > Establishes a three-tier directory structure (`public/`, `private/`, `internal/`) enforced by
  > the build system to isolate module internals and prevent uncontrolled dependencies.
- [**ADR-0003**: CMake as Build Generator with GPBT as Declarative Orchestration Layer](
  ./ADR-0003.md)
  > Adopts CMake as the build generator paired with a declarative orchestration layer (GPBT) to
  > enable discovery-order independence and enforce module visibility.
- [**ADR-0004**: Lifecycle Separation via Top-Level Source Directories](./ADR-0004.md)
  > Splits the `source/` tree into top-level directories (`runtime/`, `developer/`, `launch/`, etc.)
  > that encode build-lifecycle rules so tooling and editor code stay out of shipping game binaries.
- [**ADR-0005**: Monorepo Layout and Repository Root Conventions](./ADR-0005.md)
  > Defines a five-folder monorepo layout and establishes `lower-kebab-case` directory naming
  > conventions to keep the repository root clean and reduce onboarding friction.
- [**ADR-0008**: GPBT Extracted to an Independent, Versioned Repository](./ADR-0008.md)
  > Extracts the GPBT build tool into a standalone, version-controlled repository linked as a Git
  > submodule, decoupling its release cadence from the main engine.
- [**ADR-0041**: Three-Tier Engine Bootstrapping Topology (`gp::core`, `gp::application`,
  `gp::launch`)](./ADR-0041.md)
  > Enforces a strict upward Directed Acyclic Graph (DAG) separating foundational OS primitives
  > (`gp::core`), the hot-reloadable runtime orchestrator (`gp::application`), and the static
  > executable entry-point shell (`gp::launch`) so low-level subsystems can query boot parameters
  > without circular module dependencies.

### Module Anatomy & Subsystem Patterns

These records dictate how pluralistic systems (like rendering, audio, and physics) are designed to
support multiple APIs while maintaining a single, unified interface for the engine.

- [**ADR-0002**: Abstracted Rendering Hardware Interface (RHI) with Runtime-Loaded Backends](
  ./ADR-0002.md)
  > Mandates a `base/` plus N-backends split for the Rendering Hardware Interface so concrete
  > graphics APIs (Vulkan, D3D12, Metal) load as dynamic plugins at runtime without compile-time
  > coupling.
- [**ADR-0006**: Co-Located Documentation, Tests, and Benchmarks per Module](./ADR-0006.md)
  > Rejects satellite test directories in favor of co-locating tests, benchmarks, and documentation
  > inside each module so these assets move and refactor atomically with the code they describe.
- [**ADR-0007**: Uniform Base+N-Backends Pattern for All Pluralistic Subsystems](./ADR-0007.md)
  > Generalizes the abstract RHI structure to all pluralistic subsystems (Audio, Physics, Parsers),
  > requiring a central `base/` module alongside independent, dynamically loaded backend modules.
- [**ADR-0061**: Hybrid Static/Dynamic Module Manager and Per-Module Shadow Malloc Binding](
  ./ADR-0061.md)
  > Establishes `gp::modules` (`IModule`, `ModuleManager`, `GP_IMPLEMENT_MODULE`) inside `gp::core`
  > to orchestrate dynamic (`.dll`/`.so`/`.dylib`) and monolithic static engine modules. It enforces
  > an entry-point ABI handshake (`gpInitializeModule`) that synchronizes each shared library's
  > image-local `g_localShadowMalloc` pointer prior to module allocation, injects per-DLL
  > `operator new`/`delete` overrides, and executes lock-free-loader, reverse-LIFO teardown
  > (amending [ADR-0041](./ADR-0041.md)).

### Core Systems & Concurrency Primitives

These records detail the foundational multi-threading primitives and core data structures of the
engine. By rejecting the C++ Standard Library (`<thread>`, `<atomic>`) in favor of custom,
STL-free implementations, the engine guarantees ABI stability across dynamic modules, eliminates
hidden heap allocations, and provides the absolute memory control required for high-performance,
lock-free architectures.

- [**ADR-0021**: STL-Free Concurrency Primitives and Platform Abstraction](./ADR-0021.md)
  > Rejects `<thread>`, `<mutex>`, and `<atomic>` in favor of custom engine-native primitives
  > (`gp::thread::Atomic`, `gp::thread::Thread`, `gp::container::SPSCByteRingBuffer`) placed in the
  > core module, giving explicit memory control and ABI stability across module boundaries.
- [**ADR-0022**: Functional, Stateless Thread Execution over Object-Oriented Payloads](
  ./ADR-0022.md)
  > Rejects object-oriented thread interfaces (e.g., `IRunnable`) and `std::thread` in favor of
  > stateless, C-style function pointers with `void*` context payloads, eliminating virtual dispatch
  > overhead and forced heap allocations to match low-level OS APIs and support data-oriented Job
  > Systems.
- [**ADR-0023**: Zero-Allocation Thread Handoff via Suspended Creation and OS Synchronization](
  ./ADR-0023.md)
  > To prevent heap allocations and dangling pointers during OS thread creation, the engine mandates
  > a synchronized handoff protocol where threads are spawned in a suspended state
  > (`CREATE_SUSPENDED`). Startup parameters (including string names and context pointers) are
  > passed via a parent-stack-allocated payload, and the parent thread blocks on an OS event until
  > the child copies the data to its own local stack.
- [**ADR-0024**: Strict Compile-Time Lock-Free Guarantees via Concept-Constrained Atomics](
  ./ADR-0024.md)
  > The C++ standard library (`std::atomic<T>`) silently falls back to hidden OS software locks if
  > `T` exceeds the hardware's native register size, silently destroying real-time thread scaling.
  > The engine strictly forbids this by constraining `gp::Atomic<T>` with a `C++20` concept
  > (`AtomicValue`). This guarantees that any atomic instantiation is 1, 2, 4, or 8 bytes and
  > trivially copyable, so it compiles 1:1 down to hardware-native lock-free instructions (e.g.,
  > `LOCK CMPXCHG`) or fails at compile time.
- [**ADR-0025**: MESI Cache-Line Isolation and Shadow Indexing in Lock-Free Structures](
  ./ADR-0025.md)
  > To prevent "False Sharing" (cache-line ping-ponging) from bottlenecking cross-core throughput,
  > all lock-free communication primitives (e.g., `SPSCRingBuffer`) must explicitly align and pad
  > their internal state to hardware cache-line boundaries (64 bytes), separating Read-Only,
  > Producer-Modified, and Consumer-Modified zones. Cross-thread atomic reads are also minimized
  > using local "Shadow Index Caching," restricting interconnect bus traffic to when a buffer is
  > completely full or completely empty.
- [**ADR-0030**: 64-Bit Integer Nanoseconds and Rational Frame Rates as Canonical Time Units](
  ./ADR-0030.md)
  > Storing accumulated engine time in 32-bit `float` degrades precision past 1 millisecond after
  > just 4.5 hours of uptime, while storing frame rates as floating-point seconds (`1.0f / 60.0f =
  > 0.016666668f`) introduces cumulative rounding drift during long cutscenes and deterministic
  > replays. The engine mandates 64-bit integer nanoseconds (`gp::Int64` for `Duration`,
  > `gp::UInt64` for `Timestamp`) as the canonical internal representation ($\pm 292$ years range at
  > $1\text{ ns}$ resolution) alongside rational `FrameRate` (`numerator` / `denominator`) for exact
  > frame intervals. Floating-point deltaTime (`Float32` / `Float64`) is strictly a read-only leaf
  > view generated for shader and physics integrators.
- [**ADR-0031**: Dual Hardware Counters and Per-Thread High-Resolution Kernel Waitable Timers](
  ./ADR-0031.md)
  > Calling Win32 `Sleep(1)` defaults to a 15.625ms OS scheduler quantum, while globally forcing
  > `timeBeginPeriod(1)` degrades system-wide power efficiency and battery life across all running
  > processes. Furthermore, OS monotonic clocks (`QueryPerformanceCounter`) have higher read latency
  > (~15-25ns) than raw CPU cycle counters (`__rdtsc` ~1-3ns). `gp::platform::Time` abstracts both
  > an invariant monotonic nanosecond clock (with a 1-cycle multiply fast-path when QPC runs at 10
  > MHz) and a raw CPU cycle counter (`cpuCycles()`) for micro-profiling, while implementing
  > sub-millisecond thread sleep via thread-local `CREATE_WAITABLE_TIMER_HIGH_RESOLUTION` kernel
  > objects on Windows and `clock_nanosleep` on POSIX.
- [**ADR-0032**: Hierarchical Simulation Clock Domains with Multiplicative Time Dilation](
  ./ADR-0032.md)
  > A single global `DeltaTime` cannot simultaneously support pausing the game world while keeping
  > UI animations smooth, triggering a 0.05x hit-stop on characters while keeping camera shake at
  > 1.0x, or running network prediction at an independent rate. Inspired by Frostbite and Decima,
  > the engine separates hardware timekeeping (`EngineClock`) from hierarchical domain clocks
  > (`SimulationClock`). Any `SimulationClock` may attach to a parent clock; pause states propagate
  > downward (`isEffectivelyPaused()`) and time dilation scales multiply
  > (`getEffectiveTimeScale()`), with zero heap allocations.
- [**ADR-0033**: Outlier-Rejected Delta Smoothing and Fixed-Accumulator Interpolation ($\alpha$)](
  ./ADR-0033.md)
  > Raw frame-to-frame deltas suffer from micro-jitter caused by OS background threads and driver
  > buffer queues, while physics simulations explode if fed variable deltas or unbounded sub-steps
  > during a CPU stall ("Spiral of Death"). The clock subsystem provides selectable delta smoothing
  > (Raw, Exponential Moving Average, or Unreal-style Outlier-Rejected Rolling Window) alongside a
  > deterministic Fixed-Timestep Accumulator that outputs discrete step counts capped by
  > `maxSubSteps` and a normalized interpolation factor $\alpha \in [0.0, 1.0)$ for smooth visual
  > rendering between fixed physics ticks.
- [**ADR-0042**: Lifetime-Scoped Arena Allocators, Allocator Contract, and Named Pool Telemetry](
  ./ADR-0042.md)
  > Container-owned storage wrappers modeled after Unreal Engine (`SizedAllocatorBase`,
  > `ForAnyElementType`, `ForElementType<T>`) invert memory ownership by embedding the container's
  > data pointer inside the policy, cannot be instantiated as standalone memory allocators, and fail
  > to express explicit physical memory lifetimes (per-frame linear scratchpads, LIFO stacks, and
  > fixed-block node pools). `gp-engine` replaces container storage wrappers with a first-class,
  > lifetime-scoped allocator library (`HeapAllocator`, `AlignedHeapAllocator`, `LinearAllocator`,
  > `StackAllocator`, `PoolAllocator`, `FixedBufferAllocator`, `InlineAllocator`,
  > `ThreadScratchAllocator`, `TaggedAllocator`, and `PolymorphicAllocator`) backed by
  > `gp::memory::Malloc`. All allocators satisfy a unified C++23 sized allocation contract
  > (`gp::concepts::IsAllocator`) that passes `oldSizeInBytes` on reallocation and deallocation to
  > enable headerless $O(1)$ arena operations and named pool telemetry (`GP_MEM_ALLOC_N`,
  > `GP_MEM_FREE_N`) in the Tracy profiler.
- [**ADR-0045**: Intrusive Reference-Counted Smart Pointers and Bit-Packed Atomic RHI Lifecycle
  State](./ADR-0045.md)
  > Establishes `gp::RefCountedPtr<T, Policy>` as an 8-byte, zero-control-block intrusive smart
  > pointer paired with `IntrusiveRefCounted<Derived, ThreadSafety>` and a 32-bit bit-packed atomic
  > lifecycle counter (`AtomicRefStateCounter`: 30-bit reference count + `MarkedForDelete` and
  > `Deleting` state flags). This architecture eliminates external control-block heap allocations,
  > guarantees single-register passing across dynamic RHI module boundaries, prevents ABA
  > resurrection races during multi-threaded deferred GPU resource deletion, and supports custom
  > policy binding for native COM interfaces (`ID3D12Resource`, `IDXGISwapChain`).
- [**ADR-0048**: Elastic Page-Chunked Linear Arenas and Context-Swapped Fiber Scratch Allocators](
  ./ADR-0048.md)
  > OS thread-local scratchpad allocators (`ThreadScratchAllocator`) corrupt memory and trigger
  > silent cross-thread data races when cooperative fibers yield at dependency counters
  > (`waitForCounter`) and migrate across worker threads via work stealing, while pre-allocating
  > fixed worst-case contiguous slabs for every fiber in a large pool ($M \gg N$) wastes tens of
  > megabytes of idle RAM. `gp-engine` introduces a two-tier fiber-safe scratch architecture in
  > `gp::memory`: a lock-free, ABA-safe `PagePool` that leases fixed-size memory pages (`64 KiB`
  > default) on demand, an elastic `PagedLinearAllocator` that chains pages intrusively with $O(1)$
  > cross-page `MemoryMark` unwinding and zero idle memory footprint, and a context-swapped
  > `FiberScratchArena` / `FiberScratchAllocator` / `ScopedFiberScratchMark` suite paired with
  > fiber-switch epoch assertions in `ScopedScratchMark` to mechanically catch illegal fiber yields
  > inside thread-local scratch scopes.
- [**ADR-0046**: Hybrid 24-Byte SSO String, Engine-Native `CharTraits`, and UTF Codec](
  ./ADR-0046.md)
  > Establishes `gp::container::BasicString<CharT, Allocator>` (`gp::String`, `gp::WString`,
  > `gp::U8String`, `gp::U16String`, `gp::U32String`, `gp::InlineString<N>`, `gp::ScratchString`) as
  > a 24-byte owning string container combining in-situ Small String Optimization (`22` `char`
  > capacity with zero heap allocations) and first-class `gp::concepts::IsAllocator` arena
  > integration ([ADR-0042](./ADR-0042.md)), backed by an STL-free `constexpr`
  > `gp::container::CharTraits<CharT>` and a zero-allocation `gp::unicode` UTF-8/16/32 transcoding
  > and codepoint iteration subsystem.
- [**ADR-0047**: Sharded Global Interned String Pool (`gp::Name`), Split Numeric Instance Suffixes, and `constexpr` Hash Literals](./ADR-0047.md)
  > Establishes `gp::container::Name` (`gp::Name`) as an 8-byte, trivially copyable, $O(1)$-comparable
  > interned identifier combining a 32-bit `NameEntryId` handle into a 64-shard, cache-line-isolated
  > global `NamePool` with an Unreal-inspired 32-bit split numeric instance suffix (`m_number`),
  > paired with `constexpr` 64-bit FNV-1a `gp::NameHash` (`_nh`) compile-time string literals.
- [**ADR-0055**: Allocator-Aware Contiguous Dynamic Array (`gp::Vector`) and Trivial Relocatability](./ADR-0055.md)
  > Establishes `gp::container::Vector<T, Allocator>` (`gp::Vector`, `gp::InlineVector`,
  > `gp::FixedVector`, `gp::ScratchVector`, `gp::PolymorphicVector`, `gp::AlignedVector`) as a
  > 24-byte contiguous dynamic array integrating sized `gp::concepts::IsAllocator` arenas
  > ([ADR-0042](./ADR-0042.md)), bitwise relocation (`gp::concepts::IsRelocatable`),
  > uninitialized/defaulted construction fast-paths, and $O(1)$ unordered swap-erase semantics.
- [**ADR-0056**: Contiguous and Byte-Strided Sequence Views (`gp::VectorView` and `gp::StridedView`)](./ADR-0056.md)
  > Establishes `gp::container::VectorView<T>` (`16 B`) and `gp::container::StridedView<T>` (`24 B`)
  > as STL-free, `constexpr`, non-owning sequence views standardized on `gp::USize` and signed
  > `gp::ISize` byte strides, decoupling engine APIs from concrete container allocators and bridging
  > Array-of-Structures (AoS) and Structure-of-Arrays (SoA) data streams without heap allocations.
- [**ADR-0047**: Sharded `gp::Name` Pool, Split Numeric Suffixes, and `constexpr` Hash Literals](
  ./ADR-0047.md)
  > Establishes `gp::container::Name` (`gp::Name`) as an 8-byte, trivially copyable,
  > $O(1)$-comparable interned identifier combining a 32-bit `NameEntryId` handle into a 64-shard,
  > cache-line-isolated global `NamePool` with an Unreal-inspired 32-bit split numeric instance
  > suffix (`m_number`), paired with `constexpr` 64-bit FNV-1a `gp::NameHash` (`_nh`) compile-time
  > string literals.
- [**ADR-0049**: Dual-Tier Platform Execution Contexts and Scratch-Bound Cooperative Fibers](
  ./ADR-0049.md)
  > OS kernel thread context switches incur 1-10 microsecond scheduler transitions, TLB flushes, and
  > kernel lock contention when worker threads block on job dependencies, while C++20 stackless
  > coroutines infect entire engine call trees with "colored" return types that cannot yield from
  > deep C++ helper routines. `gp-engine` introduces a dual-tier cooperative execution architecture
  > in `gp::core`: a low-level `gp::platform::FiberContext` abstracting Windows CET/TEB-safe Win32
  > Fibers (`CreateFiberEx` / `SwitchToFiber`) and POSIX zero-syscall `x86_64`/`ARM64` ABI
  > register-frame switches with `PROT_NONE` hardware guard pages, paired with a high-level
  > `gp::thread::Fiber` that owns an elastic [`PagedLinearAllocator`](./ADR-0048.md), supports
  > two-tier stack sizing (`64 KiB` standard / `512 KiB` large), re-arms completed tasks without
  > stack reallocation, and automatically swaps [`FiberScratchArena`](./ADR-0048.md) bindings across
  > cooperative yields and cross-core work-stealing migrations.
- [**ADR-0050**: Intrusive Stack Wait-Nodes, 64-Bit Packed Job Counters, and Post-Switch Stack
  Latches](./ADR-0050.md)
  > Global fixed-capacity fiber wait tables incur $O(M)$ cross-core cache-line invalidations on
  > every job completion, while naive check-then-park counters suffer from lost wakeups or dual-core
  > stack clobbering when a waker resumes a fiber before the yielding core finishes saving its
  > registers. `gp-engine` introduces zero-allocation, stack-resident `gp::thread::JobWaitNode`
  > entries, a 64-bit bit-packed `gp::thread::JobCounter` (`CacheAlignedJobCounter`), a binary
  > `gp::thread::JobFence`, and a hardware-enforced `Fiber::m_isStackActive` post-switch release
  > latch in `gp::core`.
- [**ADR-0051**: Bounded Lock-Free Chase-Lev Work-Stealing Deques and Vyukov Sequence MPMC Job
  Queues](./ADR-0051.md)
  > Centralized job queues bottleneck across 16-64 hardware threads due to MESI cache-line bouncing
  > and FIFO cache thrashing, while dynamic Chase-Lev deques violate deterministic frame budgets by
  > allocating and garbage-collecting ring buffers on the hot path. `gp-engine` introduces a hybrid,
  > zero-allocation Layer 2 queue architecture in `gp::core`: a per-worker bounded lock-free
  > Single-Producer Multi-Consumer (SPMC) `gp::thread::WorkStealingDeque<T>` (Chase-Lev with Lê et
  > al. C11 memory ordering), a bounded Multi-Producer Multi-Consumer (MPMC)
  > `gp::thread::MPMCRingQueue<T>` (Vyukov per-slot sequence-stamp ring), and 32-byte POD
  > `gp::thread::JobDecl` and `gp::thread::JobQueueItem` descriptors.
- [**ADR-0052**: M:N Cooperative Fiber Job System, RDG Task Graphs, and Context-Aware Parallel-For](
  ./ADR-0052.md)
  > Scheduling hundreds of Render Dependency Graph (RDG) passes purely by parking imperative fibers
  > on `JobCounter` barriers exhausts fixed fiber pools and introduces frame-level wave bubbles,
  > while stackless continuation graphs destroy sequential C++ control flow and lack per-worker RHI
  > command context indexing. `gp-engine` introduces the Layer 3 `gp::thread::JobSystem` in
  > `gp::core`: an $M:N$ cooperative fiber work-stealing scheduler combining lazy two-tier fiber
  > pool acquisition (`64 KiB` / `512 KiB`), priority MPMC and Chase-Lev SPMC queues, a
  > zero-allocation declarative DAG continuation subsystem (`gp::thread::JobGraphNode` /
  > `gp::thread::JobGraph`) tailored for RDG pass compilation, and a worker-index-aware
  > `parallelFor` splitter (`JobContext`) for lock-free per-worker RHI command-list recording.
- [**ADR-0054**: Zero-Allocation Lock-Free Multi-Sink Logger and Hybrid `GP_LOG` Architecture](
  ./ADR-0054.md)
  > Establishes `gp::log` in `gp::core` as a zero-heap-allocation, multi-sink logging subsystem
  > combining `<charconv>` stack formatting, `consteval` format string verification, atomic
  > `LogCategory` filtering, dual synchronous/lock-free MPMC ring execution, and a hybrid C++23
  > function plus short-circuiting `GP_LOG` macro front-end.
- [**ADR-0057**: Runtime Console Variable and Command Registry with Dual-Slot Render Sync](
  ./ADR-0057.md)
  > Adopts a zero-allocation runtime console subsystem (`gp::console`) in `gp::core` that combines
  > O3DE/id Tech intrusive static registration with Unreal-style dual Game/Render slots, priority
  > tiers, and `gp::Delegate` notifications.
- [**ADR-0058**: Compact Bit-Packed Mutexes, Futex Parking, and Fiber-Safe Recursive Locks](
  ./ADR-0058.md)
  > Introduces `gp::thread::Mutex` (4B), `RecursiveMutex` / `CriticalSection` (16B),
  > `SharedMutex` (8B), `OnceFlag` / `GP_CALL_ONCE` (4B), `UniqueLock`, and `SharedLock` in
  > `gp::core`, pairing single-instruction inline atomic fast paths with `gp::platform::Futex`
  > kernel address parking (`WaitOnAddress`, `futex`, `__ulock_wait`) and dual-domain
  > fiber/thread recursive ownership tokens.
- [**ADR-0059**: Dual-Mode Non-Nullable SharedRef, SharedPtr, WeakPtr, and In-Place Control Blocks](
  ./ADR-0059.md)
  > Introduces `gp::SharedRef<T, Mode>`, `gp::SharedPtr<T, Mode>`, `gp::WeakPtr<T, Mode>`,
  > `gp::SharedFromThis<T, Mode>`, `gp::makeShared`, `gp::allocateShared`, and `gp::makeShareable`
  > in `gp::core`, pairing a 16-byte dual-counter reference controller wired to
  > `gp::RefCountThreadSafety` with single-allocation in-place construction and engine-allocator
  > integration.
- [**ADR-0062**: Specialized Associative Map and Set Trios (`gp::Map`, `gp::Set`, `Compact*`,
  `Sparse*`)](./ADR-0062.md)
  > Establishes three specialized associative hash-container topologies in `gp::core` for both
  > key-value maps and key-only sets, each paired with a duplicate-key multi variant (twelve
  > containers total): flat SIMD SwissTable (`gp::Map`, `gp::MultiMap`, `gp::Set`, `gp::MultiSet`),
  > dense array plus 5-byte/slot open-addressed index (`gp::CompactMap`, `gp::CompactMultiMap`,
  > `gp::CompactSet`, `gp::CompactMultiSet`), and `BitWord`-masked sparse slot pooling with bucket
  > chaining (`gp::SparseMap`, `gp::SparseMultiMap`, `gp::SparseSet`, `gp::SparseMultiSet`). All
  > twelve containers integrate sized `gp::concepts::IsAllocator` arenas
  > ([ADR-0042](./ADR-0042.md)), separate `InHash` / `InEqual` / `InAllocator` template parameters,
  > and zero-allocation heterogeneous lookup over `gp::hashing::hashOf`.
- [**ADR-0070**: Allocator-Aware Contiguous Ring-Buffer FIFO Queue (`gp::Queue`)](./ADR-0070.md)
  > Establishes `gp::Queue<InT, InAllocator>` (`gp::Queue`, `gp::ScratchQueue`, `gp::InlineQueue`,
  > `gp::FixedQueue`, `gp::PolymorphicQueue`, `gp::AlignedQueue`) as a standalone 32-byte
  > power-of-two circular ring-buffer FIFO container in `gp::core`, integrating sized
  > `gp::concepts::IsAllocator` arenas ([ADR-0042](./ADR-0042.md)), bitwise relocation
  > (`gp::concepts::IsRelocatable`), zero-copy `gp::VectorView` ring spans
  > ([ADR-0056](./ADR-0056.md)), and split-ring bulk enqueue, dequeue, and discard operations.

### Math & Core Types

These records cover the mathematical and foundational data structure decisions that ensure
engine-wide consistency.

- [**ADR-0009**: Vector4 default construction uses homogeneous point coordinates](./ADR-0009.md)
  > Establishes that the default constructor for the engine's 4D vector type initializes as a
  > homogeneous point (`w=1`) rather than a direction (`w=0`) or a zero-vector, for affine
  > transformations by default.
- [**ADR-0037**: Vector4 as a General-Purpose Four-Dimensional Vector with Homogeneous Coordinate
  Support](./ADR-0037.md)
  > Defines `gp::math::Vector4<T>` as a general-purpose four-dimensional vector whose mathematical
  > operations consistently account for all four components, while preserving its compatibility with
  > homogeneous 3D coordinates (`w = 0` for directions, `w = 1` for points). This separates general
  > 4D mathematics from affine point/direction semantics, preventing context-dependent behavior in
  > fundamental vector operations.

### Platform & OS Abstraction

These records outline how the engine isolates operating system complexities using an injected
Hardware Abstraction Layer (HAL).

- [**ADR-0010**: Adoption of SDL3 as the Primary Platform Abstraction Backend](./ADR-0010.md)
  > Selects SDL3 to handle OS windowing, input polling, and device discovery as the concrete
  > implementation behind the engine's generic HAL.
- [**ADR-0011**: Dependency-Injected Application Backend Interface for Platform Agnosticism](
  ./ADR-0011.md)
  > Establishes `IApplicationBackend` so engine logic stays independent of the OS/SDL3 layer, with
  > the concrete backend injected at the executable level (e.g., inside `gp_editor`).
- [**ADR-0012**: Centralized Application Layer for Platform Lifecycle and Event Orchestration](
  ./ADR-0012.md)
  > Defines `gp::application::Application` as the central host that owns the injected backend,
  > tracks active windows, and orchestrates OS events and engine subsystems.
- [**ADR-0053**: Job System, Double-Buffered Frame Arenas, and Task Graphs in `gp::Application`](
  ./ADR-0053.md)
  > Amends and extends [ADR-0012](./ADR-0012.md) by integrating `gp::thread::JobSystem`
  > ([ADR-0052](./ADR-0052.md)), command-line thread count overrides ([ADR-0040](./ADR-0040.md)),
  > double-buffered per-frame `gp::memory::LinearAllocator` arenas ([ADR-0042](./ADR-0042.md)), and
  > zero-allocation arena-backed `gp::thread::JobGraph` execution phases (`onBuildFrameGraph` and
  > `onBuildRenderGraph`) directly into `gp::Application`.
- [**ADR-0028**: Zero-Allocation Cached Display Topology and Shadow Mode Tables](./ADR-0028.md)
  > Querying OS display managers (`EnumDisplaySettings`, `SDL_GetFullscreenDisplayModes`) at runtime
  > triggers synchronous EDID/driver calls and heap allocations that stall the calling thread. To
  > eliminate runtime allocations and OS stalls, `gp::hal::generic::Display` caches monitor bounds,
  > work areas, HDR luminance metadata, and deduplicated `DisplayMode` tables inside fixed-capacity
  > inline storage (`kMaxCachedModes = 64`). The topology is populated once on startup and
  > incrementally synchronized via `DisplayEvent` packets from the lock-free `SPSCByteRingBuffer`.
- [**ADR-0029**: Centralized Display Topology, Spatial Resolution, and Headless Virtual Display
  Fallback](./ADR-0029.md)
  > Scattering display enumeration, multi-monitor spatial math, and hotplug table management across
  > individual OS backends duplicates complex geometry logic and causes nullptr crashes when the
  > engine runs on headless CI runners or dedicated servers without a physical display. To guarantee
  > a uniform contract, `gp::hal::generic::ApplicationBackend` centralizes the active display
  > pointer table (`kMaxDisplays = 16`), implements deterministic spatial resolution
  > (`getDisplayForPoint` via nearest clamped boundary distance and `getDisplayForRect` via maximum
  > overlapping pixel area), and automatically provisions a synthetic `1920x1080 @ 60Hz` virtual
  > primary display whenever zero physical monitors are detected.
- [**ADR-0038**: Sync Modal Message Boxes and Async Native File Dialogs with Headless
  Auto-Resolution](./ADR-0038.md)
  > Native OS file and folder pickers execute on asynchronous desktop compositor loops that stall
  > swapchain presentation or deadlock the window manager if blocked synchronously on the Game
  > Thread. Conversely, fatal assertion and crash message boxes must block synchronously and
  > function even before the graphics/window backend is initialized or after it has crashed.
  > Spawning interactive OS modal dialogs on headless CI runners or dedicated servers also hangs
  > automated pipelines indefinitely. The HAL `IDialog` subsystem separates synchronous modal alerts
  > (`showAlert`, `showMessageBox`, capable of pre-initialization panic execution and custom
  > button/theme layouts) from non-blocking, callback-driven native file/folder pickers
  > (`showOpenFileDialog`, `showSaveFileDialog`, `showOpenFolderDialog`), while `generic::Dialog`
  > enforces deterministic headless auto-resolution (returning the designated default button or
  > immediate cancellation without blocking).
- [**ADR-0040**: Zero-Allocation `.bss` Arena and Tokenized `StringView` Command-Line Parser](
  ./ADR-0040.md)
  > Establishes a globally accessible, zero-heap-allocation command-line subsystem in `gp::core`
  > backed by a fixed-capacity `.bss` character arena (`8 KiB`) and a contiguous `gp::StringView`
  > token array (`128` slots), providing non-dangling lifetime guarantees, last-wins override
  > semantics, `-no-<flag>` boolean negation, and `<charconv>` typed value extraction before dynamic
  > memory allocators initialize.
- [**ADR-0043**: Zero-Allocation `.bss` Folder Discovery and `PathBuffer` in `gp::platform::Paths`](
  ./ADR-0043.md)
  > Establishes `gp::platform::Paths` in `gp::core` as a unified, zero-heap-allocation OS directory
  > discovery and lexical path normalization subsystem backed by translation-unit `.bss` caches and
  > stack-allocated `gp::PathBuffer` (`gp::FixedString<1024>`), abstracting Windows Known Folders
  > (`SHGetKnownFolderPath`), Linux XDG Base Directories (`$XDG_DATA_HOME`, `$XDG_CONFIG_HOME`,
  > `$HOME`), and macOS Application Support / bundle paths alongside `constexpr`-capable path
  > slicing, relative directory collapsing, and path resolution.
- [**ADR-0044**: Layered Virtual File System (VFS) Mount-Point and Logical URI Routing
  Architecture](./ADR-0044.md)
  > Defines the future I/O Virtual File System (`gp::vfs`) architecture as a priority-layered mount
  > table that consumes physical OS directory roots from `gp::platform::Paths`
  > ([ADR-0043](./ADR-0043.md)) and binds them, alongside read-only compressed archive/pak backends
  > and mod override layers, to logical URI schemes (`engine://`, `game://`, `user://`,
  > `appdata://`, `cache://`, `temp://`), isolating gameplay, shader, and asset streaming code from
  > physical disk layouts and console sandbox partitions.
- [**ADR-0060**: Zero-Allocation OS `FileHandle`, Positional `readAt`/`writeAt`, Atomic Writes, and
  Stack Directory Iteration in `gp::platform::FileSystem`](./ADR-0060.md)
  > Establishes `gp::platform::FileSystem` and `gp::platform::FileHandle` in `gp::core` as the
  > Layer 0 zero-heap-allocation OS file and directory I/O subsystem, pairing non-polymorphic RAII
  > OS file descriptors with lock-free positional I/O (`pread`/`pwrite` and Win32 `OVERLAPPED`
  > offsets), crash-safe atomic write-and-rename transactions (`writeAtomic`), and zero-allocation
  > stack-buffered directory tree traversal (`iterateDirectory`) below Layer 1
  > `gp::vfs::VirtualFileSystem` ([ADR-0044](./ADR-0044.md)).

### Concurrency & Event Routing

These records define how data moves safely between threads, prioritizing determinism and
cache-locality.

- [**ADR-0013**: Multi-Threaded Event Architecture via Lock-Free Queues and Immutable Frame State](
  ./ADR-0013.md)
  > Mandates that a dedicated OS thread pumps OS events into a Single-Producer/Single-Consumer
  > lock-free ring buffer, letting the Game Thread drain them at frame start for an immutable input
  > state.
- [**ADR-0019**: Type-Length-Value (TLV) Byte-Stream for Cross-Thread Event Routing](./ADR-0019.md)
  > Rejects fixed-size Tagged Unions and polymorphic event objects in favor of a contiguous raw byte
  > stream (`EventHeader` + payload). This eliminates the "Largest Payload Problem," natively
  > supports variable-length data (like file drop paths or UTF-8 text input), and maximizes CPU
  > cache efficiency.
- [**ADR-0020**: Strict Data-Oriented Design (PODs) at the Hardware-to-Engine Boundary](
  ./ADR-0020.md)
  > Mandates that all events crossing from the OS thread to the Game thread must be Trivially
  > Copyable, Standard Layout Plain Old Data (POD) structs. Explicitly forbids the use of C++
  > inheritance, virtual tables, RTTI, and heap allocations (`new`/`delete`) at the HAL level to
  > prevent heap fragmentation and lock contention.
- [**ADR-0026**: Two-Tier Backpressure and Critical Reserve Admission in Lock-Free Event Queues](
  ./ADR-0026.md)
  > High-polling-rate peripherals (8000 Hz mice, controller IMUs) can saturate a fixed-capacity
  > lock-free ring buffer during temporary Game Thread stalls, causing critical discrete state
  > transitions (such as `KeyState::Released` or `WindowAction::CloseRequested`) to be dropped and
  > leaving the engine in a desynchronized "stuck key" state. To prevent this while maintaining a
  > non-blocking OS message pump, the event producer enforces a two-tier admission policy:
  > high-frequency continuous events (`Mouse::Moved`, `Gamepad::AxisMoved`, `Sensor`,
  > `Touch::Motion`) are shed once free ring buffer capacity drops below a reserved threshold
  > (`criticalReserveBytes`), preserving dedicated headroom strictly for discrete lifecycle and
  > button-state transitions.
- [**ADR-0027**: Event-Driven Window Shadow State for Lock-Free Game Thread Queries](./ADR-0027.md)
  > Native OS windowing APIs (Win32, Cocoa, Wayland, SDL3) restrict window property queries
  > (`GetWindowRect`, `SDL_GetWindowSize`) to the main OS thread; invoking them from the Game or
  > Render threads causes race conditions, kernel syscall overhead, and mid-frame state tearing. To
  > guarantee thread safety and zero-cost queries, `gp::hal::generic::Window` maintains a local
  > "Shadow State" (cached dimensions, framebuffer pixel extent, position, DPI scale, focus, and
  > visibility flags). This shadow state is mutated exclusively on the Game Thread when draining
  > `WindowEvent` packets from the lock-free `SPSCByteRingBuffer`, turning all IWindow getters into
  > deterministic, `constexpr` L1-cache reads.

### Window Management

These records establish type-safe patterns for native OS windows and screen coordinates.

- [**ADR-0014**: Type-Safe Native Handles Using Tagged Unions over Opaque Void Pointers](
  ./ADR-0014.md)
  > Rejects a generic `void*` for OS window handles (HWND, Wayland surface, etc.) in favor of a
  > tagged union (Struct + Enum) to enforce type safety and backend identification at compile time
  > and runtime.
- [**ADR-0015**: Strict Semantic Differentiation Between Point2D (Position) and Extent2D (Size)](
  ./ADR-0015.md)
  > Establishes separate, type-safe POD structs for coordinate positions (`Point2D`) versus
  > dimensional sizes (`Extent2D`) in window management, preventing logical bugs caused by passing a
  > width/height into an x/y parameter.

### Input System Architecture

These records detail how raw hardware signals are translated into ergonomic, domain-specific state
for gameplay programmers.

- [**ADR-0016**: Explicit Separation of Physical ScanCodes and Logical KeyCodes](./ADR-0016.md)
  > Separates `ScanCode` (the physical hardware location of the key on the board, used for gameplay
  > controls like WASD) from `KeyCode` (the localized OS character mapping, used for UI text
  > typing).
- [**ADR-0017**: Domain-Specific Input State Abstractions for Keyboard, Mouse, and Gamepad](
  ./ADR-0017.md)
  > Defines localized, independent classes (`Keyboard`, `Mouse`, `Gamepad`) that maintain their own
  > previous and current state arrays, providing ergonomic polling APIs (e.g., `isKeyPressed`) for
  > gameplay programmers.
- [**ADR-0018**: Capability-Based Device Abstraction (Input, Haptic, Spatial)](./ADR-0018.md)
  > Establishes a modular hierarchy for hardware devices, separating them by capability (e.g.,
  > `InputDevice` for buttons, `HapticDevice` for rumble/force-feedback, `SpatialDevice` for VR/Gyro
  > tracking) rather than monolithically grouping them.
- [**ADR-0034**: Sub-Frame Edge Latching and Two-Phase Frame Transition Snapshots](./ADR-0034.md)
  > Naive double-buffered input state arrays (`current[k] && !previous[k]`) silently drop rapid
  > sub-frame "micro-clicks" whenever both a `KeyState::Pressed` and `KeyState::Released` event for
  > the same button are queued into the `SPSCByteRingBuffer` during a single frame tick. To
  > guarantee zero dropped inputs regardless of frame rate or CPU hitches,
  > `gp::hal::input::InputSystem` separates continuous hold state (`Held`) from edge-latched
  > transition flags (`PressedThisFrame`, `ReleasedThisFrame`, `RepeatedThisFrame`). `beginFrame()`
  > clears the previous frame's edge latches and zeroes relative motion deltas prior to pumping OS
  > events, while event ingestion latches all intra-frame edges before gameplay `onUpdate()`
  > executes.
- [**ADR-0035**: Scaled Radial 2D Thumbstick Deadzones and Hysteresis-Gated Active Device
  Switching](./ADR-0035.md)
  > Applying independent 1D axial deadzones to analog thumbsticks creates a cardinal
  > "cross-snapping" artifact that degrades 360-degree character and camera movement, while raw
  > analog potentiometer noise causes UI prompts to flicker between Keyboard/Mouse and Gamepad
  > icons. The input system enforces 2D Scaled Radial Deadzones ($\vec{v}_{\text{out}} = \hat{v}
  > \cdot \text{remap}(\Vert{}\vec{v}\Vert{}, dz_{\text{in}}, dz_{\text{out}})$) on dual-axis
  > thumbsticks, 1D axial deadzones on triggers, and requires analog inputs to exceed an intentional
  > actuation threshold before switching the active `InputDeviceType`.
- [**ADR-0036**: Logical Player Slot Mapping and Focus-Loss Input Sanitization](./ADR-0036.md)
  > OS hardware instance IDs (`deviceId`) increment monotonically across USB/Bluetooth reconnects,
  > breaking gameplay systems that index controllers by player number, while losing OS window focus
  > (`WindowAction::FocusLost`) mid-keypress causes the OS to swallow the subsequent key-up message,
  > leaving the engine in a permanent "stuck key" state. `InputSystem` maps dynamic hardware
  > `deviceId` handles onto fixed-capacity logical player slots (`kMaxGamepads = 8`) with automatic
  > reconnect rebinding, and forcefully synthesizes release transitions for all active keys and
  > buttons upon window focus loss or application backgrounding.

### Entity Component System & World Architecture

These records define the data-oriented world simulation model, chunked component memory layouts,
and parallel structural mutation boundaries.

- [**ADR-0063**: Archetype Chunk ECS with Per-Column Change Versions and Deferred Command Buffers](
  ./ADR-0063.md)
  > Establishes `source/runtime/ecs` (`gp::ecs`) as a standalone, zero-RTTI, archetype-chunk Entity
  > Component System backed by 16 KiB pool-allocated Structure-of-Arrays (SoA) chunks,
  > 64-byte-aligned component columns with per-column `ChangeVersion` stamps, cached archetype
  > queries, and thread-local `EntityCommandBuffer` playback for deterministic parallel simulation
  > and O(changed chunks) render synchronization.

### Rendering & GPU Data Architecture

These records establish the data-driven rendering contract, persistent GPU scene representation,
and single-source-of-truth CPU/GPU geometry and texture layouts.

- [**ADR-0064**: Data-Driven Render Scene: Persistent SoA GPU Scene, `RenderView`, and
  Renderer-Owned Resource Handles](./ADR-0064.md)
  > Decouples `runtime/renderer` completely from ECS, gameplay, and asset I/O by establishing a
  > purely data-driven rendering contract: a persistent Structure-of-Arrays (SoA) `RenderScene`
  > with dirty-bitset GPU scatter uploads and 48-byte `VkTransformMatrixKHR`-compatible instance
  > transforms, a per-frame `RenderView` value type, and renderer-owned generational resource
  > handles (`MeshHandle`, `TextureHandle`, `MaterialHandle`) bridged exclusively by
  > `runtime/engine`.
- [**ADR-0066**: Shared GPU Data Layouts (`rendercore`): Split Vertex Streams, Octahedral Tangent
  Frames, and Meshlets](./ADR-0066.md)
  > Introduces `source/runtime/rendercore` (`gp::rendercore`) as the single source of truth for
  > GPU-native data layouts shared across offline cookers, `runtime/renderer`, and HLSL shaders
  > (`RenderCoreLayouts.hlsli`), mandating split Structure-of-Arrays (SoA) vertex streams with
  > programmable vertex pulling, 8-byte octahedral `SNorm16` tangent frames, `UNorm16` scale-biased
  > UVs, 48-byte `PackedTransform3x4` matrices, and 64-vertex / 124-triangle meshlets.
- [**ADR-0068**: Domain Folder Hierarchy for Rendering Modules](./ADR-0068.md)
  > Rendering modules (`rdg`, `rendercore`, `renderer`, engine shaders) organise `public/`, `private/` and `tests/`
  > into the same mirrored domain folders, modelled on `rhi/base`: module-wide headers at the root, one concern per
  > file, no grab-bag folders, at most 25 files per folder and 3 levels deep, so that a file's path alone tells a
  > reader where its declaration, implementation and tests live.
- [**ADR-0069**: Test-Only Module Dependencies and Live Shader Compilation in Renderer GPU Tests](./ADR-0069.md)
  > `gpEnableTests(DEPENDENCIES ...)` links extra modules into a module's test executable only, never into the module
  > itself; `gp-renderer-tests` uses it to link `shaderc/base` and compiles the shipped `source/shaders` HLSL at test
  > time through the same `ShaderCompilerManager` path, mounts and flags as the editor, so GPU tests can no longer
  > drift from the shaders the engine actually runs.

### Asset Pipeline & Offline Cooking

These records define cooked binary containers, asynchronous byte-range streaming, Derived Data
Cache (DDC) keying, and the offline authoring-to-GPU conditioning pipeline.

- [**ADR-0065**: Cooked Asset Container: Typed Chunks, Ranged Streaming, and DDC Keying](
  ./ADR-0065.md)
  > Establishes `source/runtime/asset` (`gp::asset`) as a type-agnostic, byte-oriented asset
  > streaming and container module built around 64-bit VFS-URI `AssetId` hashes, a validated
  > typed-chunk binary container (`AssetBlobHeader` + `AssetBlobChunk`) with per-chunk `zstd`
  > compression and byte-range streaming, deterministic Derived Data Cache (DDC) keying, and a
  > dedicated positional-I/O thread that dispatches decompression onto `gp::thread::JobSystem`
  > workers.
- [**ADR-0067**: Offline Cooking Pipeline: Importers -> `MeshDescription`/`ImageDescription` ->
  Mesh & Texture Cookers (`meshoptimizer`, BC/ASTC)](./ADR-0067.md)
  > Splits offline asset conditioning inside `source/developer/cooker/` into format-specific
  > importers (`gltf`, future `fbx`/`obj`/`blend`) producing canonical intermediate representations
  > (`MeshDescription`, `ImageDescription`) consumed by shared, platform-targeted cookers
  > (`cooker/mesh` on `meshoptimizer` + `MikkTSpace`; `cooker/texture` on AMD `CMP_Core` + ARM
  > `astc-encoder`), writing `AssetBlob` artifacts into a Derived Data Cache (DDC) while keeping
  > shipping runtimes completely free of authoring dependencies.

---
© 2026 Graphical Playground. Built for the next generation of graphics engineers.

![Graphical Playground][gp-footer]

[gp-footer]: https://github.com/GraphicalPlayground/.github/blob/main/assets/misc/gplayd-footer.svg
