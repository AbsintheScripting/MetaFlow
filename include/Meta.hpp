#pragma once
#include <cstddef>
#include <cstdint>
#include <exception>
#include <meta>
#include <type_traits>

namespace Meta
{
	/*
	 * ####################################
	 * type-list carrier
	 * ####################################
	 */

	template <typename... Ts>
	struct CTypeList
	{};

	template <typename...>
	struct CTypeListConcat;

	template <>
	struct CTypeListConcat<>
	{
		using TType = CTypeList<>;
	};

	template <typename... A>
	struct CTypeListConcat<CTypeList<A...>>
	{
		using TType = CTypeList<A...>;
	};

	template <typename... A, typename... B, typename... Rest>
	struct CTypeListConcat<CTypeList<A...>, CTypeList<B...>, Rest...>
		: CTypeListConcat<CTypeList<A..., B...>, Rest...>
	{};

	template <typename... Ls>
	using TConcatTypeList = typename CTypeListConcat<Ls...>::TType;

	template <size_t Idx, typename TypeList>
	struct CTypeListAt;

	template <size_t Idx, typename... Ts>
	struct CTypeListAt<Idx, CTypeList<Ts...>>
	{
		using TType = Ts...[Idx];   // C++26 pack indexing
	};

	template <size_t Idx, typename TypeList>
	using TTypeListAt = typename CTypeListAt<Idx, TypeList>::TType;

	template <size_t Idx, typename TypeList>
	constexpr TTypeListAt<Idx, TypeList> TypeListAt(TypeList)
	{
		return {};
	}

	template <typename... Types>
	consteval size_t TypeListSize(CTypeList<Types...>)
	{
		return sizeof...(Types);
	}

	/*
	 * ####################################
	 * resource definition
	 * ####################################
	 */

	/**
	 * \brief Describes the mode for accessing a resource.
	 */
	enum class EResourceAccessMode
	{
		READ,
		WRITE
	};

	/**
	 * \brief Links the access mode with a given class member, identified by C++26 reflection.
	 *        Declare resource type aliases for a class inside a nested `struct _meta` in the class header.
	 *        Private members are accessible there without any helper.
	 * \tparam Member The reflected member (^^Class::memberName), obtained inside the class body
	 * \tparam Mode Mode of access
	 */
	template <std::meta::info Member, EResourceAccessMode Mode>
	struct CResourceAccess
	{
		static constexpr std::meta::info MEMBER_INFO = Member;
		static constexpr EResourceAccessMode ACCESS_MODE = Mode;

		// Calculates a hash code based on "ClassName::memberName" using FNV-1a (64-bit).
		// See more about FNV-1a: https://en.wikipedia.org/wiki/Fowler%E2%80%93Noll%E2%80%93Vo_hash_function
		static consteval uint64_t ComputeHash()
		{
			constexpr std::string_view cls = std::meta::identifier_of(std::meta::parent_of(Member));
			constexpr std::string_view name = std::meta::identifier_of(Member);
			constexpr uint64_t OFFSET_BASIS = 14695981039346656037ULL;
			constexpr uint64_t PRIME = 1099511628211ULL;
			uint64_t hash = OFFSET_BASIS;
			for (const char c : cls)
			{
				hash ^= static_cast<uint8_t>(c);
				hash *= PRIME;
			}
			hash ^= static_cast<uint8_t>(':');
			hash *= PRIME;
			hash ^= static_cast<uint8_t>(':');
			hash *= PRIME;
			for (const char c : name)
			{
				hash ^= static_cast<uint8_t>(c);
				hash *= PRIME;
			}
			return hash;
		}

		static constexpr uint64_t HASH = ComputeHash();

		static constexpr uint64_t GetHashCode() noexcept
		{
			return HASH;
		}
	};

	// Sentinel for tasks that access no resources
	struct CNoType
	{
		int32_t noResource;
	};

	template <EResourceAccessMode AccessMode>
	struct CNoResource : CResourceAccess<^^CNoType::noResource, AccessMode>
	{};

	/**
	 * \brief Concept to check if we have the structure of CResourceAccess.
	 * \tparam T The type to check
	 */
	template <typename T>
	concept resource_access = requires
	{
		{ T::MEMBER_INFO } -> std::convertible_to<std::meta::info>;
		{ T::ACCESS_MODE } -> std::convertible_to<EResourceAccessMode>;
		{ T::GetHashCode() } -> std::convertible_to<uint64_t>;
	};

