/**
 * The idea is to construct a simple reflection tool to reflect on
 * resource usage and how they are accessed (read or write mode).
 * It is basically a list of all accessed resources of one routine,
 * including accessed resources of all sub-routines.
 * So when I define a task for a multithreaded system, I only list accessed
 * resources and called functions without the need to manually go into every
 * function to check on used resources.
 */

#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

#include <Meta.hpp>
#include <MetaThreadPool.hpp>

#include "MetaResourceList.h"
#include "MetaTask.hpp"

int main()
{
	/***************
	 * Static tests
	 ***************/
	// check global registered resources
	static_assert(Meta::TypeListSize(Meta::TGlobalResourceList{}) > 0, "The global resource list must be populated");
	// check members via C++26 reflection
	using TMode = Meta::EResourceAccessMode;
	static_assert(
		std::is_same_v<typename [:std::meta::type_of(CFoo::CMeta::TNumber<TMode::READ>::MEMBER_INFO):], int>,
		"CFoo::number must be an int"
	);
	static_assert(
		std::meta::identifier_of(CFoo::CMeta::TNumber<TMode::READ>::MEMBER_INFO) == std::string_view("number"),
		"CFoo::number must retain its reflected name");
	static_assert(
		std::is_same_v<typename [:std::meta::type_of(CBar::CMeta::TSomeNumber<TMode::READ>::MEMBER_INFO):], int>,
		"CBar::someNumber must be an int"
	);
	static_assert(
		std::is_same_v<typename [:std::meta::type_of(CBar::CMeta::TSomeString<TMode::READ>::MEMBER_INFO):],
		               std::string>,
		"CBar::someString must be a std::string"
	);
	static_assert(
		std::is_same_v<typename [:std::meta::type_of(CBar::CMeta::TAnotherString<TMode::READ>::MEMBER_INFO):],
		               std::string>,
		"CBar::anotherString must be a std::string"
	);
	static_assert(
		std::meta::identifier_of(CBar::CMeta::TAnotherString<TMode::READ>::MEMBER_INFO)
		== std::string_view("anotherString"),
		"CBar::anotherString must retain its reflected name"
	);

	// define aliases to check
	using TSomeNumberWrite = CBar::CMeta::TSomeNumber<TMode::WRITE>;
	using TSomeStringRead = CBar::CMeta::TSomeString<TMode::READ>;
	using TSomeStringWrite = CBar::CMeta::TSomeString<TMode::WRITE>;
	using TAnotherStringWrite = CBar::CMeta::TAnotherString<TMode::WRITE>;
	using TSomeMethodResources = Meta::CMethodResources<TSomeNumberWrite, TSomeStringWrite>;
	using TFooBarNumRead = IFooBar::CMeta::TFooBarNum<TMode::READ>;
	using TFooBarNumWrite = IFooBar::CMeta::TFooBarNum<TMode::WRITE>;
	using TBarFooNumRead = CBarFoo::CMeta::TBarFooNum<TMode::READ>;
	using TOtherFooBarNumWrite = CFooBar::CMeta::TOtherFooBarNum<TMode::WRITE>;

	// check TUniqueTypes
	static_assert(std::is_same_v<Meta::TUniqueTypes<TSomeStringRead, TSomeStringRead, TSomeStringWrite>,
	                             // order is inverse, filters out 1x TSomeStringRead
	                             Meta::CFilteredUniqueTypeList<TSomeStringWrite, TSomeStringRead>>,
	              "TUniqueTypes must preserve the expected filtered order");
	// check concept exist_write_access
	static_assert(Meta::exist_write_access<TSomeStringRead, TSomeStringWrite>,
	              "A write access must be detected in the resource pack");
	// check TResourceTypes
	static_assert(std::is_same_v<Meta::TResourceTypes<TSomeStringRead, TSomeStringWrite>,
	                             Meta::CFilteredResourceTypeList<TSomeStringWrite>>,
	              "TResourceTypes must filter out the read-only resource"); // filters out TSomeStringRead
	static_assert(std::is_same_v<Meta::TResourceTypes<TSomeStringWrite, TSomeStringRead>::TTypes, // different order
	                             Meta::CTypeList<TSomeStringWrite>>,
	              "TResourceTypes::TTypes must filter out the read-only resource"); // filters out TSomeStringRead
	static_assert(std::is_same_v<decltype(
		                             Meta::CMethodResources<TSomeStringRead, TSomeStringWrite>
		                             ::GetFilteredResources()
	                             ),
	                             Meta::CTypeList<TSomeStringWrite>>,
	              "GetFilteredResources must remove the read-only duplicate"); // filters out TSomeStringRead
	static_assert(std::is_same_v<decltype(
		                             Meta::CMethodResources<TSomeStringWrite, TSomeStringRead> // different order
		                             ::GetFilteredResources()
	                             ),
	                             Meta::CTypeList<TSomeStringWrite>>,
	              "GetFilteredResources must be order-independent"); // filters out TSomeStringRead
	// check Methods have the right resources
	static_assert(std::is_same_v<decltype(CFoo::CMeta::TMethodA::GetFilteredResources()),
	                             Meta::CTypeList<CFoo::CMeta::TNumber<TMode::WRITE>,
	                                             TSomeNumberWrite,
	                                             TSomeStringRead>>,
	              "MethodA must include its direct and transitive resources");
	static_assert(std::is_same_v<decltype(CFoo::CMeta::TMethodB::GetFilteredResources()),
	                             Meta::CTypeList<TSomeNumberWrite,
	                                             TSomeStringWrite>>,
	              "MethodB must include its transitive resources");
	static_assert(std::is_same_v<decltype(CFoo::CMeta::TMethodC::GetFilteredResources()),
	                             Meta::CTypeList<TSomeNumberWrite,
	                                             TSomeStringWrite,
	                                             TAnotherStringWrite>>,
	              "MethodC must include all nested resources");
	static_assert(std::is_same_v<decltype(IFooBar::CMeta::TAbstractMethod::GetFilteredResources()),
	                             Meta::CTypeList<TBarFooNumRead,
	                                             TFooBarNumWrite>>,
	              "AbstractMethod must combine interface and derived resources");
	static_assert(std::is_same_v<decltype(IFooBar::CMeta::TVirtualMethod::GetFilteredResources()),
	                             Meta::CTypeList<TOtherFooBarNumWrite,
	                                             TFooBarNumRead,
	                                             TFooBarNumRead>>,
	              "VirtualMethod must combine interface and derived resources");
	// check recursion (by mixing a CMethodResources' param pack with a CMethodResources and a CMemberResourceAccess)
	using TRecursiveMethodResources = Meta::CMethodResources<TSomeMethodResources, TSomeStringRead>;
	static_assert(std::is_same_v<decltype(TRecursiveMethodResources::GetResources()),
	                             Meta::CTypeList<TSomeNumberWrite, TSomeStringWrite, TSomeStringRead>>,
	              "GetResources must preserve nested and direct resources");
	static_assert(std::is_same_v<decltype(TRecursiveMethodResources::GetFilteredResources()),
	                             Meta::CTypeList<TSomeNumberWrite, TSomeStringWrite>>,
	              "GetFilteredResources must remove the recursive read duplicate"); // filters out TSomeStringRead

	// Retrieve filtered resources
	// type: Meta::CTypeList<CResourceAccess<^^CBar::someNumber, Meta::EResourceAccessMode::WRITE>,  // TSomeNumberWrite
	//                       CResourceAccess<^^CBar::someString, Meta::EResourceAccessMode::WRITE>>  // TSomeStringWrite
	using TBarMethodResources = decltype(Meta::Bar::MMethod::GetFilteredResources());
	constexpr TBarMethodResources barMethod = Meta::Bar::MMethod::GetFilteredResources();
	static_assert(std::is_same_v<std::decay_t<decltype(barMethod)>,
	                             Meta::CTypeList<TSomeNumberWrite,
	                                             TSomeStringWrite>>,
	              "Bar::MMethod must expose its filtered resources");
	static_assert( // CResourceAccess<^^CBar::someNumber, Meta::EResourceAccessMode::WRITE>
		Meta::TypeListAt<0>(barMethod).ACCESS_MODE == TMode::WRITE,
		"The first Bar::MMethod resource must be writable"
	);
	static_assert( // CResourceAccess<^^CBar::someString, Meta::EResourceAccessMode::WRITE>
		Meta::TypeListAt<1>(barMethod).ACCESS_MODE == TMode::WRITE,
		"The second Bar::MMethod resource must be writable"
	);
	// input types:    Meta::CTypeList<CSomeNumber<EResourceAccessMode::WRITE>,     // TSomeNumberWrite
	//                                 CSomeString<EResourceAccessMode::WRITE>,     // TSomeStringWrite
	//                                 CSomeString<EResourceAccessMode::READ>,      // TSomeStringRead
	//                                 CSomeString<EResourceAccessMode::READ>,      // TSomeStringRead
	//                                 CAnotherString<EResourceAccessMode::WRITE>>  // TAnotherStringWrite
	// ---------------------------------------------------------------------------------------------
	// filtered types: Meta::CTypeList<CSomeNumber<EResourceAccessMode::WRITE>,     // TSomeNumberWrite
	//                                 CSomeString<EResourceAccessMode::WRITE>,     // TSomeStringWrite
	//                                 CAnotherString<EResourceAccessMode::WRITE>>  // TAnotherStringWrite
	using TFooMethodCResources = decltype(Meta::Foo::MMethodC::GetFilteredResources());
	constexpr TFooMethodCResources fooMethodC = Meta::Foo::MMethodC::GetFilteredResources();
	static_assert(std::is_same_v<std::decay_t<decltype(fooMethodC)>,
	                             Meta::CTypeList<TSomeNumberWrite,
	                                             TSomeStringWrite,
	                                             TAnotherStringWrite>>,
	              "Foo::MMethodC must expose its filtered resources");
	static_assert( // CSomeNumber<EResourceAccessMode::WRITE>
		Meta::TypeListAt<0>(fooMethodC).ACCESS_MODE == TMode::WRITE,
		"The first Foo::MMethodC resource must be writable"
	);

	// Use Meta helper method to check resources
	static_assert(
		Meta::is_same_method_resources(CFoo::CMeta::TMethodA{},
		                               Meta::CMethodResources<CFoo::CMeta::TNumber<TMode::WRITE>,
		                                                      TSomeNumberWrite,
		                                                      TSomeStringRead>{}),
		"Resource comparison must match the method annotation"
	);
	// different orders
	static_assert(
		Meta::is_same_method_resources(CFoo::CMeta::TMethodA{},
		                               Meta::CMethodResources<TSomeNumberWrite,
		                                                      CFoo::CMeta::TNumber<TMode::WRITE>,
		                                                      TSomeStringRead>{}),
		"Resource comparison must ignore ordering"
	);
	static_assert(
		Meta::is_same_method_resources(CFoo::CMeta::TMethodA{},
		                               Meta::CMethodResources<TSomeNumberWrite,
		                                                      TSomeStringRead,
		                                                      CFoo::CMeta::TNumber<TMode::WRITE>>{}),
		"Resource comparison must ignore ordering in every position"
	);

	// Check annotations
	using TAnnotationOfFooMethodA = Meta::TAnnotation<^^CFoo::MethodA>;
	using TAnnotationOfFooMethodB = Meta::TAnnotation<^^CFoo::MethodB>;
	using TAnnotationOfFooMethodC = Meta::TAnnotation<^^CFoo::MethodC>;
	using TAnnotationOfFooBarVirtualMethod = Meta::TAnnotation<^^IFooBar::VirtualMethod>;
	static_assert(std::is_same_v<TAnnotationOfFooMethodA, CFoo::CMeta::TMethodA>,
	              "MethodA must expose its resource annotation");
	static_assert(std::is_same_v<TAnnotationOfFooMethodB, CFoo::CMeta::TMethodB>,
	              "MethodB must expose its resource annotation");
	static_assert(std::is_same_v<TAnnotationOfFooMethodC, CFoo::CMeta::TMethodC>,
	              "MethodC must expose its resource annotation");
	static_assert(std::is_same_v<TAnnotationOfFooBarVirtualMethod, IFooBar::CMeta::TVirtualMethod>,
	              "VirtualMethod must expose its resource annotation");

	// Compile-time conflict checks against the example tasks (A/B/C/D/E).
	static_assert(
		Meta::methods_conflict<Meta::Foo::MReadSomeString, Meta::Bar::MMethod>(),
		"Tasks A and B must conflict"
	); // A vs B
	static_assert(
		!Meta::methods_conflict<Meta::Foo::MReadSomeString, Meta::Bar::MSetAnotherString>(),
		"Tasks A and C must not conflict"
	); // A vs C
	static_assert(
		!Meta::methods_conflict<Meta::Bar::MMethod, Meta::Bar::MSetAnotherString>(),
		"Tasks B and C must not conflict"
	); // B vs C
	static_assert(
		!Meta::methods_conflict<Meta::CNoResources, Meta::Foo::MReadSomeString>(),
		"Task D must not conflict with A"
	); // D vs A
	static_assert(
		Meta::methods_conflict<Meta::Foo::MMethodA, Meta::Foo::MReadSomeString>(),
		"Task E must conflict with A"
	); // E (Foo::number) vs A
	static_assert(
		Meta::methods_conflict<Meta::Foo::MMethodA, Meta::Bar::MMethod>(),
		"Task E must conflict with B"
	); // E vs B
	static_assert(
		Meta::methods_conflict<Meta::Foo::MMethodC, Meta::Bar::MSetAnotherString>(),
		"Task E must conflict with C"
	); // E vs C
	// CNoResources never conflicts with anything, including itself
	static_assert(!Meta::methods_conflict<Meta::CNoResources, Meta::CNoResources>(),
	              "A task with no resources must not conflict with itself");
	#ifndef CONFLICT_MATRIX
	// Memoised variants give the same results
	static_assert(
		Meta::METHODS_CONFLICT_V<Meta::Foo::MReadSomeString, Meta::Bar::MMethod>,
		"Memoised conflict must match A vs B"
	); // A vs B
	static_assert(
		!Meta::METHODS_CONFLICT_V<Meta::CNoResources, Meta::Foo::MReadSomeString>,
		"Memoised conflict must match D vs A"
	); // D vs A
	#endif

	/***************
	 * Runtime tests
	 ***************/

	// Create our test objects
	auto pFoo = std::make_unique<CFoo>();
	auto pBar = std::make_unique<CBar>();

	// Create some tasks
	using namespace std::this_thread; // sleep_for, sleep_until
	using namespace std::chrono; // nanoseconds, system_clock, seconds

	const auto sleepDuration = nanoseconds(1000);
	const auto sleepDurationD = seconds(1);
	// Task A
	// Write accesses: Foo::number
	// Read accesses: Bar::someString
	std::function funA = [&]() -> void
	{
		std::cout << "Execute function A\n";
		sleep_for(sleepDuration);
		pFoo->ReadSomeString(*pBar);
		sleep_for(sleepDuration);
		std::cout << "Function A end\n";
	};
	using TTaskA = Meta::CTask<Meta::Foo::MReadSomeString>;
	auto pTaskA = std::make_shared<TTaskA>(std::move(funA));

	// Task B
	// Write accesses: Bar::someNumber and Bar::someString
	// Read accesses: none
	std::function funB = [&]() -> void
	{
		std::cout << "Execute function B\n";
		sleep_for(sleepDuration);
		pBar->Method();
		sleep_for(sleepDuration);
		std::cout << "Function B end\n";
	};
	using TTaskB = Meta::CTask<Meta::Bar::MMethod>;
	auto pTaskB = std::make_shared<TTaskB>(std::move(funB));

	// Task C
	// Write accesses: Bar::anotherString
	// Read accesses: none
	std::function funC = [&]() -> void
	{
		std::cout << "Execute function C\n";
		sleep_for(sleepDuration);
		pBar->SetAnotherString("Test");
		sleep_for(sleepDuration);
		std::cout << "Function C end\n";
	};
	using TTaskC = Meta::CTask<Meta::Bar::MSetAnotherString>;
	auto pTaskC = std::make_shared<TTaskC>(std::move(funC));

	// Task D
	// Write accesses: none
	// Read accesses: none
	std::function funD = [&]() -> void
	{
		std::cout << "Execute function D\n";
		sleep_for(sleepDurationD);
		std::cout << "Function D end\n";
	};
	using TTaskD = Meta::CTask<Meta::CNoResources>;
	auto pTaskD = std::make_shared<TTaskD>(std::move(funD));

	// Task E
	// Write accesses: Foo::number, Bar::someNumber, Bar::anotherString, Bar::someString
	// Read accesses: none
	std::function funE = [&]() -> void
	{
		std::cout << "Execute function E\n";
		sleep_for(sleepDuration);
		pFoo->MethodA(*pBar);
		pFoo->MethodB(*pBar);
		pFoo->MethodC(*pBar);
		sleep_for(sleepDuration);
		std::cout << "Function E end\n";
	};

	using TTaskE = Meta::CTask<Meta::Foo::MMethodA, Meta::Foo::MMethodB, Meta::Foo::MMethodC>;
	auto pTaskE = std::make_shared<TTaskE>(std::move(funE));

	// Add tasks to our task list
	// Conflicts:
	//   - taskA and taskB, because funA wants to read Bar::someString while funB tries to write it
	//   - taskE has conflicts with taskA, taskB and taskC, with write access to:
	//       Foo::number, Bar::someNumber, Bar::anotherString, Bar::someString
	//   - Task D has no conflicts and can run in parallel with all tasks
	std::vector<std::shared_ptr<Meta::ITask>> tasks;
	tasks.push_back(pTaskA);
	tasks.push_back(pTaskB);
	tasks.push_back(pTaskC);
	tasks.push_back(pTaskD);
	tasks.push_back(pTaskE);

	// One pool is shared across every Execute() call in this process.
	// It is owned here in main() and injected into the scheduler by reference
	Meta::CMetaThreadPool pool;

	// Schedule tasks
	// Task A and B execution shall not overlap, since they have a conflicting resource
	// Task E has conflicts with A, B and C
	// Task D has no conflicts and can run in parallel with all tasks
	const std::span<const std::shared_ptr<Meta::ITask>> tasksSpan{ tasks };
	const Meta::TSchedule schedule = Meta::CScheduler::Schedule(tasksSpan);
	// Now execute the schedule
	std::cout << '\n';
	std::cout << "Executing tasks:\n";
	Meta::CScheduler::Execute(pool, schedule, tasksSpan, [] -> bool
	{
		return true;
	});
	// Expected if we start with task A:
	// 1. start A, C, D
	// 2. end A, C
	// 3. start B
	// 4. end B
	// 5. start E
	// 6. end E
	// 7. end D

	/***********************
	 * Priority demonstration
	 ***********************/

	// Pretty-printer for a Meta::TSchedule.
	// For each scheduled position it shows the user-visible label of the task running in that slot,
	// its priority, and the indices of the slots it has to wait for (its parents in the dependency DAG).
	auto printSchedule = [](const char* label,
	                        const Meta::TSchedule& scheduled_tasks,
	                        const std::span<const std::shared_ptr<Meta::ITask>> tasks_span,
	                        const std::vector<const char*>& labels) -> void
	{
		std::cout << '\n' << label << " schedule (priority desc):\n";
		// scheduleIdx walks the output order (already topologically sorted,
		// because the scheduler emits parents before children by construction).
		for (size_t scheduleIdx = 0; scheduleIdx < scheduled_tasks.size(); ++scheduleIdx)
		{
			// taskIndex maps back to the caller's tasks vector;
			// parents are indices into THIS schedule, not the input.
			const auto& [taskIndex, parents] = scheduled_tasks[scheduleIdx];
			std::cout << "  [" << scheduleIdx << "] " << labels[taskIndex]
				<< " (prio=" << tasks_span[taskIndex]->GetPriority() << ")"
				<< " parents={";
			// Comma-separate the parent indices.
			for (size_t parent = 0; parent < parents.size(); ++parent)
			{
				if (parent > 0)
					std::cout << ", ";
				std::cout << parents[parent];
			}
			std::cout << "}\n";
		}
	};

	// Sanity print for the original A/B/C/D/E case. All five tasks share the default (lowest) priority,
	// so the schedule order matches submission order;
	// the interesting part is the parent links derived from the compile-time conflict matrix.
	{
		const std::vector<std::shared_ptr<Meta::ITask>> abcde = { pTaskA, pTaskB, pTaskC, pTaskD, pTaskE };
		const std::vector<const char*> labels = { "A", "B", "C", "D", "E" };
		const std::span<const std::shared_ptr<Meta::ITask>> view{ abcde };
		// Build the schedule once and print it;
		// the actual execution of this case already happened above through Meta::CScheduler.
		const Meta::TSchedule scheduleToPrint = Meta::CScheduler::Schedule(view);
		printSchedule("A/B/C/D/E", scheduleToPrint, view, labels);
	}

	// Scenario 1: two tasks with different priorities AND disjoint resources.
	// The high-priority task touches Bar::anotherString only;
	// the low-priority task touches Bar::someString (read) and Foo::number (write).
	// Since the member sets do not overlap, the bitset conflict check returns false
	// and neither task accumulates a parent in the schedule. The expected outcome is that both tasks
	// launch in parallel even though one is much higher priority;
	// priority controls ORDERING in the schedule, not artificial barriers between unrelated tasks.
	{
		std::cout << "\nScenario 1: non-conflicting low-prio + high-prio -> parents empty\n";

		// Low-priority task: simulates a routine read-only synchronisation.
		// Annotation Meta::Foo::MReadSomeString -> reads Bar::someString, writes Foo::number.
		auto pLowPrio = std::make_shared<Meta::CTask<Meta::Foo::MReadSomeString>>(
			[]
			{
				std::cout << "low-prio (read someString) running\n";
			},
			Meta::EPriority::LOW);

		// High-priority task: simulates "set another string" -- a write to Bar::anotherString and nothing else.
		auto pHighPrio = std::make_shared<Meta::CTask<Meta::Bar::MSetAnotherString>>(
			[]
			{
				std::cout << "high-prio (write anotherString) running\n";
			},
			Meta::EPriority::HIGH);

		// Pack both tasks into a span the scheduler can read.
		// Using a vector of shared_ptr matches what the example app uses elsewhere;
		// the scheduler is templated on the pointer type and works just as well with raw ITask*
		const std::vector<std::shared_ptr<Meta::ITask>> arr = { pLowPrio, pHighPrio };
		const std::vector<const char*> labels = { "low/readSomeString", "high/writeAnotherString" };
		const std::span<const std::shared_ptr<Meta::ITask>> view{ arr };

		// Build the schedule.
		// Internally: stable-sort by priority desc (pHighPrio first because 900 > 100),
		// then for each task scan the already-emitted entries for bitset overlap.
		// There is none here, so both end up with empty parent lists.
		const Meta::TSchedule scheduleScenarioOne = Meta::CScheduler::Schedule(view);
		printSchedule("Scenario 1", scheduleScenarioOne, view, labels);

		// Self-check: the whole point of this scenario is
		// that the low-prio task does NOT accumulate the high-prio task as a parent.
		const bool bOk = scheduleScenarioOne.size() == 2
			&& scheduleScenarioOne[0].parents.empty()
			&& scheduleScenarioOne[1].parents.empty();
		std::cout << "  -> both independent: " << (bOk ? "PASS" : "FAIL") << '\n';

		// Execute the schedule. With empty parent lists, both worker lambdas skip the parent-wait loop
		// and call DoTask() immediately on separate threads. The two "running" lines may print in either order.
		Meta::CScheduler::Execute(pool, scheduleScenarioOne, view, [] -> bool
		{
			return true;
		});
	}

	// Scenario 2: two tasks where the resource sets DO overlap on a member (Bar::someString)
	// and at least one side writes. The high-priority task writes someString; the low-priority task reads it.
	// That's a read-write conflict, so the scheduler must serialise them.
	// Because the high-prio task is sorted first, it ends up at schedule index 0 with no parents,
	// and the low-prio task ends up at index 1 with parents = {0}. This shows how priority and conflict combine:
	// priority breaks the tie about who runs first, conflict tells the scheduler that they cannot overlap.
	{
		std::cout << "\nScenario 2: conflicting low-prio + high-prio -> low waits for high\n";

		// Low-priority task: reads Bar::someString (annotation MReadSomeString).
		auto pLowPrio = std::make_shared<Meta::CTask<Meta::Foo::MReadSomeString>>(
			[]
			{
				std::cout << "low-prio (read someString) running\n";
			},
			Meta::EPriority::LOW);

		// High-priority task: writes Bar::someString (annotation MMethod also writes Bar::someNumber,
		// but only the someString overlap matters here).
		auto pHighPrio = std::make_shared<Meta::CTask<Meta::Bar::MMethod>>(
			[]
			{
				std::cout << "high-prio (write someString) running\n";
			},
			Meta::EPriority::HIGH);

		// Same wiring as Scenario 1; only the resource overlap differs.
		const std::vector<std::shared_ptr<Meta::ITask>> arr = { pLowPrio, pHighPrio };
		const std::vector<const char*> labels = { "low/readSomeString", "high/writeSomeString" };
		const std::span<const std::shared_ptr<Meta::ITask>> view{ arr };
		const Meta::TSchedule scheduleScenarioTwo = Meta::CScheduler::Schedule(view);
		printSchedule("Scenario 2", scheduleScenarioTwo, view, labels);

		// Self-check: high must land at output index 0 (it was sorted first by priority),
		// low at index 1, and low's parent list must contain exactly the high-prio slot (index 0).
		// The high-prio slot itself has no parents because nothing was emitted before it.
		const bool bOk = scheduleScenarioTwo.size() == 2
			&& scheduleScenarioTwo[0].inputIndex == 1
			&& scheduleScenarioTwo[0].parents.empty()
			&& scheduleScenarioTwo[1].inputIndex == 0
			&& scheduleScenarioTwo[1].parents.size() == 1
			&& scheduleScenarioTwo[1].parents[0] == 0;
		std::cout << "  -> high-first, low parent={high}: " << (bOk ? "PASS" : "FAIL") << '\n';

		// Execute. The low-prio worker waits on the high-prio future before calling DoTask(),
		// so the two "running" lines appear in fixed order: high first, then low.
		Meta::CScheduler::Execute(pool, scheduleScenarioTwo, view, [] -> bool
		{
			return true;
		});
	}

	return 0;
}
