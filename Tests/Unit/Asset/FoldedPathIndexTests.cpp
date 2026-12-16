#include "oxpch.h"

#include "Onyx/Asset/Internal/FoldedPathIndex.h"
#include "Onyx/Core/Result.h"
#include "Onyx/Platform/FileSystem.h"
#include "Support/Testing.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Onyx {

	namespace {

		// Paths whose spellings fold alike in ASCII, Latin-1, Greek and Cyrillic, beside letters that never fold (×
		// and ÷, ß, ς), each directory also as a file of its own, and "A.png" both as a file and as a directory
		std::vector<std::string> MakeCorpus()
		{
			constexpr std::string_view Roots[] = { "Assets", "assets", "ASSETS" };
			constexpr std::string_view Directories[] = { "", "Textures", "textures", "TEXTURES", "Château", "CHÂTEAU",
				"Ωmega", "ωmega", "Ёлка", "ёлка", "×", "÷", "A.png" };
			constexpr std::string_view Files[] = { "A.png", "a.png", "A.PNG", "B.png", "Σ.lua", "σ.lua", "ς.lua",
				"ß.lua", "Þ.lua", "þ.lua" };
			std::vector<std::string> corpus;
			for (const std::string_view root : Roots)
			{
				for (const std::string_view directory : Directories)
				{
					std::string base(root);
					if (!directory.empty())
					{
						base += '/';
						base += directory;
						corpus.push_back(base);
					}
					for (const std::string_view file : Files)
						corpus.push_back(base + "/" + std::string(file));
				}
			}
			return corpus;
		}

		// What FoldedPathIndex::CheckInsert must decide for path beside the paths held: what ProjectPathSet decides,
		// plus the rule that it leaves to its callers, that no path is a directory of another byte for byte. Never
		// throws, so a CHECK may call it.
		bool IsInsertable(const ProjectPathSet& set, const std::vector<std::string>& held, std::string_view path)
		{
			ProjectPathSet probe = set;
			if (!probe.Insert(path).IsOk())
				return false;
			const std::string directory = std::string(path) + "/";
			return std::none_of(held.begin(), held.end(), [&](const std::string& other) {
				return other.starts_with(directory) || path.starts_with(other + "/");
			});
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("FoldedPathIndex: CheckInsert decides as ProjectPathSet, and no path is a directory of another")
		{
			const std::vector<std::string> corpus = MakeCorpus();
			for (const std::string& path : corpus)
			{
				CAPTURE(path);
				REQUIRE(ValidateProjectPath(path).IsOk());
			}

			// A fixed permutation mixes the spellings: 37 is coprime to the corpus size
			REQUIRE(std::gcd(corpus.size(), size_t{ 37 }) == 1);
			Utils::FoldedPathIndex index;
			ProjectPathSet set;
			std::vector<std::string> held;
			size_t refusals = 0;
			for (size_t step = 0; step < corpus.size(); ++step)
			{
				const std::string& path = corpus[(step * 37) % corpus.size()];
				CAPTURE(path);
				const bool isInsertable = IsInsertable(set, held, path);
				const Result<void> checked = index.CheckInsert(path);
				CHECK(checked.IsOk() == isInsertable);
				if (!checked.IsOk())
				{
					++refusals;
					CHECK(checked.GetError().Code == ErrorCode::Conflict);
					CHECK_FALSE(checked.GetError().Hint.empty());
					continue;
				}
				if (!isInsertable)
					continue;
				index.Insert(path);
				REQUIRE(set.Insert(path).IsOk());
				held.push_back(path);
			}
			// Both outcomes occur often: the corpus is mostly other spellings of a few paths
			CHECK(held.size() >= 10);
			CHECK(refusals >= 100);

			// Erase frees a path and the directories that no other path needs: with every second path erased, the
			// index decides as a set of the rest
			std::vector<std::string> kept;
			for (size_t position = 0; position < held.size(); ++position)
			{
				if (position % 2 == 0)
					index.Erase(held[position]);
				else
					kept.push_back(held[position]);
			}
			ProjectPathSet keptSet;
			for (const std::string& path : kept)
				REQUIRE(keptSet.Insert(path).IsOk());
			for (const std::string& path : corpus)
			{
				CAPTURE(path);
				CHECK(index.CheckInsert(path).IsOk() == IsInsertable(keptSet, kept, path));
			}
		}

		TEST_CASE("FoldedPathIndex: refusals name both spellings, and FindEquivalent answers only for another spelling")
		{
			Utils::FoldedPathIndex index;
			index.Insert("Assets/Textures/A.png");
			index.Insert("Assets/Château.lua");

			const Result<void> folded = index.CheckInsert("Assets/textures/a.PNG");
			REQUIRE_FALSE(folded.IsOk());
			CHECK(folded.GetError().Code == ErrorCode::Conflict);
			CHECK(folded.GetError().Message.find("'Assets/textures/a.PNG'") != std::string::npos);
			CHECK(folded.GetError().Message.find("'Assets/Textures/A.png'") != std::string::npos);
			const Result<void> directory = index.CheckInsert("Assets/textures/B.png");
			REQUIRE_FALSE(directory.IsOk());
			CHECK(directory.GetError().Message.find("'Assets/Textures'") != std::string::npos);
			CHECK(directory.GetError().Message.find("'Assets/textures'") != std::string::npos);
			CHECK_FALSE(index.CheckInsert("Assets/CHÂTEAU.lua").IsOk());

			// The same spelling again, a held directory and a path below a held path are refused too
			for (const std::string_view path :
				{ "Assets/Textures/A.png", "Assets/Textures", "Assets/Château.lua/B.png" })
			{
				CAPTURE(path);
				const Result<void> refused = index.CheckInsert(path);
				REQUIRE_FALSE(refused.IsOk());
				CHECK(refused.GetError().Code == ErrorCode::Conflict);
				CHECK(refused.GetError().Message.find(std::string(path)) != std::string::npos);
			}
			CHECK(index.CheckInsert("Assets/Textures/B.png").IsOk());
			CHECK(index.CheckInsert("Assets/Château.lu").IsOk());

			CHECK(index.FindEquivalent("Assets/textures/a.png") == "Assets/Textures/A.png");
			CHECK(index.FindEquivalent("ASSETS/CHÂTEAU.LUA") == "Assets/Château.lua");
			CHECK(index.FindEquivalent("Assets/Textures/A.png") == std::nullopt);
			CHECK(index.FindEquivalent("Assets/textures") == std::nullopt);
			CHECK(index.FindEquivalent("Assets/Other.lua") == std::nullopt);

			// Erasing the last path below a directory frees it for a file and for another spelling
			index.Erase("Assets/Textures/A.png");
			CHECK(index.CheckInsert("Assets/textures/B.png").IsOk());
			CHECK(index.CheckInsert("Assets/Textures").IsOk());
			CHECK(index.FindEquivalent("Assets/textures/a.png") == std::nullopt);
		}

		TEST_CASE(
			"FoldedPathIndex: FoldProjectPath lowers the letters that ProjectPathSet folds and keeps every length")
		{
			CHECK(Utils::FoldProjectPath("Assets/CHÂTEAU.lua") == "assets/château.lua");
			CHECK(Utils::FoldProjectPath("ΑΒΓΩ") == "αβγω");
			CHECK(Utils::FoldProjectPath("ЁЛКА Ѐ Џ") == "ёлка ѐ џ");
			CHECK(Utils::FoldProjectPath("ÀÞ") == "àþ");
			// Not folded: × (U+00D7), ß, ÿ, Ά (U+0386), ς, Kelvin K (U+212A) and digits and punctuation
			for (const std::string_view text : { "×", "ß", "ÿ", "Ά", "ς", "\xe2\x84\xaa", "0-9_.~" })
			{
				CAPTURE(text);
				CHECK(Utils::FoldProjectPath(text) == text);
			}
			// Ill-formed bytes stay as they are, and an ASCII letter after them still folds
			CHECK(Utils::FoldProjectPath("\xc3") == "\xc3");
			CHECK(Utils::FoldProjectPath("\xc3"
										 "A")
				== "\xc3"
				   "a");
			CHECK(Utils::FoldProjectPath("\xc0\x80") == "\xc0\x80");
			CHECK(Utils::FoldProjectPath("\x80\xc3\x80") == "\x80\xc3\xa0");
		}
	}

}