	/*
	 * ####################################
	 * resource concepts
	 * ####################################
	 */

	/**
	 * \brief Checks if we have the structure of CMethodResources.
	 * \tparam T The type to check
	 */
	template <typename T>
	concept is_method_resource = requires { typename T::TTypes; };
	/**
	 * \brief Checks if we have a method resource.
	 * \tparam T The type to check
	 */
	template <typename T>
	concept method_resources = is_method_resource<T>;
	/**
	 * \brief Checks if we have the structure of a CMethodResources or CResourceAccess.
	 * \tparam T The type to check
	 */
	template <typename T>
	concept method_or_member_resources = method_resources<T> || resource_access<T>;

	/*
	 * ####################################
	 * filter for unique types
	 * ####################################
	 */

	/**
	 * \brief Holds the list of unique types.
	 *        Can also append the list if the incoming type is unique.
	 * \tparam Ts List of unique types
	 */
	template <typename... Ts>
	struct CFilteredUniqueTypeList
	{
		using TTypes = CTypeList<Ts...>;

		template <typename T>
		static constexpr bool CONTAINS = (std::is_same_v<T, Ts> || ...);

		template <typename T>
		using TAppendIfUnique = std::conditional_t<CONTAINS<T>,
		                                           CFilteredUniqueTypeList<Ts...>,
		                                           CFilteredUniqueTypeList<Ts..., T>>;
	};

	template <typename...>
	struct CUniqueTypeList;

	template <>
	struct CUniqueTypeList<>
	{
		// base type, no Ts left
		using TFilter = CFilteredUniqueTypeList<>;
	};

	template <typename T, typename... Ts>
	struct CUniqueTypeList<T, Ts...>
	{
		// reduce CUniqueTypeList<...> by T and check if T should be appended to CFilteredUniqueTypeList
		using TFilter = typename CUniqueTypeList<Ts...>::TFilter::template TAppendIfUnique<T>;
	};

	/**
	 * \brief Filters out unique types from a given type list.
	 * \tparam Ts List of types
	 */
	template <typename... Ts>
	using TUniqueTypes = typename CUniqueTypeList<Ts...>::TFilter;

	/*
	 * ####################################
	 * filter for access
	 * ####################################
	 */

	/**
	 * \brief Checks if we have already write access on the same resource.
	 * \tparam T The resource with read access
	 * \tparam U To check if it accesses the same resource in write mode
	 */
	template <typename T, typename U>
	concept exist_write_access = resource_access<T> && resource_access<U>
		&& T::MEMBER_INFO == U::MEMBER_INFO
		&& T::ACCESS_MODE == EResourceAccessMode::READ
		&& U::ACCESS_MODE == EResourceAccessMode::WRITE;

	/**
	 * \brief Holds the list of filtered types.
	 *        Can also append the list if the incoming type meets the requirements.
	 * \tparam Filtered List of filtered types
	 */
	template <resource_access... Filtered>
	struct CFilteredResourceTypeList
	{
		using TTypes = CTypeList<Filtered...>;

		template <resource_access T, resource_access... Unfiltered>
		static constexpr bool EXIST_WRITE = (exist_write_access<T, Unfiltered> || ...);
		template <resource_access T>
		static constexpr bool READ = T::ACCESS_MODE == EResourceAccessMode::READ;

		template <resource_access T, resource_access... Unfiltered>
		using TAppendFiltered = std::conditional_t<READ<T> && EXIST_WRITE<T, Unfiltered...>,
		                                           CFilteredResourceTypeList<Filtered...>,
		                                           CFilteredResourceTypeList<T, Filtered...>>;

		static constexpr TTypes GetTypeList()
		{
			return TTypes{};
		}
	};

	template <typename...>
	struct CResourceTypeList;

	template <resource_access... Unfiltered>
	struct CResourceTypeList<CTypeList<Unfiltered...>>
	{
		// base type, no Ts left
		using TFilter = CFilteredResourceTypeList<>;
	};

