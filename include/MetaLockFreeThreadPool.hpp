#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <semaphore>
#include <thread>
#include <utility>
#include <vector>

#include "IMetaThreadPool.h"

namespace Meta
{
	/**
	 * \brief Fixed-size worker pool
	 *        backed by a lock-free MPMC (Multiple Producer, Multiple Consumer) ring queue and a counting semaphore.
	 *        Workers are spawned in the constructor and live until destruction,
	 *        so per-task cost is an atomic compare-exchange + a semaphore release rather than a clone syscall.
	 *
	 *        Design:
	 *        - Ring of Capacity slots (must be a power of two),
	 *          each protected by a per-slot sequence number in the Vyukov style.
	 *          Producers reserve a slot by CASing `head` - Consumers reserve by CASing `tail`.
	 *        - A `std::counting_semaphore`: producers release one token per RunTask,
	 *                                       parked workers acquire one token to wake.
	 *        - Workers spin briefly before parking on the semaphore so a tight burst of RunTask calls
	 *          (e.g. the scheduler's submission loop) does not pay a futex wake/wait for every task.
	 *          The spin budget is exposed as a constructor parameter.
	 *
	 *        Template parameters:
	 *        - Capacity:       Ring slot count; must be a power of two.
	 *                          Defines the maximum number of tasks that can be queued at once.
	 *                          Defaults to 1024.
	 *        - SlotAlignment:  Cache line size used to keep producer and consumer cursors on separate lines
	 *                          and to pad slots so neighbouring tasks do not share a line.
	 *                          Defaults to 64, matching x86-64 cache lines.
	 *
	 * See: https://pskrgag.github.io/post/mpmc-vuykov/
	 */
	template <size_t Capacity = 1024, size_t SlotAlignment = 64>
	class CMetaLockFreeThreadPool final : public IMetaThreadPool
	{
		static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0,
		              "Capacity must be a power of two");
		static_assert(SlotAlignment > 0 && (SlotAlignment & (SlotAlignment - 1)) == 0,
		              "SlotAlignment must be a power of two");

	public:
		/**
		 * \brief Spawn `num_workers` threads and ready them to consume from the ring.
		 *        `spin_iterations` controls how many yield-spins a worker performs after finding the queue empty
		 *        before it parks on the semaphore.
		 *        Higher values reduce wake/sleep traffic during sustained submissions at the cost of idle CPU.
		 */
		explicit CMetaLockFreeThreadPool(const size_t num_workers = std::thread::hardware_concurrency(),
		                                 const size_t spin_iterations = 64)
			: maxSpinIterations(spin_iterations),
			  taskRing(Capacity),
			  semaphore(0)
		{
			// Seed the per-slot sequence numbers so the first producer at position i finds sequenceNumber == i
			// and the first consumer at position i finds sequenceNumber == i + 1 only after a producer has published.
			// This is the invariant the Vyukov queue relies on for correctness.
			for (size_t slotIdx = 0; slotIdx < Capacity; ++slotIdx)
				taskRing[slotIdx].sequenceNumber.store(slotIdx, std::memory_order_relaxed);

			// At least one worker so RunTask always makes forward progress, even on a single-core box
			// or when hardware_concurrency() returns 0 (allowed by the standard).
			const size_t workerCount = num_workers == 0 ? 1 : num_workers;
			threadPool.reserve(workerCount);
			for (size_t workerIdx = 0; workerIdx < workerCount; ++workerIdx)
				threadPool.emplace_back([this]
				{
					WorkerLoop();
				});
		}

		~CMetaLockFreeThreadPool() override
		{
			bStopFlag.store(true, std::memory_order_release);
			// Release one token per worker so every parked worker observes the stop flag.
			// Workers spinning on the queue see bStopFlag directly without needing a token.
			semaphore.release(static_cast<std::ptrdiff_t>(threadPool.size()));
			for (auto& worker : threadPool)
				if (worker.joinable())
					worker.join();
		}

