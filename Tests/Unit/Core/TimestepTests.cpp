#include "oxpch.h"

#include "Onyx/Core/Timestep.h"

#include <doctest/doctest.h>

namespace Onyx {

	TEST_SUITE("Core")
	{
		TEST_CASE("Timestep: seconds convert to milliseconds and to float")
		{
			static_assert(Timestep(0.5f).GetMilliseconds() == 500.0f);
			static_assert(Timestep().GetSeconds() == 0.0f);

			const Timestep step = 0.25f;
			CHECK(step.GetSeconds() == 0.25f);
			CHECK(step.GetMilliseconds() == 250.0f);
			const float seconds = step;
			CHECK(seconds == 0.25f);
			CHECK(step * 4.0f == 1.0f);
		}
	}

}