	template <resource_access... Unfiltered, resource_access T, resource_access... Ts>
	struct CResourceTypeList<CTypeList<Unfiltered...>, T, Ts...>
	{
		// reduce CResourceTypeList<...> by T and check if T should be appended to CFilteredResourceTypeList
		// chain CTypeList<Unfiltered...> through all variations
		using TFilter = typename CResourceTypeList<CTypeList<Unfiltered...>, Ts...>::TFilter
		::template TAppendFiltered<T, Unfiltered...>;
	};

	/**
	 * \brief Filters out types which access the same resource
	 *        by removing the read access and keeping the write access.
	 * \tparam Ts List of resources to check
	 */
	template <resource_access... Ts>
	using TResourceTypes = typename CResourceTypeList<CTypeList<Ts...>, Ts...>::TFilter;

	// helper for failed asserts, compiler prints type T
	template <typename T>
	inline constexpr bool ALWAYS_FALSE = false;

	/*
	 * ####################################
	 * resource definition for a method
	 * ####################################
	 */

	/**
	 * \brief Describes which resources are accessed for a specific method.
	 *        Template parameters are unconstrained to allow forward-declared method resource types,
	 *        which are resolved at a later point.
	 * \tparam Resources List of CMethodResources and CResourceAccess
	 */
	template <typename... Resources>
	struct CMethodResources : TUniqueTypes<Resources...>
	{
		using TTypes = typename TUniqueTypes<Resources...>::TTypes;

		/**
		 * \brief Checks the given Resource and returns CResourceAccess types wrapped in a type list.
		 * \tparam Resource CMethodResources or CResourceAccess
		 * \return CTypeList<Resource> or CTypeList<Resources...>
		 */
		template <typename Resource>
		static constexpr auto GetResource()
		{
			// we have a CResourceAccess type
			if constexpr (resource_access<Resource>)
				return CTypeList<Resource>();
			// we have a CMethodResources type and have to get the resources recursively
			else if constexpr (is_method_resource<Resource>)
				return Resource::GetResources();
			else
				static_assert(ALWAYS_FALSE<Resource>, "Invalid resource type provided");
		}

		/**
		 * \brief Retrieves all resources as resource_access types.
		 *        It may have duplicates and/or read and write access for the same resource listed.
		 * \return CTypeList<Resources...>
		 */
		static constexpr auto GetResources()
		{
			return TConcatTypeList<decltype(GetResource<Resources>())...>{};
		}

		/**
		 * \brief Filters out resources which are not needed for building the execution graph.
		 * \tparam UnfilteredResources resources list from GetResources
		 * \return CFilteredResourceTypeList<FilteredResources...>
		 */
		template <typename... UnfilteredResources>
		static constexpr auto FilterResources(CTypeList<UnfilteredResources...>)
		{
			return TResourceTypes<UnfilteredResources...>();
		}

		/**
		 * \brief Retrieves the filtered resource list for building the execution graph.
		 * \return CTypeList<Resources...>
		 */
		static constexpr auto GetFilteredResources()
		{
			// CFilteredResourceTypeList<Resources...>::TTypes()
			return FilterResources(GetResources()).GetTypeList();
		}
	};

	/**
	 * \brief Holds the list of MethodResources.
	 * \tparam MethodAnnotations List of method resources.
	 */
	template <method_resources... MethodAnnotations>
	struct CMethodResourcesList
	{
		using TMethodResources = CTypeList<MethodAnnotations...>;
	};

	template <typename List, method_resources... MethodAnnotations>
	struct CRegisterMethodResourcesList
	{
		using TList = CMethodResourcesList<MethodAnnotations...>;
	};

	/**
	 * \brief Registers all given resources.
	 * \tparam RegisteredMethodAnnotations List of registered method resources.
	 * \tparam NewMethodAnnotations List of new method resources.
	 */
	template <method_resources... RegisteredMethodAnnotations, method_resources... NewMethodAnnotations>
	struct CRegisterMethodResourcesList<CMethodResourcesList<RegisteredMethodAnnotations...>, NewMethodAnnotations...>
	{
		using TList = CMethodResourcesList<RegisteredMethodAnnotations..., NewMethodAnnotations...>;
	};

	template <typename Registry, method_resources... NewMethodAnnotations>
	using TRegisterResources = typename CRegisterMethodResourcesList<Registry, NewMethodAnnotations...>::TList;

