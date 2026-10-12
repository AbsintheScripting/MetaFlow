#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <concepts>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <Meta.hpp>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "IMetaThreadPool.hpp"

namespace Meta
{
	/*
	 * ####################################
	 * priority
	 * ####################################
	 */

	using TPriority = int32_t;

	// Named anchors on a free integer axis so callers can introduce their own priority levels
	// (e.g. `constexpr Meta::TPriority Movement = 800;`)
	// without modifying the scheduler.
	struct EPriority
	{
		static constexpr TPriority Lowest = 0;
		static constexpr TPriority Low = 100;
		static constexpr TPriority Normal = 500;
		static constexpr TPriority High = 900;
		static constexpr TPriority Critical = 1000;
	};

	/*
	 * ####################################
	 * conflict primitives
	 * ####################################
	 */

	/**
	 * \brief Two resource accesses conflict if and only if they refer to the same member
	 *        and at least one side writes. Same member with both sides reading is safe
	 *        (concurrent readers are allowed).
	 */
	template <resource_access L, resource_access R>
	consteval bool resources_conflict()
	{
		// MEMBER_INFO is a std::meta::info -- comparing two of them yields true
		// only when they refer to the exact same reflected member declaration.
		// If the members differ, the accesses are unrelated and never conflict.
		if (L::MEMBER_INFO != R::MEMBER_INFO)
			return false;

		// Same member: only a conflict when at least one side intends to write.
		// Two reads can run concurrently, so READ + READ is not a conflict.
		return L::ACCESS_MODE == EResourceAccessMode::WRITE
			|| R::ACCESS_MODE == EResourceAccessMode::WRITE;
	}

	template <typename LeftList, typename RightList>
	struct CAnyPairConflicts;

	template <resource_access... Ls, resource_access... Rs>
	struct CAnyPairConflicts<CTypeList<Ls...>, CTypeList<Rs...>>
	{
		// For a single resource L from the left side, returns true when L conflicts with
		// any resource on the right side. This is a fold over the right-hand pack with logical OR.
		template <resource_access L>
		static consteval bool LHitsAny()
		{
			return (resources_conflict<L, Rs>() || ...);
		}

		// Returns true when ANY pair drawn from the Cartesian product of the
		// left tuple and right tuple conflicts. The structure is a nested OR-fold:
		// for each L in Ls, check whether L hits anything in Rs.
		static consteval bool Value()
		{
			// An empty fold over `|| ...` would produce false,
			// which happens to be the right answer here
			// (an empty resource list cannot conflict with anything),
			// but a fold over an empty pack with non-empty operator behaviour is fragile in some compilers,
			// so make the empty case explicit.
			if constexpr (sizeof...(Ls) == 0 || sizeof...(Rs) == 0)
				return false;
			else
				return (LHitsAny<Ls>() || ...);
		}
	};

	template <typename LeftList, typename RightList>
	consteval bool any_pair_conflicts()
	{
		return CAnyPairConflicts<LeftList, RightList>::Value();
	}

	/**
	 * \brief Two methods conflict if and only if their filtered resource lists share a member
	 *        accessed with at least one write. The CNoResources sentinel touches the opaque
	 *        CNoType::noResource member which no real method references,
	 *        so it trivially conflicts with nothing -- including itself, since two reads do not conflict.
	 */
	template <method_resources Left, method_resources Right>
	consteval bool methods_conflict()
	{
		// GetFilteredResources() returns a CTypeList<CResourceAccess...> with duplicates removed
		// and read-when-write-exists collapsed to write.
		// We compare those two lists for any conflicting pair.
		return any_pair_conflicts<
			decltype(Left::GetFilteredResources()),
			decltype(Right::GetFilteredResources())>();
	}

	#ifndef CONFLICT_MATRIX
	/**
	 * \brief Memoised methods_conflict: each (Left, Right) pair is evaluated once per translation unit.
	 */
	template <method_resources Left, method_resources Right>
	inline constexpr bool METHODS_CONFLICT_V = methods_conflict<Left, Right>();
	#endif

	/*
	 * ################################################
	 * scheduler traits -- precomputed conflict matrix
	 * ################################################
	 */

