#pragma once

#include "Onyx/Core/Base.h"

#include <cstddef>
#include <type_traits>
#include <utility>

// Completeness of reflected types (Core.md §2.6, C7): reflected types are aggregates, and TypeInfo compares their
// member count with the described fields.
namespace Onyx {

	namespace Detail {

		// False for every T; lets a template body fail to compile only when it is instantiated
		template<typename T>
		inline constexpr bool DependentFalse = false;

		// Declared, never defined: no program ever calls the probe's conversion, so one that would fails to link
		[[noreturn]] void ReportEvaluatedAnyMemberInitializer() noexcept;

		// An initializer that converts to any member type. A member is copy-initialized from it through the conversion
		// function template alone (a constructor of the member type never takes it through a user-defined conversion,
		// [over.best.ics]), so it initializes exactly one member and never triggers brace elision. It is only named in
		// unevaluated operands. The conversion still has a body: a member type with a constexpr converting constructor
		// (std::optional) makes Clang instantiate that constructor, which names the conversion, and a conversion to a
		// type without linkage (a test type in an unnamed namespace) must then be defined in the translation unit.
		template<size_t Index>
		struct AnyMemberInitializer
		{
			template<typename U>
			operator U() const noexcept
			{
				ReportEvaluatedAnyMemberInitializer();
			}
		};

		// True when T{ AnyMemberInitializer<0>{}, ..., AnyMemberInitializer<Count - 1>{} } is valid
		template<typename T, size_t... Indices>
		constexpr bool IsAggregateInitializable(std::index_sequence<Indices...>)
		{
			return requires { T{ AnyMemberInitializer<Indices>{}... }; };
		}

		// True when T still accepts an empty initializer for one more member after Count probed ones: T has a member
		// that the probe could not initialize
		template<typename T, size_t... Indices>
		constexpr bool HasUnprobedMember(std::index_sequence<Indices...>)
		{
			return requires { T{ AnyMemberInitializer<Indices>{}..., {} }; };
		}

		// The first of Count, 2 * Count, 4 * Count, ... for which T rejects that many probed initializers, or the first
		// that reaches Limit. Aggregate initialization accepts every count up to the member count and none above it, so
		// the member count lies below the result and at or above half of it; the probes stay at most twice the member
		// count long, whatever sizeof(T) is.
		template<typename T, size_t Count, size_t Limit>
		constexpr size_t FindAggregateMemberBound()
		{
			// Nested, so a count at or above Limit is never probed
			if constexpr (Count < Limit)
			{
				if constexpr (IsAggregateInitializable<T>(std::make_index_sequence<Count>{}))
					return FindAggregateMemberBound<T, Count * 2, Limit>();
			}
			return Count;
		}

		// The largest Count in [Low, High] for which T accepts Count probed initializers, by binary search
		template<typename T, size_t Low, size_t High>
		constexpr size_t SearchAggregateMemberCount()
		{
			if constexpr (Low == High)
				return Low;
			else
			{
				constexpr size_t Middle = Low + (High - Low + 1) / 2;
				if constexpr (IsAggregateInitializable<T>(std::make_index_sequence<Middle>{}))
					return SearchAggregateMemberCount<T, Middle, High>();
				else
					return SearchAggregateMemberCount<T, Low, Middle - 1>();
			}
		}

	}

	// The number of members of the base-less aggregate T, counted at compile time by probing which
	// brace-initializations T accepts with a value convertible to any type (Boost.PFR's technique, Onyx-written). A
	// type the probe cannot count fails to compile, never silently. Usable in constant expressions; thread-safe.
	template<typename T>
	constexpr size_t CountAggregateMembers()
	{
		static_assert(std::is_class_v<T> && std::is_aggregate_v<T> && !std::is_polymorphic_v<T>,
			"CountAggregateMembers counts the members of a class aggregate (Core.md C7)");
		static_assert(!std::is_const_v<T> && !std::is_volatile_v<T>, "CountAggregateMembers takes an unqualified type");
		// Every member that the probe can initialize occupies at least one byte (reflected members are never
		// bit-fields), so sizeof(T) bounds the count
		constexpr size_t Bound = Detail::FindAggregateMemberBound<T, 1, sizeof(T) + 1>();
		constexpr size_t Count = Detail::SearchAggregateMemberCount<T, Bound / 2, Bound - 1>();
		static_assert(!Detail::HasUnprobedMember<T>(std::make_index_sequence<Count>{}),
			"CountAggregateMembers: a member of T cannot be initialized from the probe, so T cannot be counted");
		return Count;
	}

}
