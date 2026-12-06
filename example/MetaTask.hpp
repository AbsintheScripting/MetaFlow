#pragma once
#include <any>
#include <functional>
#include <utility>

#include <Meta.hpp>
#include <MetaScheduler.hpp>

#include "MetaResourceList.h"

namespace Meta
{
	// Bitset width is fixed by the finalized GLOBAL_METHOD_RESOURCE_LIST visible at this point.
	// All ITasks across the program use the same width.
	using TSchedulerTraits = CSchedulerTraits<GLOBAL_METHOD_RESOURCE_LIST>;
	using TSchedulerBits = typename TSchedulerTraits::TBits;

	class ITask
	{
	public:
		using TTaskFunction = std::function<void()>;

		ITask() = default;

		explicit ITask(TTaskFunction&& task_function,
		               const TPriority priority = EPriority::LOWEST)
			: function(std::move(task_function)),
			  priority(priority)
		{}

		virtual ~ITask() = default;

		[[nodiscard]]
		virtual size_t GetNumResources() const noexcept = 0;
		[[nodiscard]]
		virtual std::any GetMetaResource(size_t idx) const = 0;
		[[nodiscard]]
		virtual std::any GetMetaResources() const = 0;

		// Bitsets over the global method registry.
		// Bit B is set in METHOD_MASK if and only if this task touches the B-th registered method;
		// bit B is set in CONFLICT_MASK if and only if this task conflicts with the B-th registered method.
		// Both masks are compile-time constants per concrete CTask specialization,
		// so the runtime cost is one virtual call plus a single bitset reference.
		[[nodiscard]]
		virtual const TSchedulerBits& GetMethodMask() const noexcept = 0;
		[[nodiscard]]
		virtual const TSchedulerBits& GetConflictMask() const noexcept = 0;

		[[nodiscard]]
		TPriority GetPriority() const noexcept
		{
			return priority;
		}

		void DoTask() const
		{
			function();
		}

	private:
		TTaskFunction function;
		TPriority priority = EPriority::LOWEST;
	};

	template <method_resources... MethodAnnotations>
	class CTask final : public ITask
	{
	public:
		using TResources = CTypeList<MethodAnnotations...>;
		using TTraits = TSchedulerTraits;
		using TBits = TSchedulerBits;

		// Retrieves the underlying resources of each method annotation,
		// concatenates them to one type list and filters out duplicates.
		static constexpr auto GetFilteredResources();

		// METHOD_MASK: bit B is set if and only if this task touches the B-th registered method.
		// We start from an empty bitset and, for each annotation type the user passed to CTask<...>,
		// look up its registry index and set the matching bit.
		static constexpr TBits METHOD_MASK = []
		{
			TBits methodMask{};
			// For each method annotation, find its registry index and turn on that bit.
			// Order does not matter; bits are independent.
			template for (constexpr auto method_annotation : { ^^MethodAnnotations... })
			{
				using TMethodAnnotation = [:method_annotation:];
				methodMask.set(TTraits::template IndexOf<TMethodAnnotation>());
			}
			return methodMask;
		}();

		// CONFLICT_MASK: bit B is set if and only if this task conflicts with the B-th registered method.
		// By default each of our annotations contributes its memoised conflict row (CONFLICT_ROW_V,
		// computed once per TU, O(N)), so the full O(N^2) matrix is never instantiated.
		// With CONFLICT_MATRIX defined, the legacy CONFLICT_ROWS matrix is used instead.
		// OR-ing those rows gives the union of all methods that conflict with anything we touch.
		static constexpr TBits CONFLICT_MASK = []
		{
			TBits conflictMask{};
			// For each annotation, fetch its conflict row and OR it into the accumulator.
			template for (constexpr auto method_annotation : { ^^MethodAnnotations... })
			{
				using TMethodAnnotation = [:method_annotation:];
				#ifndef CONFLICT_MATRIX
				conflictMask |= TTraits::template CONFLICT_ROW_V<TMethodAnnotation>;
				#else
				conflictMask |= TTraits::CONFLICT_ROWS[TTraits::template IndexOf<TMethodAnnotation>()];
				#endif
			}
			return conflictMask;
		}();

		CTask() = default;

		explicit CTask(TTaskFunction&& task_function,
		               const TPriority priority = EPriority::LOWEST)
			: ITask(std::move(task_function), priority)
		{}

		~CTask() override = default;

		[[nodiscard]]
		size_t GetNumResources() const noexcept override
		{
			return NUM_RESOURCES;
		}

		[[nodiscard]]
		std::any GetMetaResource(const size_t idx) const override
		{
			return GetResourceElementAt(idx, std::make_index_sequence<NUM_RESOURCES>{});
		}

		[[nodiscard]]
		std::any GetMetaResources() const override
		{
			return RESOURCES;
		}

		[[nodiscard]]
		const TBits& GetMethodMask() const noexcept override
		{
			return METHOD_MASK;
		}

		[[nodiscard]]
		const TBits& GetConflictMask() const noexcept override
		{
			return CONFLICT_MASK;
		}

	private:
		static constexpr TResources RESOURCES{};
		static constexpr size_t NUM_RESOURCES = TypeListSize(TResources{});

		// Helper function to get a type-list element by runtime index.
		template <size_t... Idx>
		static std::any GetResourceElementAt(size_t element_index, std::index_sequence<Idx...>);

		// Concatenates all filtered resources into one type list.
		static constexpr auto ConcatAllResources();
		template <method_or_member_resources... Resources>
		static constexpr auto UniqueResources(CTypeList<Resources...>);
		// Filters out duplicates.
		template <method_or_member_resources... UnfilteredResources>
		static constexpr auto FilterResources(CTypeList<UnfilteredResources...>);
	};

	template <method_resources... MethodAnnotations>
	template <size_t... Idx>
	std::any CTask<MethodAnnotations...>::GetResourceElementAt(const size_t element_index, std::index_sequence<Idx...>)
	{
		std::any result{};
		template for (constexpr size_t index : { Idx... })
		{
			if (element_index == index)
				result = Meta::TypeListAt<index>(RESOURCES);
		}
		return result;
	}

	template <method_resources... MethodAnnotations>
	constexpr auto CTask<MethodAnnotations...>::GetFilteredResources()
	{
		return FilterResources(UniqueResources(ConcatAllResources()));
	}

	template <method_resources... MethodAnnotations>
	constexpr auto CTask<MethodAnnotations...>::ConcatAllResources()
	{
		// Each MethodAnnotations::GetFilteredResources() returns a filtered type list.
		return Meta::TConcatTypeList<decltype(MethodAnnotations::GetFilteredResources())...>{};
	}

	template <method_resources... MethodAnnotations>
	template <method_or_member_resources... Resources>
	constexpr auto CTask<MethodAnnotations...>::UniqueResources(CTypeList<Resources...>)
	{
		// CTypeList<Ts...>
		using TUnique = typename TUniqueTypes<Resources...>::TTypes;
		return TUnique{};
	}

	template <method_resources... MethodAnnotations>
	template <method_or_member_resources... UnfilteredResources>
	constexpr auto CTask<MethodAnnotations...>::FilterResources(CTypeList<UnfilteredResources...>)
	{
		using TMethodResources = CMethodResources<UnfilteredResources...>;
		return TMethodResources::GetFilteredResources();
	}
}