	template <typename MethodList>
	struct CSchedulerTraits;

	/**
	 * \brief Compile-time conflict matrix over a CMethodResourcesList.
	 *        Use `CSchedulerTraits<GLOBAL_METHOD_RESOURCE_LIST>` against the final registry
	 *        produced by including all `*.meta.h` headers.
	 */
	template <method_resources... Methods>
	struct CSchedulerTraits<CMethodResourcesList<Methods...>>
	{
		static constexpr size_t COUNT = sizeof...(Methods);
		using TBits = std::bitset<COUNT>;

		/**
		 * \brief Returns the position of `Method` in the registry, or COUNT
		 *        when the type is not registered. COUNT acts as a sentinel "not found" value
		 *        so callers can distinguish a real index from a missing one without exceptions.
		 */
		template <typename Method>
		static consteval size_t IndexOf()
		{
			// Linear scan over the parameter pack. `idx` is advanced once per type in the pack
			// via a fold expression; the lambda body runs exactly sizeof...(Methods) times.
			// We capture the first match by gating the assignment on `found == COUNT`
			// so subsequent matches (which should not occur -- types in the registry are unique)
			// do not overwrite the result.
			size_t idx = 0;
			size_t found = COUNT;
			auto step = [&]<typename M>(std::type_identity<M>) -> void
			{
				if (found == COUNT && std::is_same_v<Method, M>)
					found = idx;
				++idx;
			};
			// Fold expression unrolls the loop at compile time:
			// one call per type in the Methods... pack, in declaration order.
			(step(std::type_identity<Methods>{}), ...);
			return found;
		}

		#ifndef CONFLICT_MATRIX
		/**
		 * \brief Single row of the conflict matrix, computed at compile time for one method only (O(N)),
		 *        without instantiating the full O(N^2) matrix (define CONFLICT_MATRIX for the legacy CONFLICT_ROWS).
		 */
		template <typename Method>
		static consteval TBits ConflictRowOf()
		{
			TBits row{};
			size_t bit = 0;
			(row.set(bit++, METHODS_CONFLICT_V<Method, Methods>), ...);
			return row;
		}

		/**
		 * \brief Memoised conflict row: instantiated once per translation unit and method,
		 *        so every CTask<...> sharing an annotation reuses the same constant.
		 */
		template <typename Method>
		static constexpr TBits CONFLICT_ROW_V = ConflictRowOf<Method>();
		#else
		/**
		 * \brief Legacy full conflict matrix, only available when CONFLICT_MATRIX is defined.
		 *        Kept for backward compatibility; prefer CONFLICT_ROW_V (much faster to compile).
		 *        Conflict matrix indexed by registry position.
		 *        Row R has bit B set if and only if method R conflicts with method B.
		 *        The matrix is symmetric (conflict is a symmetric relation)
		 *        and the diagonal reflects self-conflict.
		 *        True for any method that writes to at least one of its own resources.
		 *        Built once at compile time, then used as an O(1) lookup at runtime by the scheduler.
		 */
		static constexpr auto CONFLICT_ROWS = [] -> std::array<TBits, COUNT>
		{
			// One bitset per registered method; default-initialised to all zeros.
			std::array<TBits, COUNT> rows{};

			// Outer iteration: pick a method `M` (the "row" method)
			// and walk every method in the registry to fill that row's bits.
			// We use a stateful lambda + fold to advance `rowIndex` once per outer step.
			size_t rowIndex = 0;
			auto fillRow = [&]<typename M>(std::type_identity<M>) -> void
			{
				// Inner iteration: for each column method in the registry,
				// ask whether (M, column) conflict and set the bit accordingly.
				// `bit++` advances the column index in lockstep with the fold.
				size_t bit = 0;
				(rows[rowIndex].set(bit++, methods_conflict<M, Methods>()), ...);
				++rowIndex;
			};

			// Drive the outer iteration: one call per method in the pack.
			(fillRow(std::type_identity<Methods>{}), ...);
			return rows;
		}();
		#endif
	};

	/*
	 * ####################################
	 * scheduled task / schedule output
	 * ####################################
	 */

