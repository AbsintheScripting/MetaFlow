#pragma once
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "IMetaThreadPool.h"

namespace Meta
{
	/**
	 * \brief Fixed-size worker pool.
	 *        Threads are spawned in the constructor and live until destruction,
	 *        so per-task cost is a mutex acquire + condition_variable notify.
	 *
	 *        Template parameters:
	 *        - SlotAlignment:  cache-line size used to keep the queue's hot members on their own lines.
	 *                          Defaults to 64, matching x86-64 / aarch64 cache lines.
	 */
	template <size_t SlotAlignment = 64>
	class CMetaThreadPool final : public IMetaThreadPool
	{
		static_assert(SlotAlignment > 0 && (SlotAlignment & (SlotAlignment - 1)) == 0,
		              "SlotAlignment must be a power of two");

	public:
		/**
		 * \brief Spawn `num_workers` threads and ready them to consume from the queue.
		 */
		explicit CMetaThreadPool(const size_t num_workers = std::thread::hardware_concurrency())
			: bStopFlag(false)
		{
			// At least one worker so RunTask always makes forward progress,
			// even on a single-core box or when hardware_concurrency() returns 0 (allowed by the standard).
			const size_t workerCount = num_workers == 0 ? 1 : num_workers;
			threadPool.reserve(workerCount);
			for (size_t workerIdx = 0; workerIdx < workerCount; ++workerIdx)
				threadPool.emplace_back([this]
				{
					WorkerLoop();
				});
		}

		~CMetaThreadPool() override
		{
			{ // CRITICAL SECTION
				std::lock_guard lock(threadPoolMutex);
				bStopFlag.store(true, std::memory_order_release);
			} // END CRITICAL SECTION
			conditionVar.notify_all();
			for (auto& worker : threadPool)
				if (worker.joinable())
					worker.join();
		}

		void RunTask(std::function<void()> task) override
		{
			{ // CRITICAL SECTION
				std::lock_guard lock(threadPoolMutex);
				taskQueue.emplace_back(std::move(task));
			} // END CRITICAL SECTION
			// Wake exactly one parked worker.
			// notify_one issues a single futex_wake, which is the minimum we need to admit one task.
			// Other workers remain parked, so no thundering-herd contention on the queue mutex.
			conditionVar.notify_one();
		}

		[[nodiscard]]
		size_t GetWorkerCount() const noexcept override
		{
			return threadPool.size();
		}

	private:
		void WorkerLoop()
		{
			while (true) // exit condition at taskQueue.empty()
			{
				std::function<void()> task;

				{ // CRITICAL SECTION
					std::unique_lock lock(threadPoolMutex);
					conditionVar.wait(lock,
					                  [this]() -> bool
					                  {
						                  return bStopFlag.load(std::memory_order_acquire) || !taskQueue.empty();
					                  });
					if (taskQueue.empty())
					{
						// Wake-up was a shutdown signal; nothing left to do -> exit loop
						return;
					}
					task = std::move(taskQueue.front());
					taskQueue.pop_front();
				} // END CRITICAL SECTION
				task();
			}
		}

		// Producer/consumer cursors are conceptually the queue head/tail;
		// even with a deque they live next to the mutex and benefit from sharing its cache line layout.
		alignas(SlotAlignment) std::vector<std::thread> threadPool;
		alignas(SlotAlignment) std::deque<std::function<void()>> taskQueue;
		std::mutex threadPoolMutex;
		std::condition_variable conditionVar;
		std::atomic<bool> bStopFlag;
	};
}
