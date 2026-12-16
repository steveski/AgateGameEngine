#include "oxpch.h"

#include "Onyx/Platform/Internal/ASCII.h"

#include <doctest/doctest.h>

#include <string>

namespace Onyx {

	TEST_SUITE("Platform")
	{
		TEST_CASE("IsASCIILetter: exactly the 52 letters A-Z and a-z pass, among all 256 byte values")
		{
			// Every byte value in ascending order; where char is signed, those above 0x7F are negative
			std::string letters;
			for (int value = 0; value < 256; ++value)
			{
				const char character = static_cast<char>(value);
				if (Utils::IsASCIILetter(character))
					letters += character;
			}
			CHECK(letters == "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz");

			// The same at compile time: the neighbours of both ranges and the other characters of a drive path fail
			static_assert(Utils::IsASCIILetter('C') && Utils::IsASCIILetter('z'));
			static_assert(!Utils::IsASCIILetter('@') && !Utils::IsASCIILetter('['));
			static_assert(!Utils::IsASCIILetter('`') && !Utils::IsASCIILetter('{'));
			static_assert(!Utils::IsASCIILetter(':') && !Utils::IsASCIILetter('/') && !Utils::IsASCIILetter('\\'));
		}
	}

}