	struct CScheduledTask
	{
		size_t inputIndex; // index into the input span
		std::vector<size_t> parents; // indices into the schedule that must finish first
	};

	using TSchedule = std::vector<CScheduledTask>;

	/*
	 * ####################################
	 * scheduler -- generic over pointer-like task handles
	 * ####################################
	 */

	template <typename T>
	concept scheduler_task_ptr = requires(const T& p)
	{
		{ p->GetPriority() } -> std::convertible_to<TPriority>;
		p->GetMethodMask();
		p->GetConflictMask();
		p->DoTask();
	};

	class CScheduler
	{
	public:
		/**
		 * \brief Build a dependency schedule from a queue of task handles.
		 *        Tasks are sorted by priority (descending, stable);
		 *        each task records its DIRECT predecessors, which is the most recent prior task in the schedule
		 *        that touches each method bit in the current task's conflict mask.
		 *
		 *        We do not emit transitive edges. For any method bit B,
		 *        only the most-recent writer of B can be reached "first" by a depending task;
		 *        any older writer of B is already a transitive ancestor of that most-recent writer,
		 *        so an explicit edge to it would be redundant. This keeps parent lists bounded
		 *        by popcount(conflictMask) rather than growing with the schedule,
		 *        and the build itself runs in O(n * count).
		 */
		template <scheduler_task_ptr TaskPtr>
		static TSchedule Schedule(std::span<const TaskPtr> tasks)
		{
			const size_t numTasks = tasks.size();

			TSchedule schedule;
			schedule.reserve(numTasks);
			if (numTasks == 0)
				return schedule;

			// Step 1: build an index permutation that visits the input in priority-descending order.
			// We sort indices instead of moving the task handles so the caller's storage stays untouched
			// and so we can still reference the original positions in CScheduledTask.
			std::vector<size_t> orderedTaskIndices(numTasks);
			for (size_t idx = 0; idx < numTasks; ++idx)
				orderedTaskIndices[idx] = idx;

			// stable_sort preserves submission order between equal-priority tasks.
			// This matters for fairness: two equally critical packets stay in arrival order,
			// which is what the game loop expects.
			std::stable_sort(orderedTaskIndices.begin(), orderedTaskIndices.end(),
			                 [&](size_t lhs, size_t rhs) -> bool
			                 {
				                 return tasks[lhs]->GetPriority() > tasks[rhs]->GetPriority();
			                 });

			// Step 2: per-method-bit "last writer" tracking.
			// count is fixed at compile time as the bitset width; we can read it from any task.
			// Sentinel K_NO_WRITER marks bits that no scheduled task has touched yet.
			constexpr size_t K_NO_WRITER = SIZE_MAX;
			const size_t count = tasks[orderedTaskIndices.front()]->GetMethodMask().size();
			std::vector<size_t> lastWriter(count, K_NO_WRITER);

			// Scratch buffer reused across iterations to avoid reallocation churn.
			std::vector<size_t> parents;

			for (const size_t srcIdx : orderedTaskIndices)
			{
				const auto& taskConflictMask = tasks[srcIdx]->GetConflictMask();
				const auto& taskMethodMask = tasks[srcIdx]->GetMethodMask();

				parents.clear();

				// Collect the most-recent writer for every conflict bit this task carries.
				for (size_t bit = 0; bit < count; ++bit)
				{
					if (!taskConflictMask.test(bit))
						continue;
					const size_t writer = lastWriter[bit];
					if (writer != K_NO_WRITER)
						parents.push_back(writer);
				}

				// A single prior task may be the last writer of multiple bits we conflict on.
				// Sort + unique keeps the parent list minimal.
				std::sort(parents.begin(), parents.end());
				parents.erase(std::unique(parents.begin(), parents.end()), parents.end());

				const size_t newScheduleIndex = schedule.size();
				schedule.push_back(CScheduledTask{srcIdx, parents});

				// Bump lastWriter for every method bit this task writes/owns,
				// so future tasks that conflict on those bits will see us as their parent.
				for (size_t bit = 0; bit < count; ++bit)
					if (taskMethodMask.test(bit))
						lastWriter[bit] = newScheduleIndex;
			}

			return schedule;
		}

