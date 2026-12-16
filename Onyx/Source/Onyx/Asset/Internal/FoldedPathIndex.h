#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Result.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// The case-collision index behind AssetRegistry (Design/Assets.md §2.2, Arch §9.1). It decides as Platform's
// ProjectPathSet does (Design/Core.md C11), which it mirrors because a registry also removes paths: two spellings
// collide when they differ but fold equal, a path's directories take part ("Assets/textures/B.png" collides with
// "Assets/Textures/A.png"), and the longest level that the index holds decides. Beyond ProjectPathSet, which leaves it
// to its caller, a path never equals a directory of another path byte for byte, since a file is not a folder (as
// PakFile::Open refuses it); so a sub-asset path "<file>/<Kind>/<Name>" names at most one registered file.
// Module-private (Arch D28); a value type; thread-compatible.
namespace Onyx::Utils {

	class FoldedPathIndex
	{
	public:
		// Whether path, which passed ValidateProjectPath, can be inserted: Conflict when the index holds it, when it or
		// one of its directories folds equal to another spelling of a held path or directory (the message names both
		// spellings), when it equals a held directory, and when a directory of it is a held path. Changes nothing.
		Result<void> CheckInsert(std::string_view path) const;
		// Adds path, which CheckInsert accepts (asserted), with its directories
		void Insert(std::string_view path);
		// Removes path, which the index holds (asserted), and the directories that no other held path needs
		void Erase(std::string_view path);
		// The held path that folds equal to path but differs from it in bytes ("Assets/A.lua" for "Assets/a.LUA");
		// nullopt when there is none. A directory never answers. The view stays valid while the index is unchanged.
		std::optional<std::string_view> FindEquivalent(std::string_view path) const;
	private:
		struct Entry
		{
			std::string Spelling = {}; // The path or directory as the index took it
			bool IsDirectory = false;
			size_t PathCount = 0; // A directory's held paths below it, at any depth; 0 for a path
		};

		// Platform's key scheme: a path under its folded form, a directory under its folded form with '/' appended,
		// so the two kinds of keys never meet (project paths never end in '/')
		std::map<std::string, Entry, std::less<>> m_Entries;
	};

	// path folded as ProjectPathSet folds it: upper case to lower case in ASCII, Latin-1 Supplement (U+00C0-U+00DE
	// except U+00D7), Greek (U+0391-U+03A9 except U+03A2) and Cyrillic (U+0400-U+042F). Every other byte, those of
	// ill-formed UTF-8 included, stays as it is. A folded letter keeps its byte length, so the length never changes.
	std::string FoldProjectPath(std::string_view path);

}
