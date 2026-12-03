#include "oxpch.h"

#include "Onyx/Core/Result.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Onyx {

	namespace {

		// One step of a chain: records that it ran, then returns its number or the error "<name> failed"
		Result<int> RunStep(std::vector<std::string>& ranSteps, std::string_view name, int number, bool succeeds)
		{
			ranSteps.emplace_back(name);
			if (!succeeds)
			{
				return Error{ .Code = ErrorCode::ParseError,
					.Message = fmt::format("{} failed", name),
					.Pointer = fmt::format("/{}", name) };
			}
			return number;
		}

		// Three steps chained with OX_TRY
		Result<void> RunSteps(
			std::vector<std::string>& ranSteps, bool firstSucceeds, bool secondSucceeds, bool thirdSucceeds)
		{
			OX_TRY(RunStep(ranSteps, "First", 1, firstSucceeds));
			OX_TRY(RunStep(ranSteps, "Second", 2, secondSucceeds));
			OX_TRY(RunStep(ranSteps, "Third", 3, thirdSucceeds));
			return {};
		}

		// OX_TRY in a function that returns a value: the error converts to Result<std::string>
		Result<std::string> DescribeSteps(std::vector<std::string>& ranSteps, bool succeeds)
		{
			OX_TRY(RunSteps(ranSteps, true, succeeds, true));
			return std::string("All steps ran");
		}

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Result: accessors assert the wrong state")
		{
			Result<int> value = 7;
			CHECK(value.IsOk());
			CHECK(value.GetValue() == 7);
			CHECK_THROWS_AS(value.GetError(), Testing::AssertionFailure);

			Result<std::string> error = Error{ .Code = ErrorCode::NotFound, .Message = "No entity 42" };
			CHECK_FALSE(error.IsOk());
			CHECK(error.GetError().Code == ErrorCode::NotFound);
			CHECK(error.GetError().Message == "No entity 42");
			CHECK_THROWS_AS(error.GetValue(), Testing::AssertionFailure);
			const Result<std::string>& constError = error;
			CHECK_THROWS_AS(constError.GetValue(), Testing::AssertionFailure);
			// The rvalue accessor asserts before it moves anything
			CHECK_THROWS_AS(std::move(error).GetValue(), Testing::AssertionFailure);

			Result<void> success;
			CHECK(success.IsOk());
			CHECK_THROWS_AS(success.GetError(), Testing::AssertionFailure);
			const Result<void> failure = Error{ .Code = ErrorCode::IOError, .Message = "Disk full" };
			CHECK_FALSE(failure.IsOk());
			CHECK(failure.GetError().Code == ErrorCode::IOError);

			// GetValue() && moves the value out, so a move-only value leaves a temporary safely
			Result<Scope<int>> owned = CreateScope<int>(5);
			const Scope<int> taken = std::move(owned).GetValue();
			REQUIRE(taken != nullptr);
			CHECK(*taken == 5);
		}

		TEST_CASE("Result: OX_TRY returns the first error")
		{
			std::vector<std::string> ranSteps;
			const Result<void> failed = RunSteps(ranSteps, true, false, false);
			REQUIRE_FALSE(failed.IsOk());
			CHECK(failed.GetError().Code == ErrorCode::ParseError);
			CHECK(failed.GetError().Message == "Second failed");
			CHECK(failed.GetError().Pointer == "/Second");
			CHECK(ranSteps == std::vector<std::string>{ "First", "Second" });

			ranSteps.clear();
			CHECK(RunSteps(ranSteps, true, true, true).IsOk());
			CHECK(ranSteps == std::vector<std::string>{ "First", "Second", "Third" });

			ranSteps.clear();
			const Result<void> firstFailed = RunSteps(ranSteps, false, false, true);
			REQUIRE_FALSE(firstFailed.IsOk());
			CHECK(firstFailed.GetError().Message == "First failed");
			CHECK(ranSteps == std::vector<std::string>{ "First" });

			// The error crosses functions of other value types unchanged
			ranSteps.clear();
			const Result<std::string> described = DescribeSteps(ranSteps, false);
			REQUIRE_FALSE(described.IsOk());
			CHECK(described.GetError().Message == "Second failed");
			ranSteps.clear();
			const Result<std::string> allRan = DescribeSteps(ranSteps, true);
			REQUIRE(allRan.IsOk());
			CHECK(allRan.GetValue() == "All steps ran");
		}
	}

}
