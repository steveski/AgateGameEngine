#include "oxpch.h"

#include "Onyx/Core/Assert.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <cstdint>
#include <string>

namespace Onyx {

	namespace {

		// Halves an even value; the assertion takes part in the constant evaluations below
		constexpr int HalveEven(int value)
		{
			OX_CORE_ASSERT(value % 2 == 0, "{} is odd", value);
			return value / 2;
		}

		// Clamps a non-negative value, asserting without a message
		constexpr int ClampToTen(int value)
		{
			OX_CORE_ASSERT(value >= 0);
			return value < 10 ? value : 10;
		}

		// A passing assertion keeps a constexpr function usable in constant expressions (Core.md §2.1)
		static_assert(HalveEven(8) == 4);
		static_assert(ClampToTen(12) == 10);

		// The last assertion that RecordAssertion received, copied because the views live only during the call
		struct RecordedAssertion
		{
			AssertSource Source = AssertSource::Core;
			std::string Condition = {};
			std::string File = {};
			uint32_t Line = 0;
			std::string Message = {};
			uint32_t Count = 0;
		};

		RecordedAssertion s_RecordedAssertion;

		// A handler that returns, so execution continues after the failed assertion
		void RecordAssertion(const AssertInfo& info)
		{
			s_RecordedAssertion.Source = info.Source;
			s_RecordedAssertion.Condition = info.Condition;
			s_RecordedAssertion.File = info.File;
			s_RecordedAssertion.Line = info.Line;
			s_RecordedAssertion.Message = info.Message;
			++s_RecordedAssertion.Count;
		}

		// Reinstalls the handler that was active at construction, also when a check throws
		class AssertHandlerRestorer
		{
		public:
			explicit AssertHandlerRestorer(AssertHandler handler)
				: m_Handler(handler)
			{}

			~AssertHandlerRestorer() { SetAssertHandler(m_Handler); }

			AssertHandlerRestorer(const AssertHandlerRestorer&) = delete;
			AssertHandlerRestorer& operator=(const AssertHandlerRestorer&) = delete;
		private:
			AssertHandler m_Handler = nullptr;
		};

	}

	TEST_SUITE("Core")
	{
		TEST_CASE("Assert: a failed OX_CORE_ASSERT throws AssertionFailure under the test hook")
		{
			const int count = 3;
			CHECK_THROWS_AS(OX_CORE_ASSERT(count == 4, "Count is {}", count), Testing::AssertionFailure);

			// what() is the default handler's line, "Assertion '<condition>' failed at <file>:<line>[: <message>]",
			// and the source tells the macro families apart (the exact line: the SetAssertHandler case)
			std::string coreText;
			try
			{
				OX_CORE_ASSERT(count == 4, "Count is {}", count);
			}
			catch (const Testing::AssertionFailure& failure)
			{
				coreText = failure.what();
				CHECK(failure.GetSource() == AssertSource::Core);
			}
			CHECK(coreText.starts_with(fmt::format("Assertion 'count == 4' failed at {}:", __FILE__)));
			CHECK(coreText.ends_with(": Count is 3"));

			std::string appText;
			try
			{
				OX_ASSERT(count < 0);
			}
			catch (const Testing::AssertionFailure& failure)
			{
				appText = failure.what();
				CHECK(failure.GetSource() == AssertSource::App);
			}
			const std::string appPrefix = fmt::format("Assertion 'count < 0' failed at {}:", __FILE__);
			REQUIRE(appText.starts_with(appPrefix));
			const std::string appLine = appText.substr(appPrefix.size());
			CHECK(!appLine.empty());
			CHECK(appLine.find_first_not_of("0123456789") == std::string::npos);

			// The message arguments are evaluated only when the assertion fails
			int evaluations = 0;
			const auto countEvaluation = [&evaluations] { return ++evaluations; };
			OX_CORE_ASSERT(count == 3, "Evaluated {} times", countEvaluation());
			CHECK(evaluations == 0);
			CHECK_THROWS_AS(
				OX_CORE_ASSERT(count == 0, "Evaluated {} times", countEvaluation()), Testing::AssertionFailure);
			CHECK(evaluations == 1);
		}

		TEST_CASE("Assert: OX_CORE_ASSERT compiles inside a constexpr function")
		{
			constexpr int Half = HalveEven(10);
			CHECK(Half == 5);
			static_assert(ClampToTen(4) == 4);

			// At run time the same functions report a failed assertion through the handler
			int odd = 7;
			CHECK_THROWS_AS(static_cast<void>(HalveEven(odd)), Testing::AssertionFailure);
			odd = -1;
			CHECK_THROWS_AS(static_cast<void>(ClampToTen(odd)), Testing::AssertionFailure);
		}

		TEST_CASE("Assert: OX_CORE_VERIFY evaluates its condition once")
		{
			int evaluations = 0;
			OX_CORE_VERIFY(++evaluations == 1);
			CHECK(evaluations == 1);
			CHECK_THROWS_AS(
				OX_CORE_VERIFY(++evaluations == 0, "Evaluated {} times", evaluations), Testing::AssertionFailure);
			CHECK(evaluations == 2);
		}

		TEST_CASE("Assert: SetAssertHandler installs a handler and returns the previous one")
		{
			s_RecordedAssertion = {};
			const AssertHandler testHandler = SetAssertHandler(&RecordAssertion);
			const AssertHandlerRestorer restorer(testHandler);
			CHECK(testHandler != nullptr);

			// The recording handler returns, so execution continues after the failed assertion
			const int one = 1;
			OX_ASSERT(one > 2, "One is {}", one);
			const auto assertLine = static_cast<uint32_t>(__LINE__ - 1);
			CHECK(s_RecordedAssertion.Count == 1);
			CHECK(s_RecordedAssertion.Source == AssertSource::App);
			CHECK(s_RecordedAssertion.Condition == "one > 2");
			CHECK(s_RecordedAssertion.File == __FILE__);
			CHECK(s_RecordedAssertion.Line == assertLine);
			CHECK(s_RecordedAssertion.Message == "One is 1");
			OX_CORE_ASSERT(one == 0);
			CHECK(s_RecordedAssertion.Count == 2);
			CHECK(s_RecordedAssertion.Source == AssertSource::Core);
			CHECK(s_RecordedAssertion.Message.empty());

			// nullptr restores the default handler, which differs from both installed ones (the test hook is back
			// before any check runs)
			const AssertHandler recordingHandler = SetAssertHandler(nullptr);
			const AssertHandler defaultHandler = SetAssertHandler(testHandler);
			CHECK(recordingHandler == &RecordAssertion);
			CHECK(defaultHandler != nullptr);
			CHECK(defaultHandler != testHandler);
			CHECK(defaultHandler != &RecordAssertion);
		}
	}

}