		void RunTask(std::function<void()> task) override
		{
			// Vyukov MPMC enqueue.
			// We loop trying to claim the slot at the current head:
			//   diff == 0  -> slot is free at this generation, try to CAS head forward
			//   diff < 0   -> ring is full, yield and retry
			//   diff > 0   -> another producer raced past us, reload head and retry
			size_t pos = head.load(std::memory_order_relaxed);
			while (true) // exit condition at diff == 0
			{
				CSlot& slot = taskRing[pos & MASK];
				const size_t sequenceNum = slot.sequenceNumber.load(std::memory_order_acquire);
				const auto diff = static_cast<intptr_t>(sequenceNum) - static_cast<intptr_t>(pos);
				if (diff == 0)
				{
					if (head.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
						break;
				}
				else if (diff < 0)
				{
					// Ring is full: a consumer must drain before we can publish.
					// In the scheduler's submission pattern this branch is unreachable
					// (in-flight count is bounded by worker count + DAG width),
					// but we yield rather than busy-spin in case a custom caller pushes the queue to its limit.
					std::this_thread::yield();
					pos = head.load(std::memory_order_relaxed);
				}
				else
				{
					// another producer raced past us, retry
					pos = head.load(std::memory_order_relaxed);
				}
			}
			CSlot& claimed = taskRing[pos & MASK];
			claimed.task = std::move(task);
			// release: publishes the task to whichever consumer reads sequenceNumber == pos + 1.
			claimed.sequenceNumber.store(pos + 1, std::memory_order_release);
			// One token per submission.
			// Workers spinning on the queue may grab the task before any token is consumed
			// -> the spurious token they later observe causes a single extra TryPop attempt, which is cheap.
			semaphore.release();
		}

		[[nodiscard]]
		size_t GetWorkerCount() const noexcept override
		{
			return threadPool.size();
		}

	private:
		/**
		 * \brief One slot per ring position.
		 *        Padded to SlotAlignment so adjacent slots do not share a cache line;
		 *        otherwise a producer and a consumer working on consecutive positions
		 *        would generate false sharing on the sequenceNumber atomic.
		 */
		struct alignas(SlotAlignment) CSlot
		{
			std::atomic<size_t> sequenceNumber{ 0 };
			std::function<void()> task;
		};

		static constexpr size_t MASK = Capacity - 1;

		/**
		 * \brief Vyukov MPMC dequeue.
		 *        Returns false when the ring is observed empty;
		 *        callers spin or park accordingly.
		 *        On success, moves the task body into `out_task` and advances the slot's sequence number,
		 *        so a future producer can reuse it.
		 */
		bool TryPop(std::function<void()>& out_task)
		{
			size_t pos = tail.load(std::memory_order_relaxed);
			while (true) // exit condition when we found the task or queue is empty
			{
				CSlot& slot = taskRing[pos & MASK];
				const size_t seq = slot.sequenceNumber.load(std::memory_order_acquire);
				const auto diff = static_cast<intptr_t>(seq) - static_cast<intptr_t>(pos + 1);
				if (diff == 0)
				{
					if (tail.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
						break;
				}
				else if (diff < 0)
				{
					// No published task at this position yet: queue is (currently) empty from our perspective.
					// Don't spin here - the worker loop handles that.
					return false;
				}
				else
				{
					pos = tail.load(std::memory_order_relaxed);
				}
			}
			CSlot& claimed = taskRing[pos & MASK];
			out_task = std::move(claimed.task);
			// Free the slot for the producer that wraps around to position pos + Capacity.
			claimed.sequenceNumber.store(pos + Capacity, std::memory_order_release);
			return true;
		}

		void WorkerLoop()
		{
			std::function<void()> task;
			while (!bStopFlag.load(std::memory_order_acquire))
			{
				// Fast path: try to grab work immediately.
				// This is the common case during a submission burst from the scheduler's main thread.
				if (TryPop(task))
				{
					task();
					task = nullptr;
					continue;
				}

				// Spin briefly before parking, using yield() so the OS can hand the CPU to the producer
				// (the scheduler's main thread) between attempts. A tight pause-only spin instead starves the producer,
				// because every core is pinned. After the spin budget, fall through to acquire() and park properly.
				bool bGotTask = false;
				for (size_t spin = 0; spin < maxSpinIterations; ++spin)
				{
					std::this_thread::yield();
					if (TryPop(task))
					{
						bGotTask = true;
						break;
					}
				}
				if (bGotTask)
				{
					task();
					task = nullptr;
					continue;
				}

				// Park on the semaphore until a producer release()s or the pool stops.
				// On wake, the outer while re-checks bStopFlag and we retry TryPop.
				semaphore.acquire();
			}
		}

		// Initialization order matches declaration order
		size_t maxSpinIterations;
		std::vector<CSlot> taskRing;
		alignas(SlotAlignment) std::atomic<size_t> head{ 0 };
		alignas(SlotAlignment) std::atomic<size_t> tail{ 0 };
		std::counting_semaphore<> semaphore;
		std::atomic<bool> bStopFlag{ false };
		std::vector<std::thread> threadPool;
	};
}
