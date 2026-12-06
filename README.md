# MetaFlow
[![C++26](https://img.shields.io/badge/dialect-C%2B%2B26-blue)](https://en.cppreference.com/w/cpp/26)
[![License](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

### A Compile-Time Resource Management System for Task Scheduling and Parallel Execution

MetaFlow is a header-only C++26 library with three integrated components:
a compile-time resource annotation system, a conflict-aware task scheduler,
and a lock-free thread pool — everything you need to run parallel work safely without locks.  
You annotate read/write access on class members,
and C++26 reflection turns those annotations into compile-time conflict rows —
every method-vs-method relationship a task needs is resolved once at build time as a `constexpr std::bitset<N>`.
At runtime the scheduler uses it to build a per-tick dependency list in O(n * count) bitset operations,
where **n** is the number of tasks in the tick and **count** is the total number of registered methods —
fixed at compile time as the bitset width.
Your multi-threaded system doesn't need locks and executes tasks safely in parallel without conflicts.  
A complete example combining everything is available in the [examples](example/) folder.

## Overview

In a multi-threaded system, a resource collision occurs
when multiple threads attempt to write the same resource simultaneously,
or one thread is writing while another is trying to read it.
To solve this problem, you can use mutexes, atomics,
or a more sophisticated lock-free system that orders and schedules tasks to prevent collisions.
This project provides the tools to distinguish between read and write access to resources,
and a scheduler that turns that information into a parent-child dependency schedule at runtime,
allowing your tasks to execute safely and as parallel as their resource sets allow.

## Core Functionality

The core functionality of this project is to provide a mechanism for identifying
and managing resource access in a multi-threaded environment.
This involves:
- **Declaring resources of a class:**
    The `Meta.hpp` file provides helper structs for efficiently declaring members
    and methods for use in your multi-threaded system.
- **Resource Access Modes:**
    When declaring methods, you specify the accessed resources as either read or write mode.
    Later, when declaring accessed resources for your task, you only need to specify the called methods,
    and the resources will be filtered out.
- **Compile-time conflict matrix:**
    Once methods are registered into a global list (`GLOBAL_METHOD_RESOURCE_LIST`),
    `Meta::CSchedulerTraits` precomputes the full NxN method-vs-method conflict matrix
    as a `constexpr std::array<std::bitset<N>, N>`, so every conflict relation is resolved at compile-time.
- **Priority-aware dependency scheduling:**
    `Meta::CScheduler` consumes the precomputed matrix and turns a per-tick task queue into a list of tasks
    with explicit predecessor indices, in O(n * count) bitset operations.
    Priority controls ordering between tasks but never introduces artificial barriers between non-conflicting tasks.

## Example

Let's say we have two classes, `CFoo` and `CBar`, used in a multi-threaded task system
where the scheduler orders tasks to prevent resource collision.

`CFoo.h`:
```cpp
class CFoo
{
    std::string someString;
public:
    int someNumber = 0;

    void Method()
    {
        someNumber = 1;      // write access someNumber
        someString = "Test"; // write access someString
    }
};
```

`CBar.h`:
```cpp
class CBar
{
public:
    void MethodCallingMethod(CFoo& foo)
    {
        foo.Method();                                  // inherit resources from CFoo::Method
        std::cout << "Foo number: " << foo.someNumber; // read access to public someNumber
    }
};
```

### 1. Declaring resources

For each class we declare the meta-information that we use later when declaring the accessed resources in our tasks.
Resource templates spell out read/write mode; method aliases compose them and (optionally) other method aliases.

`CFoo.h`:
```cpp
class CFoo
{
    std::string someString; // CMeta::TSomeString
public:
    int someNumber = 0; // CMeta::TSomeNumber

    struct CMeta
    {
        using TMode = Meta::EResourceAccessMode;
        // Resource definitions
        template <TMode Mode>
        using TSomeString = Meta::CResourceAccess<^^CFoo::someString, Mode>;
        template <TMode Mode>
        using TSomeNumber = Meta::CResourceAccess<^^CFoo::someNumber, Mode>;
        // Method definitions
        using TMethod = Meta::CMethodResources<TSomeNumber<TMode::WRITE>,
                                               TSomeString<TMode::WRITE>>;
    };

    [[=CMeta::TMethod{}]] // Annotated Meta::CMethodResource
    void Method()
    {
        someNumber = 1;      // write access someNumber
        someString = "Test"; // write access someString
    }
};
```

`CBar.h`:
```cpp
class CBar
{
public:
    struct CMeta
    {
        using TMode = Meta::EResourceAccessMode;
        // Method definitions
        using TMethodCallingMethod = Meta::CMethodResources<CFoo::CMeta::TMethod,
                                                            CFoo::CMeta::TSomeNumber<TMode::READ>>;
    };

    [[=CMeta::TMethodCallingMethod{}]] // Annotated Meta::CMethodResource
    void MethodCallingMethod(CFoo& foo)
    {
        foo.Method();                                  // inherit resources from CFoo::Method
        std::cout << "Foo number: " << foo.someNumber; // read access to public someNumber
    }
};
```

### 2. Registering methods in the global registry

Each class header gets a companion `*.meta.h` that wraps every annotated method in a named struct
and appends them to the global method registry.
The scheduler walks this registry at compile time to build the conflict rows.
And it is also useful to resolve circular dependencies between headers.

`CFoo.meta.h`:
```cpp
#pragma once
#include <Meta.hpp>
#include "CFoo.h"

namespace Meta::Foo
{
    struct MMethod : CFoo::CMeta::TMethod {};
}

namespace Meta
{
    using TFooResourcesList = TRegisterResources<GLOBAL_METHOD_RESOURCE_LIST, Foo::MMethod>;
    #undef  GLOBAL_METHOD_RESOURCE_LIST
    #define GLOBAL_METHOD_RESOURCE_LIST TFooResourcesList
}
```

A small `MetaResourceList.h` then includes every `*.meta.h` so that after that include the macro
`GLOBAL_METHOD_RESOURCE_LIST` resolves to the complete list of registered methods.

### 3. Defining tasks

Wrap a callable in `CTask<...>`, listing the method-resource annotations the callable will exercise.
The annotations decide the task's bitset masks (`METHOD_MASK`, `CONFLICT_MASK`),
which are filled at compile time from the memoised conflict rows of the global registry.
Tasks can take an optional priority, the default is `Meta::CPriority::LOWEST`.

```cpp
#include "MetaResourceList.h"
#include "MetaTask.hpp"

// Task A: high priority, will read+write everything Foo::Method touches.
auto pTaskA = std::make_shared<CTask<Meta::Foo::MMethod>>(
    [&]{ myFoo.Method(); },
    Meta::CPriority::HIGH
);

// Task B: default priority, reads CFoo::someNumber and calls CFoo::Method through CBar.
auto pTaskB = std::make_shared<CTask<Meta::Bar::MMethodCallingMethod>>(
    [&]{ myBar.MethodCallingMethod(myFoo); }
);
```

Priority is a plain `int32_t` axis (`Meta::TPriority`);
the `Meta::EPriority` struct exposes named anchors (`LOWEST`, `LOW`, `NORMAL`, `HIGH`, `CRITICAL`),
and callers are free to add their own constants in between without modifying the scheduler.

### 4. Running the scheduler

Feed a span of task handles into `Meta::CScheduler::Schedule` to obtain a `Meta::TSchedule`,
a vector where each entry names a task and the indices of the previously-scheduled entries it must wait for.
Pass the same span and the schedule into `Meta::CScheduler::ExecuteAsync` to run everything with `std::async`.
Workers block on their parent futures and `Execute` blocks until the whole tick is done,
so a normal game loop just calls it once per tick.  
And if you care about performance, you can use a thread pool which implements the `Meta::IMetaThreadPool` interface.
MetaFlow comes with two thread pool implementations: `Meta::CMetaLockFreeThreadPool` and `Meta::CMetaThreadPool`.
You can see a comparison of the two in the next chapter.

```cpp
#include <MetaScheduler.hpp>

std::vector<std::shared_ptr<Meta::ITask>> tasks = { pTaskA, pTaskB };
std::span<const std::shared_ptr<Meta::ITask>> view{tasks};

const size_t workerCount = std::thread::hardware_concurrency();
Meta::CMetaLockFreeThreadPool pool(workerCount);

// Phase 1: build the dependency schedule (O(n * count) with count = number of registered methods).
const Meta::TSchedule schedule = Meta::CScheduler::Schedule(view);

// Phase 2: execute. The last argument is a `should-continue?` predicate
// that the workers re-check before invoking the task body, useful for graceful shutdown.
Meta::CScheduler::Execute(pool, schedule, view, []{ return true; });
```

For one-shot use, `Meta::CScheduler::OrderAndExecute(view)` performs both phases in a single call.

The scheduler is templated on the handle type (`scheduler_task_ptr` concept),
so anything with `GetPriority()`, `GetMethodMask()`, `GetConflictMask()` and `DoTask()` works,
like a raw `Meta::ITask*`, `std::shared_ptr<Meta::ITask>`,
or your own packet wrapper that forwards those calls to an embedded task.

### Conflict rows vs. the full conflict matrix

By default, MetaFlow computes conflicts lazily and memoised:

- `Meta::METHODS_CONFLICT_V<L, R>` evaluates each method pair at most once per translation unit.
- `CSchedulerTraits<...>::CONFLICT_ROW_V<M>` builds only the conflict row of method `M` (O(N)),
  and only for methods actually used in a `CTask<...>`.

The full NxN matrix `CSchedulerTraits<...>::CONFLICT_ROWS` (`std::array<std::bitset<N>, N>`) is not built.
In a real project this cut compile time by about **52%**.

For backward compatibility, the old matrix is still available. Define `CONFLICT_MATRIX` before including MetaFlow
(for example `target_compile_definitions(my_target PRIVATE CONFLICT_MATRIX)`) to get `CONFLICT_ROWS`
back instead of `METHODS_CONFLICT_V` / `CONFLICT_ROW_V`.
The two modes are exclusive: the macro selects one or the other.

See the [example](example/) folder for a fuller, multi-task scenario including priority demonstrations.

## Thread Pool

Task execution runs through an integrated thread pool (`Meta::IMetaThreadPool`) that ships with MetaFlow 
— it is part of the core library, not an external dependency.
The scheduler submits resolved subtasks to the pool,
where a fixed set of worker threads picks up work from an internal queue
and re-checks a shutdown predicate before each task.

Two implementations are provided:
- **`MetaThreadPool`** (mutex-based) — simple and predictable; good default.
- **`MetaLockFreeThreadPool`** (lock-free ring buffer, MPMC)
  — lower latency for large batches of small tasks under contention.

Benchmark results against **16 workers**, Release build (`g++-16`, `-O3 -march=native`):

| Scenario                          | Mutex Pool |               Lock-Free Pool |
|-----------------------------------|-----------:|-----------------------------:|
| 3,000 tasks (A,B,C) — total time  |   ~8.19 ms |  **~1.73 ms** (~4.7× faster) |
| 70,000 tasks (A–E) — total time   | ~166.55 ms | **~42.59 ms** (~3.9× faster) |

The lock-free pool shines in high-throughput scenarios by eliminating mutex contention on the task queue;
the mutex pool remains a solid choice when simplicity and predictability matter more than raw latency.

## Annotations
This project uses my open-source [C++ code style](https://gist.github.com/AbsintheScripting/4f2be73c91fc49fc6bc2cefbb2a52895).
