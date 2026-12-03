#include "oxpch.h"

#include "Onyx/Core/DebugDrawList.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>
#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cstdint>
#include <limits>

namespace Onyx {

	namespace {

		constexpr glm::vec3 Origin = { 0.0f, 0.0f, 0.0f };
		constexpr glm::vec3 UnitX = { 1.0f, 0.0f, 0.0f };
		constexpr glm::vec4 Red = { 1.0f, 0.0f, 0.0f, 1.0f };
		// (w, x, y, z): no rotation
		glm::quat GetIdentity()
		{
			return { 1.0f, 0.0f, 0.0f, 0.0f };
		}

		size_t GetPrimitiveCount(const DebugDrawList& list)
		{
			return list.GetLines().size() + list.GetBoxes().size() + list.GetSpheres().size();
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("DebugDrawList: duration 0 lives one Advance, while overflow and NaN are dropped and counted")
		{
			const glm::quat identity = GetIdentity();
			DebugDrawList list;
			list.AddLine(Origin, UnitX, Red);
			list.AddBox(Origin, { 0.5f, 1.0f, 2.0f }, identity, Red, 0.05);
			list.AddSphere(UnitX, 0.25f, Red, 0.0, true);
			REQUIRE(list.GetLines().size() == 1);
			CHECK(list.GetLines()[0].From == Origin);
			CHECK(list.GetLines()[0].To == UnitX);
			CHECK(list.GetLines()[0].Color == Red);
			CHECK_FALSE(list.GetLines()[0].XRay);
			REQUIRE(list.GetBoxes().size() == 1);
			CHECK(list.GetBoxes()[0].HalfExtents == glm::vec3(0.5f, 1.0f, 2.0f));
			REQUIRE(list.GetSpheres().size() == 1);
			CHECK(list.GetSpheres()[0].Radius == 0.25f);
			CHECK(list.GetSpheres()[0].XRay);

			// Duration 0 is one rendered frame: the next Advance removes it; longer ones count down in double
			list.Advance(1.0 / 60.0);
			CHECK(list.GetLines().empty());
			CHECK(list.GetSpheres().empty());
			REQUIRE(list.GetBoxes().size() == 1);
			CHECK(list.GetBoxes()[0].RemainingDuration == doctest::Approx(0.05 - 1.0 / 60.0));
			list.Advance(0.02);
			CHECK(list.GetBoxes().size() == 1);
			list.Advance(0.02);
			CHECK(list.GetBoxes().empty());
			CHECK(list.GetDroppedCount() == 0);

			// Input with a NaN is dropped and counted, whichever parameter holds it
			const float nan = std::numeric_limits<float>::quiet_NaN();
			const double nanDuration = std::numeric_limits<double>::quiet_NaN();
			list.AddLine({ nan, 0.0f, 0.0f }, UnitX, Red);
			list.AddLine(Origin, { 0.0f, nan, 0.0f }, Red);
			list.AddLine(Origin, UnitX, { 1.0f, 1.0f, 1.0f, nan });
			list.AddLine(Origin, UnitX, Red, nanDuration);
			list.AddBox({ 0.0f, 0.0f, nan }, UnitX, identity, Red);
			list.AddBox(Origin, { nan, 1.0f, 1.0f }, identity, Red);
			list.AddBox(Origin, UnitX, glm::quat(nan, 0.0f, 0.0f, 0.0f), Red);
			list.AddBox(Origin, UnitX, identity, { nan, 0.0f, 0.0f, 1.0f });
			list.AddBox(Origin, UnitX, identity, Red, nanDuration);
			list.AddSphere({ nan, 0.0f, 0.0f }, 1.0f, Red);
			list.AddSphere(Origin, nan, Red);
			list.AddSphere(Origin, 1.0f, { 0.0f, nan, 0.0f, 1.0f });
			list.AddSphere(Origin, 1.0f, Red, nanDuration);
			CHECK(GetPrimitiveCount(list) == 0);
			CHECK(list.GetDroppedCount() == 13);

			// MaxPrimitives live primitives fit; beyond them every kind is dropped and counted
			list.Clear();
			CHECK(list.GetDroppedCount() == 0);
			for (uint32_t index = 0; index < DebugDrawList::MaxPrimitives - 2; ++index)
				list.AddLine(Origin, UnitX, Red, 1.0);
			list.AddBox(Origin, UnitX, identity, Red, 1.0);
			list.AddSphere(Origin, 1.0f, Red, 1.0);
			CHECK(GetPrimitiveCount(list) == DebugDrawList::MaxPrimitives);
			CHECK(list.GetDroppedCount() == 0);
			list.AddLine(Origin, UnitX, Red, 1.0);
			list.AddBox(Origin, UnitX, identity, Red, 1.0);
			list.AddSphere(Origin, 1.0f, Red, 1.0);
			CHECK(GetPrimitiveCount(list) == DebugDrawList::MaxPrimitives);
			CHECK(list.GetDroppedCount() == 3);

			// Expiry makes room again; the dropped count stays until Clear
			list.Advance(0.5);
			CHECK(GetPrimitiveCount(list) == DebugDrawList::MaxPrimitives);
			list.Advance(0.5);
			CHECK(GetPrimitiveCount(list) == 0);
			list.AddLine(Origin, UnitX, Red);
			CHECK(list.GetLines().size() == 1);
			CHECK(list.GetDroppedCount() == 3);
		}

		TEST_CASE("DebugDrawList: a copy is independent and Advance keeps the order")
		{
			DebugDrawList list;
			list.AddLine(Origin, UnitX, Red, 2.0);
			list.AddLine(UnitX, Origin, Red, 0.0);
			list.AddLine(Origin, { 0.0f, 1.0f, 0.0f }, Red, 3.0, true);
			const DebugDrawList copy = list;
			list.Advance(1.0);
			REQUIRE(list.GetLines().size() == 2);
			CHECK(list.GetLines()[0].RemainingDuration == 1.0);
			CHECK(list.GetLines()[1].RemainingDuration == 2.0);
			CHECK(list.GetLines()[1].XRay);
			CHECK(copy.GetLines().size() == 3);
			CHECK_THROWS_AS(list.Advance(std::numeric_limits<double>::quiet_NaN()), Testing::AssertionFailure);
		}
	}

}
