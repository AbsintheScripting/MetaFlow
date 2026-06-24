#include <functional>
#include <iostream>
#include <Meta.hpp>
#include <MetaThreadPool.hpp>
#include <MetaLockFreeThreadPool.hpp>
#include <thread>
#include <vector>

#include "../example/MetaResourceList.h"
#include "../example/MetaTask.hpp"
#include "../example/IFooBar.h"

int main()
{
	/***************
	 * Runtime tests
	 ***************/

	// Create our test objects
	const auto myFoo = std::make_unique<CFoo>(false);
	const auto myBar = std::make_unique<CBar>();
	const auto myFooBar = std::make_unique<CFooBar>();
	const auto myBarFoo = std::make_unique<CBarFoo>();

	using namespace std::chrono;
	using TClock = steady_clock;
	using TTime = time_point<TClock>;
	using TDuration = duration<double, std::milli>;

	// Create some tasks

	// Task A
	// Write accesses: Foo::number
	// Read accesses: Bar::someString
	std::function funA = [&]()
	{
		myFoo->ReadSomeString(*myBar);
	};
	using TTaskA = Meta::CTask<Meta::Foo::MReadSomeString>;
	auto taskA = std::make_shared<TTaskA>(std::move(funA));

	// Task B
	// Write accesses: Bar::someNumber and Bar::someString
	// Read accesses: none
	std::function funB = [&]()
	{
		myBar->Method();
	};
	using TTaskB = Meta::CTask<Meta::Bar::MMethod>;
	auto taskB = std::make_shared<TTaskB>(std::move(funB));

	// Task C
	// Write accesses: Bar::anotherString
	// Read accesses: Bar::someString, IFooBar::fooBarNum
	std::function funC = [&]()
	{
		myBar->SetAnotherString(myBar->someString);
		myBarFoo->VirtualMethod();
	};
	using TTaskC = Meta::CTask<Meta::Bar::MSetAnotherString, Meta::Bar::MPublicReadSomeString>;
	auto taskC = std::make_shared<TTaskC>(std::move(funC));

	// Task D
	// Write accesses: IFooBar::fooBarNum
	// Read accesses: none
	std::function funD = [&]()
	{
		IFooBar* interfaceFooBar = myFooBar.get();
		interfaceFooBar->AbstractMethod();
	};
	using TTaskD = Meta::CTask<Meta::CNoResources>;
	auto taskD = std::make_shared<TTaskD>(std::move(funD));

	// Task E
	// Write accesses: Foo::number, Bar::someNumber, Bar::anotherString, Bar::someString
	// Read accesses: none
	std::function funE = [&]()
	{
		myFoo->MethodA(*myBar);
		myFoo->MethodB(*myBar);
		myFoo->MethodC(*myBar);
	};
	using TTaskE = Meta::CTask<Meta::Foo::MMethodA, Meta::Foo::MMethodB, Meta::Foo::MMethodC>;
	auto taskE = std::make_shared<TTaskE>(std::move(funE));


	// Conflicts:
	//   - taskA and taskB, because funA wants to read Bar::someString while funB tries to write it
	//   - taskB and taskC, because funB writes Bar::someString, taskA and taskC can run in parallel
	//   - taskC and taskD, because taskD writes IFooBar::fooBarNum
	//   - taskE has conflicts with taskA, taskB and taskC, with write access to:
	//       Foo::number, Bar::someNumber, Bar::anotherString, Bar::someString
	// Conflict Matrix:
	//   | A | B | C | D | E |
	// -----------------------
	// A | - | x |   |   | x |
	// -----------------------
	// B | x | - | x |   | x |
	// -----------------------
	// C |   | x | - | x | x |
	// -----------------------
	// D |   |   | x | - |   |
	// -----------------------
	// E | x | x | x |   | - |
	// -----------------------

	// Scenario 1: Mix a lot of A, B and C tasks
	// A and C can run in parallel, B needs to be executed alone
	auto scenarioOne = [&](Meta::IMetaThreadPool& pool) -> void
	{
		std::cout << "\nScenario 1: A, B, C\n";

		// Create task list
		const TTime taskListCreationStart = TClock::now();
		std::vector<std::shared_ptr<Meta::ITask>> tasks;
		for (size_t push = 0; push < 1000; ++push)
		{
			tasks.push_back(taskA);
			tasks.push_back(taskB);
			tasks.push_back(taskC);
		}
		const std::span<const std::shared_ptr<Meta::ITask>> taskListView{tasks};
		const double durTaskList = TDuration(TClock::now() - taskListCreationStart).count();
		std::cout << "Created task list in: " << durTaskList << " ms with " << tasks.size() << " tasks.\n";

		// Build the schedule.
		const TTime buildScheduleStart = TClock::now();
		const auto sched = Meta::CScheduler::Schedule(taskListView);
		const double durSchedule = TDuration(TClock::now() - buildScheduleStart).count();
		std::cout << "Built schedule in: " << durSchedule << " ms\n";

		// Execute the schedule.
		const TTime executeScheduleStart = TClock::now();
		Meta::CScheduler::Execute(pool, sched, taskListView, []
		{
			return true;
		});
		const double durExecute = TDuration(TClock::now() - executeScheduleStart).count();
		std::cout << "Executed tasks in: " << durExecute << " ms\n";

		const double durTotal = TDuration(TClock::now() - taskListCreationStart).count();
		std::cout << "Total: " << durTotal << " ms\n";
	};

	// Scenario 2: Mix all tasks
	// A can run in parallel with C and D
	// B can run in parallel with D
	// C can run in parallel with A
	// D can run in parallel with A, B and E
	// E can run in parallel with D
	auto scenarioTwo = [&](Meta::IMetaThreadPool& pool) -> void
	{
		std::cout << "\nScenario 2: A, B, C, D, E\n";

		// Create task list
		const TTime taskListCreationStart = TClock::now();
		std::vector<std::shared_ptr<Meta::ITask>> tasks;
		for (size_t push = 0; push < 10000; ++push)
		{
			tasks.push_back(taskA);
			tasks.push_back(taskB);
			tasks.push_back(taskC);
			tasks.push_back(taskA);
			tasks.push_back(taskD);
			tasks.push_back(taskA);
			tasks.push_back(taskE);
		}
		const std::span<const std::shared_ptr<Meta::ITask>> taskListView{tasks};
		const double durTaskList = TDuration(TClock::now() - taskListCreationStart).count();
		std::cout << "Created task list in: " << durTaskList << " ms with " << tasks.size() << " tasks.\n";

		// Build the schedule.
		const TTime buildScheduleStart = TClock::now();
		const auto sched = Meta::CScheduler::Schedule(taskListView);
		const double durSchedule = TDuration(TClock::now() - buildScheduleStart).count();
		std::cout << "Built schedule in: " << durSchedule << " ms\n";

		// Execute the schedule.
		const TTime executeScheduleStart = TClock::now();
		Meta::CScheduler::Execute(pool, sched, taskListView, []
		{
			return true;
		});
		const double durExecute = TDuration(TClock::now() - executeScheduleStart).count();
		std::cout << "Executed tasks in: " << durExecute << " ms\n";

		const double durTotal = TDuration(TClock::now() - taskListCreationStart).count();
		std::cout << "Total: " << durTotal << " ms\n";
	};

	// Start the test

	const size_t workerCount = std::thread::hardware_concurrency() / 2;
	// test with mutex thread pool
	{
		std::cout << "\n=== Mutex Thread Pool ===\n";
		const TTime threadPoolCreationStart = TClock::now();
		Meta::CMetaThreadPool pool(workerCount);
		const double durThreadPool = TDuration(TClock::now() - threadPoolCreationStart).count();
		std::cout << "Created Thread pool in " << durThreadPool << " ms";
		std::cout << " with " << pool.GetWorkerCount() << " workers.\n";
		scenarioOne(pool);
		scenarioTwo(pool);
		std::cout << "=========================\n";
	}
	// test with lock free thread pool
	{
		std::cout << "\n=== Lock-free Thread Pool ===\n";
		const TTime threadPoolCreationStart = TClock::now();
		Meta::CMetaLockFreeThreadPool pool(workerCount);
		const double durThreadPool = TDuration(TClock::now() - threadPoolCreationStart).count();
		std::cout << "Created Thread pool in " << durThreadPool << " ms";
		std::cout << " with " << pool.GetWorkerCount() << " workers.\n";
		scenarioOne(pool);
		scenarioTwo(pool);
		std::cout << "=========================\n";
	}

	return 0;
}
