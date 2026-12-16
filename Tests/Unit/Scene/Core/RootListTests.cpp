#include "oxpch.h"

#include "Onyx/Core/Random.h"
#include "Onyx/Scene/EnTT.h"
#include "Onyx/Scene/Internal/Core/RootList.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace Onyx {

	namespace {

		std::vector<entt::entity> GetRoots(const Utils::RootList& roots)
		{
			const std::span<const entt::entity> span = roots.GetRoots();
			return std::vector<entt::entity>(span.begin(), span.end());
		}

		// An index in [0, size], drawn at the ends half of the time, so the free front grows and shrinks often
		size_t DrawIndex(Random& random, size_t size)
		{
			const double choice = random.Value();
			if (choice < 0.25)
				return 0;
			if (choice < 0.5)
				return size;
			return static_cast<size_t>(random.Integer(0, static_cast<int64_t>(size)));
		}

	}

	TEST_SUITE("Scene")
	{
		TEST_CASE("RootList: inserts and erases anywhere and keeps sibling order like a vector")
		{
			Random random(1234);
			Utils::RootList roots;
			std::vector<entt::entity> expected;
			CHECK(roots.IsEmpty());
			uint32_t nextHandle = 0;
			for (uint32_t operation = 0; operation < 10'000; operation++)
			{
				CAPTURE(operation);
				// Inserts outweigh erasures at first and erasures later, so the list grows past 1,000 roots and
				// empties again
				const double insertShare = operation < 5'000 ? 0.7 : 0.3;
				if (expected.empty() || random.Value() < insertShare)
				{
					const size_t index = DrawIndex(random, expected.size());
					const auto handle = static_cast<entt::entity>(nextHandle++);
					roots.Insert(index, handle);
					expected.insert(expected.begin() + static_cast<std::ptrdiff_t>(index), handle);
				}
				else
				{
					const size_t index = DrawIndex(random, expected.size() - 1);
					roots.Erase(index);
					expected.erase(expected.begin() + static_cast<std::ptrdiff_t>(index));
				}
				REQUIRE(roots.GetSize() == expected.size());
				REQUIRE(GetRoots(roots) == expected);
			}

			// Find gives every root's index, and the size for a handle that is no root
			for (size_t index = 0; index < expected.size(); index++)
				CHECK(roots.Find(expected[index]) == index);
			CHECK(roots.Find(static_cast<entt::entity>(nextHandle)) == roots.GetSize());
		}

		TEST_CASE("RootList: FindSibling scans from both ends and gives the size for an absent sibling")
		{
			constexpr std::array<int, 5> Siblings = { 10, 20, 30, 40, 50 };
			const std::span<const int> siblings(Siblings);
			for (size_t index = 0; index < Siblings.size(); index++)
				CHECK(Utils::FindSibling(siblings, Siblings[index]) == index);
			CHECK(Utils::FindSibling(siblings, 60) == Siblings.size());
			CHECK(Utils::FindSibling(std::span<const int>(), 10) == 0);

			// An index beyond the roots asserts and changes nothing
			Utils::RootList roots;
			roots.Insert(0, static_cast<entt::entity>(1));
			CHECK_THROWS_AS(roots.Erase(1), Testing::AssertionFailure);
			CHECK_THROWS_AS(roots.Insert(2, static_cast<entt::entity>(2)), Testing::AssertionFailure);
			CHECK(roots.GetSize() == 1);
		}
	}

}