		/**
		 * \brief Execute a previously built schedule WITHOUT a thread pool.
		 *        Each task starts on a fresh std::async thread but waits on the futures of its parent tasks
		 *        before invoking DoTask(). Blocks until every task in the schedule has finished.
		 *
		 *        Prefer the pool-driven Execute() overload when the caller already owns a thread pool;
		 *        this overload exists for callers without one and pays thread-creation cost per task.
		 *
		 * \tparam ShouldContinueFn nullary callable returning bool;
		 *                          called inside each worker before executing the task body;
		 *                          lets the caller abort mid-tick.
		 */
		template <scheduler_task_ptr TaskPtr, typename ShouldContinueFn>
		static void ExecuteAsync(const TSchedule& schedule,
		                         std::span<const TaskPtr> tasks,
		                         ShouldContinueFn&& is_running_fn)
		{
			using TFuture = std::future<void>;
			using TFuturePtr = std::shared_ptr<TFuture>;

			// One future slot per scheduled task. We wrap each std::future in a shared_ptr
			// so that worker lambdas can hold a weak_ptr to their parents;
			// the future objects must outlive the lambdas that wait on them,
			// and shared_ptr makes the lifetime explicit.
			std::vector<TFuturePtr> futures(schedule.size());

			for (size_t scheduleIndex = 0; scheduleIndex < schedule.size(); ++scheduleIndex)
			{
				// Unpack: which input task does this slot run,
				// and which already-launched slots must finish before it starts?
				const auto& [taskIndex, parents] = schedule[scheduleIndex];

				// Collect weak_ptrs to the parent futures.
				// Using weak_ptr (not shared_ptr) avoids extending the parent future's lifetime past `futures` itself;
				// we keep the strong ownership in the `futures` vector only, and the lambdas just observe.
				std::vector<std::weak_ptr<TFuture>> parentFutures;
				parentFutures.reserve(parents.size());
				for (const size_t parentIndex : parents)
					parentFutures.emplace_back(futures[parentIndex]);

				// Allocate this slot's future BEFORE launching async,
				// so that any later sibling that lists us as a parent
				// can already observe a valid weak_ptr in `futures[scheduleIndex]`.
				TFuturePtr pFuture = std::make_shared<TFuture>();
				futures[scheduleIndex] = pFuture;

				// Snapshot the task handle for capture;
				// TaskPtr can be a raw pointer or a shared_ptr -- either way it's cheap to copy.
				TaskPtr taskHandle = tasks[taskIndex];

				// Fire the worker.
				// std::launch::async forces a new OS thread (no deferred execution), which we need:
				// deferred execution would only run when the parent waits on the future,
				// and we want true parallelism between non-conflicting tasks.
				*pFuture = std::async(
					std::launch::async,
					[taskHandle, parents = std::move(parentFutures), &is_running_fn]() mutable -> void
					{
						// Cooperative cancellation:
						// if the host (e.g. the game server) has stopped running,
						// abandon the tick without invoking the task body.
						if (!is_running_fn())
							return;

						// Wait on every parent future to finish before we touch any shared resource.
						// Locking a weak_ptr is safe even if the parent has already been destroyed;
						// But the `futures` vector outlives this lambda because we block at the end of Execute.
						for (auto& parentWeakPtr : parents)
							if (const auto parentSharedPtr = parentWeakPtr.lock())
								parentSharedPtr->wait();

						// All parents done -- safe to run the task body.
						taskHandle->DoTask();
					}
				);
			}

			// Tick barrier: do not return until every async worker has finished.
			// The next tick must start from a quiescent state,
			// so the executor's contract is "synchronous from the caller's view".
			for (auto& future : futures)
				if (future)
					future->wait();
		}

