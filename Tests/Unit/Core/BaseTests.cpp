#include "oxpch.h"

#include "Onyx/Core/Base.h"

#include <doctest/doctest.h>

#include <memory>
#include <string>
#include <utility>

namespace Onyx {

	namespace {

		// A value with a two-argument constructor, so the helpers must forward both
		struct Named
		{
			Named(std::string name, int number)
				: Name(std::move(name)), Number(number)
			{}

			std::string Name = {};
			int Number = 0;
		};

	}

	// OX_BIT gives unsigned masks
	static_assert(OX_BIT(0) == 1u);
	static_assert(OX_BIT(4) == 16u);
	static_assert(OX_BIT(31) == 0x80000000u);

	TEST_SUITE("Core")
	{
		TEST_CASE("Base: OX_BIT, OX_CONCAT and the ownership helpers")
		{
			// OX_CONCAT expands __LINE__ before it pastes, so both uses on this line name one variable, value<line>,
			// the way OX_PROFILE_SCOPE names its object
			const int OX_CONCAT(value, __LINE__) = 7, pasted = OX_CONCAT(value, __LINE__);
			CHECK(pasted == 7);

			const Scope<Named> scoped = CreateScope<Named>("Scoped", 1);
			REQUIRE(scoped != nullptr);
			CHECK(scoped->Name == "Scoped");
			CHECK(scoped->Number == 1);

			// Ref shares ownership: the object lives while any owner does
			const Ref<Named> shared = CreateRef<Named>("Shared", 2);
			Ref<Named> secondOwner = shared;
			CHECK(shared.use_count() == 2);
			CHECK(secondOwner->Name == "Shared");
			secondOwner.reset();
			CHECK(shared.use_count() == 1);
			CHECK(shared->Number == 2);
		}
	}

}