	/**
	 * \brief In case you access no resources in your task (empty type list).
	 */
	struct CNoResources : CMethodResources<CNoResource<EResourceAccessMode::READ>>
	{};

	// GlobalMethodResourcesList initialized with a MethodResourcesList holding the CNoResources sentinel
	using TGlobalMethodResourcesList = CMethodResourcesList<CNoResources>;

	/**
	 * \brief Typelist of all method resources.
	 *
	 * Add more resources via `using TYourLocalList = TRegisterResources<GLOBAL_METHOD_RESOURCE_LIST, Resource1, Resource2, ...>;`
	 * Then #undef GLOBAL_METHOD_RESOURCE_LIST
	 * And #define GLOBAL_METHOD_RESOURCE_LIST TYourLocalList
	 */
	#define GLOBAL_METHOD_RESOURCE_LIST TGlobalMethodResourcesList

	/*
	 * ####################################
	 * annotation extraction
	 * ####################################
	 */

	class CMissingAnnotationError : public std::exception
	{
	public:
		const char* what() const noexcept override
		{
			return "method_resources_type_of: No CMethodResources annotation found on method";
		}
	};

	/**
	 * \brief Searches a method's P3394 annotations for the one whose type is a
	 *        specialization of CMethodResources and returns that type's reflection.
	 *        Safe when other annotations are also present.
	 * \tparam Method Reflected method (^^Class::method)
	 */
	template <std::meta::info Method>
	consteval std::meta::info method_resources_type_of()
	{
		for (const auto& annotation : std::meta::annotations_of(Method))
		{
			const std::meta::info annotationType = std::meta::remove_cv(std::meta::type_of(annotation));
			// template_arguments_of is non-empty only for template specializations;
			// guards against calling template_of on non-template types.
			if (!std::meta::template_arguments_of(annotationType).empty()
				&& std::meta::template_of(annotationType) == ^^CMethodResources)
				return annotationType;
		}
		throw CMissingAnnotationError{};
	}

	/**
	 * \brief Type alias that names the CMethodResources specialisation annotated on Method.
	 * \tparam Method Reflected method (^^Class::method)
	 */
	template <std::meta::info Method>
	using TAnnotation = typename [:method_resources_type_of<Method>():];

	/*
	 * ####################################
	 * helper methods
	 * ####################################
	 */

	template <typename T, typename List>
	struct CListContains;

	template <typename T, typename... Ts>
	struct CListContains<T, CTypeList<Ts...>>
		: std::bool_constant<(std::same_as<T, Ts> || ...)>
	{};

	template <typename T, typename List>
	consteval void CheckExistsInRight()
	{
		if constexpr (!CListContains<T, List>::value)
		{
			static_assert(ALWAYS_FALSE<T>,
			              "Resource exists in left resource list but not in right resource list");
		}
	}

	template <typename T, typename List>
	consteval void CheckExistsInLeft()
	{
		if constexpr (!CListContains<T, List>::value)
		{
			static_assert(ALWAYS_FALSE<T>,
			              "Resource exists in right resource list but not in left resource list");
		}
	}

	template <typename LeftList, typename RightList>
	struct CListSameTypes;

	template <typename... Lefts, typename... Rights>
	struct CListSameTypes<CTypeList<Lefts...>, CTypeList<Rights...>>
	{
		static consteval bool Check()
		{
			(CheckExistsInRight<Lefts, CTypeList<Rights...>>(), ...);
			(CheckExistsInLeft<Rights, CTypeList<Lefts...>>(), ...);

			return true;
		}

		static constexpr bool VALUE = Check();
	};

	/**
	 * \brief Checks if the filtered resources of two CMethodResources specialisations
	 *        are strictly the same (both directions).
	 * \tparam ResourcesLeft Resources of CMethodResources Left
	 * \tparam ResourcesRight Resources of CMethodResources Right
	 */
	template <typename... ResourcesLeft, typename... ResourcesRight>
	consteval bool is_same_method_resources(
		CMethodResources<ResourcesLeft...>,
		CMethodResources<ResourcesRight...>)
	{
		using TLeftList =
			decltype(CMethodResources<ResourcesLeft...>::GetFilteredResources());

		using TRightList =
			decltype(CMethodResources<ResourcesRight...>::GetFilteredResources());

		return CListSameTypes<TLeftList, TRightList>::VALUE;
	}
}