		/**
		 * \brief Execute a previously built schedule using an externally-owned thread pool.
		 *        The main thread drives submission in topological order:
		 *        it waits on the completion flag of each task's parents inline,
		 *        then calls pool.RunTask() to submit the task body.
		 *        Worker lambdas themselves never block on dependencies,
		 *        so a fixed-size pool cannot deadlock regardless of DAG width.
		 *
		 *        Completion is tracked with one atomic<bool> per scheduled task,
		 *        allocated as a single contiguous array.
		 *        This replaces the per-task std::future / std::packaged_task pair,
		 *        which required a heap allocation per submission for the shared state.
		 *        atomic<bool>::wait / notify_all uses the same underlying futex primitive as std::future
		 *        but without the per-task allocation.
		 *
		 *        Blocks until every task in the schedule has finished.
		 *        Cooperative cancellation is checked once per task on the main thread before submission (is_running_fn)
		 *        cancelled slots are marked done immediately so dependent children pass through.
		 *
		 * \tparam ShouldContinueFn nullary callable returning bool; lets the caller abort the tick.
		 */
		template <scheduler_task_ptr TaskPtr, typename ShouldContinueFn>
		static void Execute(IMetaThreadPool& pool,
		                    const TSchedule& schedule,
		                    std::span<const TaskPtr> tasks,
		                    ShouldContinueFn&& is_running_fn)
		{
			const size_t scheduleSize = schedule.size();
			if (scheduleSize == 0)
				return;

			// One contiguous allocation for all completion flags,
			// instead of N heap allocations behind N std::future shared states.
			// atomic<bool> is neither movable nor copyable, so std::vector cannot hold it directly;
			// a unique_ptr to a raw array works,
			// because array new value-initialises each element (false) without per-element copy/move.
			const std::unique_ptr<std::atomic<bool>[]> tasksDone(new std::atomic<bool>[scheduleSize]());

			for (size_t scheduleIdx = 0; scheduleIdx < scheduleSize; ++scheduleIdx)
			{
				const auto& [taskIdx, parents] = schedule[scheduleIdx];

				// Block here on every direct parent. Because the schedule is topologically ordered,
				// every parent index is < schedule index and has already had its slot allocated;
				// atomic<bool>::wait(false) returns immediately if the flag is already true.
				for (const size_t parentIdx : parents)
					tasksDone[parentIdx].wait(false, std::memory_order_acquire);

				// Cooperative cancellation: check after parents are done so partial fences hold,
				// but skip the task body and mark this slot done so children can proceed.
				if (!is_running_fn()) [[unlikely]]
				{
					tasksDone[scheduleIdx].store(true, std::memory_order_release);
					tasksDone[scheduleIdx].notify_all();
					continue;
				}

				TaskPtr taskHandle = tasks[taskIdx];
				std::atomic<bool>* doneFlag = &tasksDone[scheduleIdx];
				pool.RunTask([taskHandle, doneFlag]
				{
					taskHandle->DoTask();
					// Publish completion: release the task's side-effects to anyone waiting,
					// then wake every waiter
					doneFlag->store(true, std::memory_order_release);
					doneFlag->notify_all();
				});
			}

			// Tick barrier: do not return until every submitted task has finished.
			// The next tick must start from a quiescent state, matching ExecuteAsync's contract.
			for (size_t scheduleIdx = 0; scheduleIdx < scheduleSize; ++scheduleIdx)
				tasksDone[scheduleIdx].wait(false, std::memory_order_acquire);
		}

		/**
		 * \brief Convenience helper: build then execute using the supplied pool.
		 *        The default isRunning check always returns true.
		 */
		template <scheduler_task_ptr TaskPtr>
		static void OrderAndExecute(IMetaThreadPool& pool, std::span<const TaskPtr> tasks)
		{
			const TSchedule schedule = Schedule<TaskPtr>(tasks);
			Execute<TaskPtr>(pool, schedule, tasks, [] -> bool
			{
				return true;
			});
		}

		/**
		 * \brief Convenience helper: build then execute using the supplied pool.
		 *        The default isRunning check always returns true.
		 */
		template <scheduler_task_ptr TaskPtr>
		static void OrderAndExecuteAsync(std::span<const TaskPtr> tasks)
		{
			const TSchedule schedule = Schedule<TaskPtr>(tasks);
			ExecuteAsync<TaskPtr>(schedule, tasks, [] -> bool
			{
				return true;
			});
		}
	};
}
