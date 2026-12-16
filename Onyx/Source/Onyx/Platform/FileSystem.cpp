#include "oxpch.h"

#include "Onyx/Platform/FileSystem.h"

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Buffer.h"
#include "Onyx/Platform/Internal/ASCII.h"
#include "Onyx/Platform/Internal/NativeFileSystem.h"
#include "Onyx/Platform/Process.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The part of Platform's file system that is the same on every OS (Design/Core.md §3.1): the '/' path helpers, project
// paths and their case folding, the steps of atomic writes with the test-only fault hook, recursion and sorting. The
// OS calls live behind Internal/NativeFileSystem.h, so the Linux tests prove these rules for Windows and macOS too.
namespace Onyx {

	using NativeFileSystem::MakePathError;
	using NativeFileSystem::NativeHandle;
	using NativeFileSystem::QuotePath;
	using Utils::IsASCIILetter;

	namespace {

		// Project paths (Design/Core.md §3.1)
		constexpr size_t MaxProjectPathBytes = 1024;
		constexpr size_t MaxProjectSegmentBytes = 255;
		// Messages quote at most this much of a path (QuotePath)
		constexpr size_t MaxQuotedPathBytes = 4096;
		// The most of a target's file name that ".<name>.<pid>-<counter>.tmp" carries, so the temporary name stays
		// within the 255 bytes that every file system allows for a name
		constexpr size_t MaxTemporaryNameBytes = 200;
		// Temporary names an atomic write tries; one is taken only by a file of an earlier process with the same ID
		constexpr uint32_t MaxTemporaryNameAttempts = 100;
		// Copy reads and writes blocks of this size
		constexpr size_t CopyBlockBytes = size_t{ 1024 } * 1024;

		// The steps of an atomic write, in order: Detail::AtomicWriteStep, which Dist builds lack
		enum class WriteStep : uint8_t
		{
			Create = 0,
			Write,
			Flush,
			Replace,
			SyncDirectory
		};

#ifndef OX_DIST
		static_assert(static_cast<uint8_t>(WriteStep::SyncDirectory)
				== static_cast<uint8_t>(Detail::AtomicWriteStep::SyncDirectory),
			"WriteStep mirrors Detail::AtomicWriteStep");

		std::atomic<Detail::AtomicWriteFaultHook> s_AtomicWriteFaultHook = nullptr;
		std::atomic<NativeFileSystem::TreeWalkHook> s_TreeWalkHook = nullptr;
#endif

		// Numbers the temporary files of this process
		std::atomic<uint64_t> s_TemporaryFileCounter = 0;

#ifndef OX_DIST
		std::string_view GetStepName(WriteStep step)
		{
			switch (step)
			{
				case WriteStep::Create:
					return "Create";
				case WriteStep::Write:
					return "Write";
				case WriteStep::Flush:
					return "Flush";
				case WriteStep::Replace:
					return "Replace";
				case WriteStep::SyncDirectory:
					return "SyncDirectory";
			}
			return "unknown";
		}
#endif

		// Runs the test-only fault hook before step of an atomic write of target (Design/Core.md §3.1); its true fails
		// the step. Dist has no hook.
		Result<void> CheckFaultHook([[maybe_unused]] WriteStep step, [[maybe_unused]] std::string_view target)
		{
#ifndef OX_DIST
			const Detail::AtomicWriteFaultHook hook = s_AtomicWriteFaultHook.load();
			if (hook != nullptr && hook(static_cast<Detail::AtomicWriteStep>(step)))
			{
				return MakePathError(ErrorCode::IOError, "write", target,
					fmt::format("the test fault hook failed the {} step of the atomic write", GetStepName(step)));
			}
#endif
			return {};
		}

		// UTF-8 (RFC 3629, Unicode Table 3-7) ---------------------------------------------------------------------

		// One decoded sequence; Length 0 when the bytes at the offset are ill-formed or truncated
		struct CodePoint
		{
			char32_t Value = 0;
			size_t Length = 0;
		};

		uint8_t GetByte(std::string_view text, size_t index)
		{
			return static_cast<uint8_t>(text[index]);
		}

		// Decodes the shortest-form sequence at text[offset]: overlong forms, surrogates, values above U+10FFFF and
		// truncated sequences are ill-formed
		CodePoint DecodeUTF8(std::string_view text, size_t offset)
		{
			const uint8_t lead = GetByte(text, offset);
			if (lead < 0x80)
				return CodePoint{ .Value = lead, .Length = 1 };

			// The lead byte fixes the length and narrows the second byte's range, which rules out overlong forms (E0,
			// F0), surrogates (ED) and values above U+10FFFF (F4)
			size_t length = 0;
			char32_t value = 0;
			uint8_t secondMinimum = 0x80;
			uint8_t secondMaximum = 0xBF;
			if (lead >= 0xC2 && lead <= 0xDF)
			{
				length = 2;
				value = lead & 0x1Fu;
			}
			else if (lead >= 0xE0 && lead <= 0xEF)
			{
				length = 3;
				value = lead & 0x0Fu;
				if (lead == 0xE0)
					secondMinimum = 0xA0;
				else if (lead == 0xED)
					secondMaximum = 0x9F;
			}
			else if (lead >= 0xF0 && lead <= 0xF4)
			{
				length = 4;
				value = lead & 0x07u;
				if (lead == 0xF0)
					secondMinimum = 0x90;
				else if (lead == 0xF4)
					secondMaximum = 0x8F;
			}
			else
			{
				return {}; // A continuation byte, C0, C1 or F5-FF
			}

			if (text.size() - offset < length)
				return {};
			for (size_t index = 1; index < length; ++index)
			{
				const uint8_t continuation = GetByte(text, offset + index);
				const uint8_t minimum = index == 1 ? secondMinimum : uint8_t{ 0x80 };
				const uint8_t maximum = index == 1 ? secondMaximum : uint8_t{ 0xBF };
				if (continuation < minimum || continuation > maximum)
					return {};
				value = (value << 6u) | (continuation & 0x3Fu);
			}
			return CodePoint{ .Value = value, .Length = length };
		}

		// The longest prefix of text of at most maxBytes that ends at a UTF-8 sequence boundary
		std::string_view TruncateUTF8(std::string_view text, size_t maxBytes)
		{
			if (text.size() <= maxBytes)
				return text;
			size_t end = maxBytes;
			while (end > 0 && (GetByte(text, end) & 0xC0u) == 0x80u)
				--end;
			return text.substr(0, end);
		}

		// Project paths (Design/Core.md §3.1, C11) --------------------------------------------------------------------

		char ToASCIIUpper(char character)
		{
			return character >= 'a' && character <= 'z' ? static_cast<char>(character - 'a' + 'A') : character;
		}

		// The characters that Windows forbids in names besides the controls (Microsoft's naming rules), '\' apart
		bool IsForbiddenNameCharacter(char32_t value)
		{
			return value == '<' || value == '>' || value == ':' || value == '"' || value == '|' || value == '?'
				|| value == '*';
		}

		// The superscript digits that Windows reads as the digit of a COM or LPT device name ("COM¹"): U+00B9, U+00B2
		// and U+00B3 of ISO/IEC 8859-1, in UTF-8 (Microsoft's "Naming Files, Paths, and Namespaces")
		constexpr std::array<std::string_view, 3> SuperscriptDeviceDigits = { "\xC2\xB9", "\xC2\xB2", "\xC2\xB3" };

		// CON, PRN, AUX, NUL, COM1-COM9, COM¹-COM³, LPT1-LPT9 and LPT¹-LPT³ in any case, as the whole name or before
		// its first '.' (with spaces before that '.' ignored, as Windows ignores them)
		bool IsDeviceName(std::string_view segment)
		{
			std::string_view stem = segment.substr(0, segment.find('.'));
			while (!stem.empty() && stem.back() == ' ')
				stem.remove_suffix(1);
			std::string upper(stem);
			std::transform(upper.begin(), upper.end(), upper.begin(), ToASCIIUpper);
			if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
				return true;
			if (!upper.starts_with("COM") && !upper.starts_with("LPT"))
				return false;
			const std::string_view digit = std::string_view(upper).substr(3);
			if (digit.size() == 1)
				return digit[0] >= '1' && digit[0] <= '9';
			return std::find(SuperscriptDeviceDigits.begin(), SuperscriptDeviceDigits.end(), digit)
				!= SuperscriptDeviceDigits.end();
		}

		Error MakeProjectPathError(ErrorCode code, std::string_view path, std::string_view rule, std::string_view hint)
		{
			return Error{ .Code = code,
				.Message = fmt::format("The project path {} {}", QuotePath(path), rule),
				.Hint = std::string(hint) };
		}

		// The "." and ".." segments and roots that would leave the project (PathOutsideProject)
		Result<void> CheckProjectPathIsRelative(std::string_view path)
		{
			constexpr std::string_view Hint =
				"Name the file relative to the project root, such as \"Assets/Player.lua\"";
			if (path.front() == '/' || path.front() == '\\')
				return MakeProjectPathError(ErrorCode::PathOutsideProject, path, "is absolute", Hint);
			// A drive is "C:" alone or before a separator; "a:b" is a name with ':', which the characters rule rejects
			const bool hasDrive = path.size() >= 2 && IsASCIILetter(path[0]) && path[1] == ':'
				&& (path.size() == 2 || path[2] == '/' || path[2] == '\\');
			if (hasDrive)
				return MakeProjectPathError(ErrorCode::PathOutsideProject, path, "starts with a drive", Hint);
			size_t start = 0;
			while (start <= path.size())
			{
				const size_t end = std::min(path.find('/', start), path.size());
				const std::string_view segment = path.substr(start, end - start);
				if (segment == "." || segment == "..")
				{
					return MakeProjectPathError(ErrorCode::PathOutsideProject, path,
						fmt::format("has a \"{}\" segment", segment),
						"Project paths are normalized: remove the \".\" and \"..\" segments");
				}
				start = end + 1;
			}
			return {};
		}

		// The characters of a project path (InvalidArgument)
		Result<void> CheckProjectPathCharacters(std::string_view path)
		{
			for (size_t offset = 0; offset < path.size();)
			{
				const CodePoint codePoint = DecodeUTF8(path, offset);
				if (codePoint.Length == 0)
				{
					return MakeProjectPathError(ErrorCode::InvalidArgument, path,
						fmt::format("is not valid UTF-8: byte 0x{:02X} at offset {} starts no well-formed sequence",
							GetByte(path, offset), offset),
						"Project paths are UTF-8");
				}
				const char32_t value = codePoint.Value;
				if (value < 0x20 || value == 0x7F)
				{
					return MakeProjectPathError(ErrorCode::InvalidArgument, path,
						fmt::format("contains the control character U+{:04X}", static_cast<uint32_t>(value)), "");
				}
				if (value == '\\')
				{
					return MakeProjectPathError(ErrorCode::InvalidArgument, path, "contains '\\'",
						"Project paths separate their segments with '/' only");
				}
				if (IsForbiddenNameCharacter(value))
				{
					return MakeProjectPathError(ErrorCode::InvalidArgument, path,
						fmt::format("contains '{}', which Windows forbids in names", static_cast<char>(value)),
						"Project paths avoid < > : \" | ? * so that every OS can hold them");
				}
				offset += codePoint.Length;
			}
			return {};
		}

		// The segments of a project path (InvalidArgument)
		Result<void> CheckProjectPathSegments(std::string_view path)
		{
			size_t start = 0;
			while (start <= path.size())
			{
				const size_t end = std::min(path.find('/', start), path.size());
				const std::string_view segment = path.substr(start, end - start);
				if (segment.empty())
				{
					const bool isTrailing = end == path.size();
					return MakeProjectPathError(ErrorCode::InvalidArgument, path,
						isTrailing ? "ends with '/'" : "has an empty segment", "Separate the segments with one '/'");
				}
				if (segment.size() > MaxProjectSegmentBytes)
				{
					return MakeProjectPathError(ErrorCode::InvalidArgument, path,
						fmt::format(
							"has a segment of {} bytes; the limit is {}", segment.size(), MaxProjectSegmentBytes),
						"");
				}
				if (segment.back() == '.' || segment.back() == ' ')
				{
					return MakeProjectPathError(ErrorCode::InvalidArgument, path,
						fmt::format("has the segment \"{}\", which ends in '{}'", segment, segment.back()),
						"Windows drops a trailing '.' or space from names, so no segment ends in one");
				}
				if (IsDeviceName(segment))
				{
					return MakeProjectPathError(ErrorCode::InvalidArgument, path,
						fmt::format("has the segment \"{}\", which names a Windows device", segment),
						"Windows reserves CON, PRN, AUX, NUL, COM1-COM9, COM¹-COM³, LPT1-LPT9 and LPT¹-LPT³ with any "
						"extension");
				}
				start = end + 1;
			}
			return {};
		}

		// Upper case to lower case in ASCII, Latin-1 Supplement, Greek and Cyrillic (Design/Core.md C11; the letters
		// beyond them and Unicode normalization are KI-2.4-1)
		char32_t FoldCodePoint(char32_t value)
		{
			if (value >= 'A' && value <= 'Z')
				return value + 0x20;
			if (value >= 0xC0 && value <= 0xDE && value != 0xD7) // À-Þ without the multiplication sign
				return value + 0x20;
			if (value >= 0x391 && value <= 0x3A9 && value != 0x3A2) // Α-Ω without the unassigned U+03A2
				return value + 0x20;
			if (value >= 0x400 && value <= 0x40F) // Ѐ-Џ
				return value + 0x50;
			if (value >= 0x410 && value <= 0x42F) // А-Я
				return value + 0x20;
			return value;
		}

		// The folded form of a path that ProjectPathSet compares; bytes of ill-formed UTF-8 stay as they are. Every
		// sequence keeps its length, so each '/' keeps its offset (MakeFoldedKeys relies on it).
		std::string FoldPath(std::string_view path)
		{
			std::string folded;
			folded.reserve(path.size());
			for (size_t offset = 0; offset < path.size();)
			{
				const CodePoint codePoint = DecodeUTF8(path, offset);
				if (codePoint.Length == 0)
				{
					folded += path[offset];
					++offset;
					continue;
				}
				const char32_t value = FoldCodePoint(codePoint.Value);
				if (value == codePoint.Value)
					folded.append(path.substr(offset, codePoint.Length));
				else if (value < 0x80)
					folded += static_cast<char>(value);
				else // Every folded letter lies below U+0800, so it takes two bytes as its upper-case form did
				{
					folded += static_cast<char>(0xC0u | (value >> 6u));
					folded += static_cast<char>(0x80u | (value & 0x3Fu));
				}
				offset += codePoint.Length;
			}
			return folded;
		}

		// A ProjectPathSet holds each of its paths under the folded path and each directory of its paths under the
		// folded directory with '/' appended: "Textures/A.png" is the key "textures/a.png", and its directory the key
		// "textures/". Project paths never end in '/', so the two kinds of keys never meet; a value is the path or
		// directory as the set took it.
		using FoldedPathMap = std::map<std::string, std::string, std::less<>>;

		// FoldPath(path) with '/' appended, the keys of path and of its directories (FindFoldedEquivalent): the key of
		// path, or of the directory that a '/' of path ends, is the text before that offset, and a directory's key
		// takes the '/' too
		std::string MakeFoldedKeys(std::string_view path)
		{
			std::string keys = FoldPath(path);
			OX_CORE_ASSERT(keys.size() == path.size(), "Folding changed the length of the project path {}", path);
			keys += '/';
			return keys;
		}

		// For a valid project path: how paths spells path itself, as a path of the set or as a directory of one (path
		// itself when the spellings agree); else how paths spells the longest directory of path that it holds, when the
		// spellings differ: the directory that collides ("Textures" for "textures/B.png" beside "Textures/A.png",
		// Design/Core.md C11); else nullopt. keys is MakeFoldedKeys(path).
		std::optional<std::string_view> FindFoldedEquivalent(
			const FoldedPathMap& paths, std::string_view path, std::string_view keys)
		{
			// The set holds every directory of its paths in one spelling, so the longest level of path that it holds
			// decides: a directory spelled alike there is spelled alike above it too
			for (size_t length = path.size(); length > 0;)
			{
				auto entry = paths.find(keys.substr(0, length));
				if (entry == paths.end())
					entry = paths.find(keys.substr(0, length + 1));
				if (entry != paths.end())
				{
					if (length < path.size() && entry->second == path.substr(0, length))
						return std::nullopt;
					return std::string_view(entry->second);
				}
				const size_t separator = path.rfind('/', length - 1);
				if (separator == std::string_view::npos)
					break;
				length = separator;
			}
			return std::nullopt;
		}

		size_t CountSegments(std::string_view path)
		{
			return static_cast<size_t>(std::count(path.begin(), path.end(), '/')) + 1;
		}

		// Conflict: path collides with equivalent, which FindFoldedEquivalent found for it: another spelling of path
		// itself, or, with fewer segments, of one of path's directories. The message names both spellings.
		Error MakeCaseCollisionError(std::string_view path, std::string_view equivalent)
		{
			const size_t segments = CountSegments(equivalent);
			if (segments == CountSegments(path))
			{
				return Error{ .Code = ErrorCode::Conflict,
					.Message = fmt::format("The project path {} collides with {}: they differ only in case",
						QuotePath(path), QuotePath(equivalent)),
					.Hint = "Windows and macOS treat both as one file, so rename one of them" };
			}
			// The directory of path that equivalent spells otherwise ends at the segments-th '/' of path
			size_t end = path.find('/');
			for (size_t segment = 1; segment < segments; ++segment)
				end = path.find('/', end + 1);
			return Error{ .Code = ErrorCode::Conflict,
				.Message =
					fmt::format("The project path {} collides with {}: its directory {} differs from it only in case",
						QuotePath(path), QuotePath(equivalent), QuotePath(path.substr(0, end))),
				.Hint = "Windows and macOS treat both as one directory, so spell it alike in every path" };
		}

		// Roots (NativeFileSystem::GetRootForm; Design/Core.md §3.1) ------------------------------------------------

		bool IsRootSeparator(char character)
		{
			return character == '/' || character == '\\';
		}

		bool EqualsIgnoringASCIICase(std::string_view text, std::string_view expected)
		{
			return text.size() == expected.size()
				&& std::equal(text.begin(), text.end(), expected.begin(),
					[](char left, char right) { return ToASCIIUpper(left) == ToASCIIUpper(right); });
		}

		// The segments of path split at '/' and '\', without empty ones
		std::vector<std::string_view> SplitAtSeparators(std::string_view path)
		{
			std::vector<std::string_view> segments;
			size_t start = 0;
			while (start < path.size())
			{
				size_t end = start;
				while (end < path.size() && !IsRootSeparator(path[end]))
					++end;
				if (end > start)
					segments.push_back(path.substr(start, end - start));
				start = end + 1;
			}
			return segments;
		}

		// True when segments name the root that their first rootSegments segments name: with "." dropped and each
		// ".." removing the segment before it, but never one of the root's, no more than rootSegments are left
		bool StaysAtRoot(const std::vector<std::string_view>& segments, size_t rootSegments)
		{
			size_t depth = 0;
			for (const std::string_view segment : segments)
			{
				if (segment == "..")
				{
					if (depth > rootSegments)
						--depth;
				}
				else if (segment != ".")
				{
					++depth;
				}
			}
			return depth <= rootSegments;
		}

		// "\\?\" (extended length), "\\.\" (device namespace) or "\??\" (NT), with either separator
		bool HasDevicePrefix(std::string_view path)
		{
			if (path.size() < 4 || !IsRootSeparator(path[0]) || !IsRootSeparator(path[3]))
				return false;
			return (IsRootSeparator(path[1]) && (path[2] == '?' || path[2] == '.'))
				|| (path[1] == '?' && path[2] == '?');
		}

		// True for the first segment of a "\\?\" path that names a volume or a share, whose root follows it: a drive
		// ("C:"), a volume GUID ("Volume{...}") or "UNC" (any case); every other one names an object of the NT
		// namespace ("GLOBALROOT", "Global", "pipe", a device)
		bool NamesVolumeOrShare(std::string_view segment)
		{
			constexpr std::string_view VolumePrefix = "Volume{";
			const bool isDrive = segment.size() == 2 && IsASCIILetter(segment[0]) && segment[1] == ':';
			const bool isVolume = segment.size() > VolumePrefix.size() + 1
				&& EqualsIgnoringASCIICase(segment.substr(0, VolumePrefix.size()), VolumePrefix)
				&& segment.ends_with('}');
			return isDrive || isVolume || EqualsIgnoringASCIICase(segment, "UNC");
		}

		// OS paths --------------------------------------------------------------------------------------------------

		// The '/' form of path for an OS call (NativeFileSystem::ToGenericPath), or InvalidArgument for a path holding
		// U+0000, which no OS call can take
		Result<std::string> PrepareOSPath(std::string_view action, std::string_view path)
		{
			if (path.find('\0') != std::string_view::npos)
			{
				return MakePathError(
					ErrorCode::InvalidArgument, action, path, "the path holds U+0000, which no file name can");
			}
			return NativeFileSystem::ToGenericPath(path);
		}

		// The '/' that ends a directory path is dropped, unless it is the root's ("/", "C:/")
		std::string_view TrimTrailingSeparators(std::string_view path)
		{
			while (path.size() > 1 && path.back() == '/' && GetParentPath(path) != path)
				path.remove_suffix(1);
			return path;
		}

		// PrepareOSPath for a function that acts on the entry at path itself, whatever its type, with trailing '/'
		// dropped (unless it is the root's): POSIX resolves a symbolic link before a trailing '/', so "Link/" would
		// name the link's target, which GetInfo, Remove, RemoveAll and Move never follow (ListDirectory follows a link
		// at the listed path either way). A last segment "." or ".." names a directory by an alias, never an entry by
		// its name, and the OSes resolve it differently: POSIX through a link before it ("Link/." is the target,
		// "Link/.." the target's parent), Windows as text ("Link/." is the link, "Link/.." the link's parent). It is
		// refused with InvalidArgument on every OS, as rm refuses it.
		Result<std::string> PrepareEntryPath(std::string_view action, std::string_view path)
		{
			Result<std::string> prepared = PrepareOSPath(action, path);
			if (!prepared.IsOk())
				return prepared;
			const std::string_view entry = TrimTrailingSeparators(prepared.GetValue());
			const std::string_view name = GetFileName(entry);
			if (name == "." || name == "..")
			{
				return MakePathError(ErrorCode::InvalidArgument, action, path,
					fmt::format("its last segment \"{}\" names no entry of its own; name the directory itself", name));
			}
			return std::string(entry);
		}

		// The reason of the refusal of a path in the Windows device or NT namespace (RefuseRoot)
		constexpr std::string_view DeviceNamespaceReason =
			"the Windows device or NT namespace, where a path can name a whole volume or share; name the entry by its "
			"drive, share or volume path";

		// InvalidArgument for a path that Remove, RemoveAll and Move never act on, by the text rules of every OS at
		// once (NativeFileSystem::GetRootForm): the root of a file system ("/", "C:/", "//server/share", "\\?\C:\" and
		// the other forms that GetRootForm lists), a drive without a separator whose last segment is empty, "." or ".."
		// ("C:", "C:.", "C:x/..", the drive's working directory or a directory above it), and every path in the
		// Windows device or NT namespace ("\\.\...", "\??\...", and a "\\?\" path that names no drive, share or volume
		// first, such as "\\?\GLOBALROOT\..."). The prepared path is checked, then its absolute form, which a relative
		// path takes from the working directory: getcwd, or on Windows GetFullPathNameW, which also trims trailing dots
		// and spaces ("..\..\.. " can name "C:\") and makes a device name a device path ("NUL" is "\\.\NUL"). A
		// rootless drive path that names the drive's working directory only once Windows trims it ("C: ") is refused
		// only when that directory is a root. Such paths name no entry of their own, and removing or renaming one could
		// take a whole volume or share, so the refusal comes before any OS call changes anything (docs/Decisions.md,
		// 2.amend-4, I-a); only the working directory is read (getcwd, GetFullPathNameW), and an error of that is
		// returned.
		Result<void> RefuseRoot(std::string_view action, std::string_view path, std::string_view prepared)
		{
			const NativeFileSystem::RootForm form = NativeFileSystem::GetRootForm(prepared);
			if (form == NativeFileSystem::RootForm::FileSystemRoot)
			{
				return MakePathError(ErrorCode::InvalidArgument, action, path,
					"it names the root of a file system, never an entry of its own");
			}
			if (form == NativeFileSystem::RootForm::DriveWorkingDirectory)
			{
				return MakePathError(ErrorCode::InvalidArgument, action, path,
					fmt::format("it names the working directory of the drive {}, or a directory above it, never an "
								"entry of its own; name the directory itself",
						QuotePath(prepared.substr(0, 2))));
			}
			if (form == NativeFileSystem::RootForm::DeviceNamespace)
			{
				return MakePathError(
					ErrorCode::InvalidArgument, action, path, fmt::format("it lies in {}", DeviceNamespaceReason));
			}
			const Result<std::string> absolute = NativeFileSystem::MakeAbsolute(prepared);
			if (!absolute.IsOk())
				return absolute.GetError();
			const NativeFileSystem::RootForm absoluteForm = NativeFileSystem::GetRootForm(absolute.GetValue());
			if (absoluteForm == NativeFileSystem::RootForm::DeviceNamespace)
			{
				return MakePathError(ErrorCode::InvalidArgument, action, path,
					fmt::format(
						"its absolute form {} lies in {}", QuotePath(absolute.GetValue()), DeviceNamespaceReason));
			}
			if (absoluteForm != NativeFileSystem::RootForm::None)
			{
				return MakePathError(ErrorCode::InvalidArgument, action, path,
					fmt::format("it names the root of a file system, {}, never an entry of its own",
						QuotePath(absolute.GetValue())));
			}
			return {};
		}

		Error MakeEmptyPathError(ErrorCode code, std::string_view action)
		{
			return Error{ .Code = code, .Message = fmt::format("Cannot {} the empty path: it names no file", action) };
		}

		// The directory of target for SyncDirectory: its parent, or the working directory for a bare name
		std::string GetDirectoryToSync(std::string_view target)
		{
			const std::string_view parent = GetParentPath(target);
			return parent.empty() ? std::string(".") : std::string(parent);
		}

		// Atomic writes (Design/Core.md §3.1) ---------------------------------------------------------------------

		// An atomic write's temporary file beside its target, open for writing until the Flush step closes it
		struct TemporaryFile
		{
			std::string Path = {}; // Empty once renamed or removed
			NativeHandle Handle = NativeFileSystem::InvalidHandle;
		};

		// Closes the temporary file and removes it, as every failed atomic write does
		void DiscardTemporaryFile(TemporaryFile& temporary)
		{
			NativeFileSystem::Close(temporary.Handle);
			temporary.Handle = NativeFileSystem::InvalidHandle;
			if (!temporary.Path.empty())
			{
				// A failure leaves a stale dot-file that scanners skip; the write's own error is the one to report
				[[maybe_unused]] const Result<void> removed = NativeFileSystem::RemoveEntry(temporary.Path);
				temporary.Path.clear();
			}
		}

		// The Create step: ".<name>.<pid>-<counter>.tmp" beside target, created with permissions. A name that is taken,
		// by a stale file of an earlier process with the same ID, moves on to the next number. function names the
		// public function for the test write guard, which checks target and each temporary file before it is created.
		Result<TemporaryFile> CreateTemporaryFile(
			std::string_view function, std::string_view target, FilePermissions permissions)
		{
			NativeFileSystem::CheckTreeChange(function, target, NativeFileSystem::TreeChange::Entry);
			OX_TRY(CheckFaultHook(WriteStep::Create, target));
			const std::string_view directory = GetParentPath(target);
			const std::string_view name = TruncateUTF8(GetFileName(target), MaxTemporaryNameBytes);
			const uint32_t processID = GetCurrentProcessID();
			for (uint32_t attempt = 0; attempt < MaxTemporaryNameAttempts; ++attempt)
			{
				const uint64_t number = s_TemporaryFileCounter.fetch_add(1) + 1;
				std::string path = JoinPath(directory, fmt::format(".{}.{}-{}.tmp", name, processID, number));
				// Its parent is target's only as text: a target ending in '/' puts it below a link that target names
				NativeFileSystem::CheckTreeChange(function, path, NativeFileSystem::TreeChange::Entry);
				Result<NativeHandle> handle = NativeFileSystem::CreateNewFile(path, permissions);
				if (handle.IsOk())
					return TemporaryFile{ .Path = std::move(path), .Handle = handle.GetValue() };
				if (handle.GetError().Code != ErrorCode::Conflict)
					return handle.GetError();
			}
			return MakePathError(ErrorCode::IOError, "write", target,
				fmt::format("the {} temporary names tried beside it are all taken", MaxTemporaryNameAttempts));
		}

		// One Write step: the fault hook, then data appended to the temporary file
		Result<void> WriteTemporaryFile(
			const TemporaryFile& temporary, std::string_view target, std::span<const std::byte> data)
		{
			OX_TRY(CheckFaultHook(WriteStep::Write, target));
			return NativeFileSystem::WriteAll(temporary.Handle, data, temporary.Path);
		}

		// The Flush step: the fault hook, then the data flushed to the device. The temporary file is closed either way,
		// which the rename needs, since Windows cannot rename a file that is open without FILE_SHARE_DELETE; a failure
		// also removes it, so target keeps its old bytes. AtomicFileWriter::Close runs this step on its own.
		Result<void> FlushTemporaryFile(TemporaryFile& temporary, std::string_view target)
		{
			Result<void> result = CheckFaultHook(WriteStep::Flush, target);
			if (result.IsOk())
				result = NativeFileSystem::Flush(temporary.Handle, temporary.Path);
			NativeFileSystem::Close(temporary.Handle);
			temporary.Handle = NativeFileSystem::InvalidHandle;
			if (!result.IsOk())
				DiscardTemporaryFile(temporary);
			return result;
		}

		// The Replace and SyncDirectory steps of a temporary file that the Flush step has closed. A failure before the
		// rename removes the temporary file, so target keeps its old bytes; once the rename succeeded, target holds the
		// new ones whatever the last step returns. The test write guard checks target again before the rename, which
		// function names.
		Result<void> ReplaceWithTemporaryFile(
			std::string_view function, TemporaryFile& temporary, std::string_view target)
		{
			Result<void> result = CheckFaultHook(WriteStep::Replace, target);
			if (result.IsOk())
			{
				NativeFileSystem::CheckTreeChange(function, target, NativeFileSystem::TreeChange::Entry);
				result = NativeFileSystem::Rename(temporary.Path, target, true);
			}
			if (!result.IsOk())
			{
				DiscardTemporaryFile(temporary);
				return result;
			}
			temporary.Path.clear();

			OX_TRY(CheckFaultHook(WriteStep::SyncDirectory, target));
			return NativeFileSystem::SyncDirectory(GetDirectoryToSync(target));
		}

		// The Flush, Replace and SyncDirectory steps, in order (FlushTemporaryFile, then ReplaceWithTemporaryFile)
		Result<void> CommitTemporaryFile(std::string_view function, TemporaryFile& temporary, std::string_view target)
		{
			OX_TRY(FlushTemporaryFile(temporary, target));
			return ReplaceWithTemporaryFile(function, temporary, target);
		}

		// Fills destination from offset of a file that OpenForReading opened; IOError when the file ends first, because
		// it shrank after it was opened
		Result<void> ReadExactly(
			NativeHandle file, uint64_t offset, std::span<std::byte> destination, std::string_view path)
		{
			size_t filled = 0;
			while (filled < destination.size())
			{
				Result<size_t> read =
					NativeFileSystem::ReadAt(file, offset + filled, destination.subspan(filled), path);
				if (!read.IsOk())
					return read.GetError();
				if (read.GetValue() == 0)
					return MakePathError(ErrorCode::IOError, "copy", path, "the file shrank while it was copied");
				filled += read.GetValue();
			}
			return {};
		}

		// Closes a file or directory handle when it goes out of scope; movable, so a tree walk can keep its directories
		// open in a vector
		class ScopedNativeHandle
		{
		public:
			explicit ScopedNativeHandle(NativeHandle handle)
				: m_Handle(handle)
			{}
			~ScopedNativeHandle() { NativeFileSystem::Close(m_Handle); }

			ScopedNativeHandle(ScopedNativeHandle&& other) noexcept
				: m_Handle(std::exchange(other.m_Handle, NativeFileSystem::InvalidHandle))
			{}
			ScopedNativeHandle& operator=(ScopedNativeHandle&&) = delete;
			ScopedNativeHandle(const ScopedNativeHandle&) = delete;
			ScopedNativeHandle& operator=(const ScopedNativeHandle&) = delete;

			NativeHandle Get() const { return m_Handle; }
		private:
			NativeHandle m_Handle = NativeFileSystem::InvalidHandle;
		};

		// One directory of a recursive listing, held open while the directories below it are listed, so they are
		// opened relative to it (NativeFileSystem::OpenSubdirectory)
		struct ListingLevel
		{
			ScopedNativeHandle Directory;
			std::string Path = {};                        // The OS path, for messages and Windows' opens
			std::string Prefix = {};                      // The path of its entries relative to the listed directory
			std::vector<std::string> Subdirectories = {}; // The names of its subdirectories, once it is listed
			size_t Next = 0;                              // The next of Subdirectories to list
			bool IsListed = false;
		};

		// Creates directory after its missing parents (CreateDirectories); each level checks what is already there. The
		// test write guard checks each level before its first mkdir, so no parent above the write root is created
		// either.
		Result<void> CreateDirectoryTree(const std::string& directory)
		{
			NativeFileSystem::CheckTreeChange(
				"FileSystem::CreateDirectories", directory, NativeFileSystem::TreeChange::Directory);
			Result<NativeFileSystem::DirectoryCreation> created = NativeFileSystem::MakeDirectory(directory);
			if (!created.IsOk())
				return created.GetError();
			if (created.GetValue() != NativeFileSystem::DirectoryCreation::ParentMissing)
				return {};

			const std::string_view parent = TrimTrailingSeparators(GetParentPath(directory));
			if (parent.empty() || parent == directory)
				return MakePathError(
					ErrorCode::IOError, "create the directory", directory, "no parent directory exists");
			OX_TRY(CreateDirectoryTree(std::string(parent)));

			created = NativeFileSystem::MakeDirectory(directory);
			if (!created.IsOk())
				return created.GetError();
			if (created.GetValue() == NativeFileSystem::DirectoryCreation::ParentMissing)
			{
				return MakePathError(ErrorCode::IOError, "create the directory", directory,
					"its parent directory vanished while it was created");
			}
			return {};
		}

		bool IsNotFound(const Result<void>& result)
		{
			return !result.IsOk() && result.GetError().Code == ErrorCode::NotFound;
		}

	}

	namespace NativeFileSystem {

		std::string QuotePath(std::string_view path)
		{
			std::string quoted = "\"";
			size_t offset = 0;
			while (offset < path.size())
			{
				if (offset >= MaxQuotedPathBytes)
				{
					quoted += "...";
					break;
				}
				const CodePoint codePoint = DecodeUTF8(path, offset);
				if (codePoint.Length == 0 || codePoint.Value < 0x20 || codePoint.Value == 0x7F)
				{
					quoted += fmt::format("\\x{:02X}", GetByte(path, offset));
					++offset;
					continue;
				}
				quoted.append(path.substr(offset, codePoint.Length));
				offset += codePoint.Length;
			}
			quoted += '"';
			return quoted;
		}

		Error MakePathError(ErrorCode code, std::string_view action, std::string_view path, std::string_view reason)
		{
			return Error{ .Code = code, .Message = fmt::format("Cannot {} {}: {}", action, QuotePath(path), reason) };
		}

		RootForm GetRootForm(std::string_view path)
		{
			if (path.empty())
				return RootForm::None;
			if (HasDevicePrefix(path))
			{
				// "\\.\" and "\??\" reach the device and NT namespaces, and a "\\?\" path that names no volume or
				// share first the NT namespace too ("\\?\GLOBALROOT\...", "\\?\Global\..."): there a path can name a
				// volume or a share by forms that the rules below do not model (Win32 normalizes "\\.\C:\ " to "C:\"
				// and "\\.\X:\..\UNC\server\share" to a share; "\\?\GLOBALROOT\Device\Mup\server\share" is a share)
				const std::vector<std::string_view> segments = SplitAtSeparators(path.substr(4));
				const bool isExtendedLength = IsRootSeparator(path[1]) && path[2] == '?';
				if (!isExtendedLength || segments.empty() || !NamesVolumeOrShare(segments.front()))
					return RootForm::DeviceNamespace;
				// Windows passes the rest of "\\?\" as it is, so its root follows the volume ("C:", "Volume{...}") or
				// the share ("UNC\server\share")
				const bool isShare = EqualsIgnoringASCIICase(segments.front(), "UNC");
				return StaysAtRoot(segments, isShare ? 3 : 1) ? RootForm::FileSystemRoot : RootForm::None;
			}
			if (IsRootSeparator(path[0]))
			{
				// "//server/share" names the share's root; "/x" names a directory below "/", POSIX's root or, on
				// Windows, the current drive's
				const bool isShare = path.size() >= 2 && IsRootSeparator(path[1]);
				return StaysAtRoot(SplitAtSeparators(path), isShare ? 2 : 0) ? RootForm::FileSystemRoot
																			 : RootForm::None;
			}
			if (path.size() >= 2 && IsASCIILetter(path[0]) && path[1] == ':')
			{
				if (path.size() > 2 && IsRootSeparator(path[2]))
					return StaysAtRoot(SplitAtSeparators(path.substr(3)), 0) ? RootForm::FileSystemRoot
																			 : RootForm::None;
				// Without a separator the drive's working directory comes first, so a last segment that is empty, "."
				// or ".." names it or a directory above it, as "." and ".." do
				const std::vector<std::string_view> segments = SplitAtSeparators(path.substr(2));
				const bool isAlias = segments.empty() || segments.back() == "." || segments.back() == "..";
				return isAlias ? RootForm::DriveWorkingDirectory : RootForm::None;
			}
			return RootForm::None;
		}

	}

	namespace FileSystem {

		Result<Buffer> ReadFile(std::string_view path, uint64_t maxSize)
		{
			Result<Scope<File>> opened = File::OpenRead(path);
			if (!opened.IsOk())
				return opened.GetError();
			const File& file = *opened.GetValue();
			const uint64_t size = file.GetSize();
			if (size > maxSize)
			{
				return MakePathError(ErrorCode::ParseError, "read", file.GetPath(),
					fmt::format("the file holds {} bytes, more than the limit of {}", size, maxSize));
			}

			Buffer buffer(static_cast<size_t>(size));
			Result<size_t> read = file.ReadAt(0, buffer.GetBytes());
			if (!read.IsOk())
				return read.GetError();
			// A file that shrank since it was opened yields the bytes it still had
			if (read.GetValue() < buffer.GetSize())
				return Buffer::Copy(buffer.GetBytes().first(read.GetValue()));
			return buffer;
		}

		Result<void> WriteFileAtomic(
			std::string_view path, std::span<const std::byte> data, FilePermissions permissions)
		{
			Result<std::string> target = PrepareOSPath("write", path);
			if (!target.IsOk())
				return target.GetError();
			if (target.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::IOError, "write");

			constexpr std::string_view Function = "FileSystem::WriteFileAtomic";
			Result<TemporaryFile> temporary = CreateTemporaryFile(Function, target.GetValue(), permissions);
			if (!temporary.IsOk())
				return temporary.GetError();
			Result<void> written = WriteTemporaryFile(temporary.GetValue(), target.GetValue(), data);
			if (!written.IsOk())
			{
				DiscardTemporaryFile(temporary.GetValue());
				return written;
			}
			return CommitTemporaryFile(Function, temporary.GetValue(), target.GetValue());
		}

		Result<std::vector<DirectoryEntry>> ListDirectory(std::string_view path, bool recursive)
		{
			Result<std::string> root = PrepareEntryPath("list", path);
			if (!root.IsOk())
				return root.GetError();
			if (root.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::NotFound, "list");

			// A link at the listed path itself is followed
			Result<NativeHandle> opened = NativeFileSystem::OpenDirectory(root.GetValue());
			if (!opened.IsOk())
				return opened.GetError();

			// Depth first, holding the directories from the listed one down to the current one open: each subdirectory
			// is opened relative to its open parent without following a link, so one that is a link, or that another
			// process swaps for a link meanwhile, is never listed through, and neither is a directory above it that is
			// swapped after the listing entered it (on POSIX; KI-2.4-6 for Windows)
			std::vector<DirectoryEntry> entries;
			std::vector<ListingLevel> levels;
			levels.push_back(
				ListingLevel{ .Directory = ScopedNativeHandle(opened.GetValue()), .Path = root.GetValue() });
			while (!levels.empty())
			{
				ListingLevel& level = levels.back();
				if (!level.IsListed)
				{
					Result<std::vector<DirectoryEntry>> listed =
						NativeFileSystem::ReadOpenedDirectory(level.Directory.Get(), level.Path);
					if (!listed.IsOk())
						return listed.GetError();
					for (DirectoryEntry& entry : listed.GetValue())
					{
						// Never through a symbolic link: those are Symlink entries, never Directory ones
						if (recursive && entry.Type == FileType::Directory)
							level.Subdirectories.push_back(entry.Path);
						if (!level.Prefix.empty())
							entry.Path = JoinPath(level.Prefix, entry.Path);
						entries.push_back(std::move(entry));
					}
					level.IsListed = true;
					if (recursive)
						NativeFileSystem::RunTreeWalkHook(level.Path);
					continue;
				}
				if (level.Next == level.Subdirectories.size())
				{
					levels.pop_back();
					continue;
				}

				const std::string name = level.Subdirectories[level.Next++];
				std::string subdirectoryPath = JoinPath(level.Path, name);
				Result<NativeHandle> subdirectory =
					NativeFileSystem::OpenSubdirectory(level.Directory.Get(), name, subdirectoryPath);
				if (!subdirectory.IsOk())
				{
					// Removed, or replaced by a link or another entry, since its directory was listed: it is gone
					if (subdirectory.GetError().Code == ErrorCode::NotFound)
						continue;
					return subdirectory.GetError();
				}
				std::string prefix = JoinPath(level.Prefix, name);
				// level is not used after this push, which may move it
				levels.push_back(ListingLevel{ .Directory = ScopedNativeHandle(subdirectory.GetValue()),
					.Path = std::move(subdirectoryPath),
					.Prefix = std::move(prefix) });
			}

			// std::string compares bytes as unsigned char, so this is the byte order of the UTF-8 paths
			std::sort(entries.begin(), entries.end(),
				[](const DirectoryEntry& left, const DirectoryEntry& right) { return left.Path < right.Path; });
			return entries;
		}

		Result<FileInfo> GetInfo(std::string_view path)
		{
			Result<std::string> target = PrepareEntryPath("read the metadata of", path);
			if (!target.IsOk())
				return target.GetError();
			if (target.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::NotFound, "read the metadata of");
			return NativeFileSystem::GetInfo(target.GetValue());
		}

		bool Exists(std::string_view path)
		{
			return GetInfo(path).IsOk();
		}

		Result<void> CreateDirectories(std::string_view path)
		{
			Result<std::string> target = PrepareOSPath("create the directory", path);
			if (!target.IsOk())
				return target.GetError();
			const std::string_view directory = TrimTrailingSeparators(target.GetValue());
			if (directory.empty())
				return MakeEmptyPathError(ErrorCode::IOError, "create the directory");
			return CreateDirectoryTree(std::string(directory));
		}

		Result<void> Remove(std::string_view path)
		{
			Result<std::string> target = PrepareEntryPath("remove", path);
			if (!target.IsOk())
				return target.GetError();
			if (target.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::NotFound, "remove");
			OX_TRY(RefuseRoot("remove", path, target.GetValue()));
			NativeFileSystem::CheckTreeChange(
				"FileSystem::Remove", target.GetValue(), NativeFileSystem::TreeChange::Entry);
			return NativeFileSystem::RemoveEntry(target.GetValue());
		}

		Result<void> RemoveAll(std::string_view path)
		{
			Result<std::string> target = PrepareEntryPath("remove", path);
			if (!target.IsOk())
				return target.GetError();
			if (target.GetValue().empty())
				return {};
			OX_TRY(RefuseRoot("remove", path, target.GetValue()));
			// Everything that the removal takes lies below the entry, since no link is followed
			NativeFileSystem::CheckTreeChange(
				"FileSystem::RemoveAll", target.GetValue(), NativeFileSystem::TreeChange::Entry);
			// The OS code walks the tree through open directories, so a link is removed and never followed, also one
			// that replaces a directory during the removal (NativeFileSystem::RemoveTree)
			const Result<void> removed = NativeFileSystem::RemoveTree(target.GetValue());
			return IsNotFound(removed) ? Result<void>() : removed;
		}

		Result<void> Move(std::string_view from, std::string_view to)
		{
			Result<std::string> source = PrepareEntryPath("move", from);
			if (!source.IsOk())
				return source.GetError();
			Result<std::string> target = PrepareEntryPath("move a file to", to);
			if (!target.IsOk())
				return target.GetError();
			if (source.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::NotFound, "move");
			if (target.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::IOError, "move a file to");
			OX_TRY(RefuseRoot("move", from, source.GetValue()));
			OX_TRY(RefuseRoot("move a file to", to, target.GetValue()));
			NativeFileSystem::CheckTreeChange(
				"FileSystem::Move", source.GetValue(), NativeFileSystem::TreeChange::Entry);
			NativeFileSystem::CheckTreeChange(
				"FileSystem::Move", target.GetValue(), NativeFileSystem::TreeChange::Entry);

			Result<FileInfo> info = NativeFileSystem::GetInfo(source.GetValue());
			if (!info.IsOk())
				return info.GetError();
			if (info.GetValue().Type == FileType::Directory)
				return NativeFileSystem::Rename(source.GetValue(), target.GetValue(), false);

			// A file replaces a file, never a directory, which Windows would only refuse after its retries
			Result<FileInfo> existing = NativeFileSystem::GetInfo(target.GetValue());
			if (existing.IsOk() && existing.GetValue().Type == FileType::Directory)
			{
				return Error{ .Code = ErrorCode::IOError,
					.Message = fmt::format("Cannot move {} to {}: a directory is there", QuotePath(source.GetValue()),
						QuotePath(target.GetValue())) };
			}
			return NativeFileSystem::Rename(source.GetValue(), target.GetValue(), true);
		}

		Result<void> Copy(std::string_view from, std::string_view to, FilePermissions permissions)
		{
			Result<std::string> source = PrepareOSPath("copy", from);
			if (!source.IsOk())
				return source.GetError();
			Result<std::string> target = PrepareOSPath("write", to);
			if (!target.IsOk())
				return target.GetError();
			if (source.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::NotFound, "copy");
			if (target.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::IOError, "write");

			// Never through a link: OpenForReading refuses one at the source itself
			Result<NativeFileSystem::OpenedFile> opened = NativeFileSystem::OpenForReading(source.GetValue(), false);
			if (!opened.IsOk())
				return opened.GetError();
			const ScopedNativeHandle sourceFile(opened.GetValue().Handle);
			const uint64_t size = opened.GetValue().Size;

			Result<TemporaryFile> temporary = CreateTemporaryFile("FileSystem::Copy", target.GetValue(), permissions);
			if (!temporary.IsOk())
				return temporary.GetError();

			// The size at open is copied in blocks, at least one, so every copy runs the Write step
			std::vector<std::byte> block(static_cast<size_t>(std::min<uint64_t>(size, CopyBlockBytes)));
			uint64_t offset = 0;
			do
			{
				const std::span<std::byte> chunk = std::span<std::byte>(block).first(
					static_cast<size_t>(std::min<uint64_t>(size - offset, block.size())));
				Result<void> copied = ReadExactly(sourceFile.Get(), offset, chunk, source.GetValue());
				if (copied.IsOk())
					copied = WriteTemporaryFile(temporary.GetValue(), target.GetValue(), chunk);
				if (!copied.IsOk())
				{
					DiscardTemporaryFile(temporary.GetValue());
					return copied;
				}
				offset += chunk.size();
			} while (offset < size);

			return CommitTemporaryFile("FileSystem::Copy", temporary.GetValue(), target.GetValue());
		}

		Result<std::string> MakeAbsolute(std::string_view path)
		{
			Result<std::string> target = PrepareOSPath("make absolute", path);
			if (!target.IsOk())
				return target.GetError();
			if (target.GetValue().empty())
				return MakeEmptyPathError(ErrorCode::InvalidArgument, "make absolute");
			return NativeFileSystem::MakeAbsolute(target.GetValue());
		}

	}

	std::string JoinPath(std::string_view base, std::string_view path)
	{
		if (base.empty())
			return std::string(path);
		if (path.empty())
			return std::string(base);
		std::string joined;
		joined.reserve(base.size() + 1 + path.size());
		joined.append(base);
		if (base.back() != '/')
			joined += '/';
		joined.append(path);
		return joined;
	}

	std::string_view GetParentPath(std::string_view path)
	{
		const size_t separator = path.rfind('/');
		if (separator == std::string_view::npos)
			return {};
		// The root keeps its '/': "/x" gives "/", "C:/x" gives "C:/"
		if (separator == 0)
			return path.substr(0, 1);
		if (separator == 2 && path[1] == ':' && IsASCIILetter(path[0]))
			return path.substr(0, 3);
		return path.substr(0, separator);
	}

	std::string_view GetFileName(std::string_view path)
	{
		const size_t separator = path.rfind('/');
		return separator == std::string_view::npos ? path : path.substr(separator + 1);
	}

	std::string_view GetExtension(std::string_view path)
	{
		const std::string_view name = GetFileName(path);
		if (name == "." || name == "..")
			return {};
		const size_t dot = name.rfind('.');
		if (dot == std::string_view::npos || dot == 0)
			return {};
		return name.substr(dot);
	}

	std::string_view GetStem(std::string_view path)
	{
		const std::string_view name = GetFileName(path);
		return name.substr(0, name.size() - GetExtension(name).size());
	}

	struct AtomicFileWriter::Implementation
	{
		std::string Target = {};              // The target in its '/' form
		TemporaryFile Temporary = {};         // Open until the Flush step of Close or Commit; removed unless renamed
		std::optional<Error> FirstError = {}; // Write, Close and Commit return it after any failure
		bool IsClosed = false;                // Close has run, so Commit runs only the Replace and SyncDirectory steps
		bool HasCommitStarted = false;
	};

	Result<Scope<AtomicFileWriter>> AtomicFileWriter::Create(std::string_view path, FilePermissions permissions)
	{
		Result<std::string> target = PrepareOSPath("write", path);
		if (!target.IsOk())
			return target.GetError();
		if (target.GetValue().empty())
			return MakeEmptyPathError(ErrorCode::IOError, "write");

		Result<TemporaryFile> temporary =
			CreateTemporaryFile("AtomicFileWriter::Create", target.GetValue(), permissions);
		if (!temporary.IsOk())
			return temporary.GetError();

		Scope<AtomicFileWriter> writer(new AtomicFileWriter());
		writer->m_Path = std::string(path);
		writer->m_Implementation = CreateScope<Implementation>();
		writer->m_Implementation->Target = std::move(target.GetValue());
		writer->m_Implementation->Temporary = std::move(temporary.GetValue());
		return writer;
	}

	AtomicFileWriter::~AtomicFileWriter()
	{
		if (m_Implementation != nullptr)
			DiscardTemporaryFile(m_Implementation->Temporary);
	}

	Result<void> AtomicFileWriter::Write(std::span<const std::byte> data)
	{
		OX_CORE_ASSERT(!m_Implementation->HasCommitStarted, "AtomicFileWriter::Write after Commit for {}", m_Path);
		OX_CORE_ASSERT(!m_Implementation->IsClosed, "AtomicFileWriter::Write after Close for {}", m_Path);
		if (m_Implementation->FirstError.has_value())
			return *m_Implementation->FirstError;
		const Result<void> written = WriteTemporaryFile(m_Implementation->Temporary, m_Implementation->Target, data);
		if (!written.IsOk())
			m_Implementation->FirstError = written.GetError();
		return written;
	}

	Result<void> AtomicFileWriter::Close()
	{
		OX_CORE_ASSERT(!m_Implementation->HasCommitStarted, "AtomicFileWriter::Close after Commit for {}", m_Path);
		OX_CORE_ASSERT(!m_Implementation->IsClosed, "AtomicFileWriter::Close called twice for {}", m_Path);
		m_Implementation->IsClosed = true;
		if (m_Implementation->FirstError.has_value())
		{
			// An earlier Write failed, so Commit can only return that error: release the file now, not at destruction
			DiscardTemporaryFile(m_Implementation->Temporary);
			return *m_Implementation->FirstError;
		}
		const Result<void> flushed = FlushTemporaryFile(m_Implementation->Temporary, m_Implementation->Target);
		if (!flushed.IsOk())
			m_Implementation->FirstError = flushed.GetError();
		return flushed;
	}

	Result<void> AtomicFileWriter::Commit()
	{
		OX_CORE_ASSERT(!m_Implementation->HasCommitStarted, "AtomicFileWriter::Commit called twice for {}", m_Path);
		m_Implementation->HasCommitStarted = true;
		if (m_Implementation->FirstError.has_value())
			return *m_Implementation->FirstError;
		// Close ran the Flush step already
		const Result<void> committed = m_Implementation->IsClosed
			? ReplaceWithTemporaryFile(
				  "AtomicFileWriter::Commit", m_Implementation->Temporary, m_Implementation->Target)
			: CommitTemporaryFile("AtomicFileWriter::Commit", m_Implementation->Temporary, m_Implementation->Target);
		if (!committed.IsOk())
			m_Implementation->FirstError = committed.GetError();
		return committed;
	}

	AtomicFileWriter::AtomicFileWriter() = default;

	struct File::Implementation
	{
		NativeHandle Handle = NativeFileSystem::InvalidHandle;
	};

	Result<Scope<File>> File::OpenRead(std::string_view path)
	{
		Result<std::string> source = PrepareOSPath("open", path);
		if (!source.IsOk())
			return source.GetError();
		if (source.GetValue().empty())
			return MakeEmptyPathError(ErrorCode::NotFound, "open");
		Result<NativeFileSystem::OpenedFile> opened = NativeFileSystem::OpenForReading(source.GetValue(), true);
		if (!opened.IsOk())
			return opened.GetError();

		Scope<File> file(new File());
		file->m_Path = std::string(path);
		file->m_Size = opened.GetValue().Size;
		file->m_Implementation = CreateScope<Implementation>();
		file->m_Implementation->Handle = opened.GetValue().Handle;
		return file;
	}

	File::~File()
	{
		if (m_Implementation != nullptr)
			NativeFileSystem::Close(m_Implementation->Handle);
	}

	Result<size_t> File::ReadAt(uint64_t offset, std::span<std::byte> destination) const
	{
		if (offset >= m_Size)
			return size_t{ 0 };
		const size_t count = static_cast<size_t>(std::min<uint64_t>(destination.size(), m_Size - offset));
		size_t filled = 0;
		while (filled < count)
		{
			Result<size_t> read = NativeFileSystem::ReadAt(
				m_Implementation->Handle, offset + filled, destination.subspan(filled, count - filled), m_Path);
			if (!read.IsOk())
				return read.GetError();
			// The file shrank since it was opened: its end came early
			if (read.GetValue() == 0)
				break;
			filled += read.GetValue();
		}
		return filled;
	}

	File::File() = default;

	Result<void> ProjectPathSet::Insert(std::string_view path)
	{
		OX_TRY(ValidateProjectPath(path));
		const std::string keys = MakeFoldedKeys(path);
		const std::optional<std::string_view> equivalent = FindFoldedEquivalent(m_Paths, path, keys);
		if (equivalent.has_value() && *equivalent != path)
			return MakeCaseCollisionError(path, *equivalent);
		const std::string_view pathKey = std::string_view(keys).substr(0, path.size());
		if (m_Paths.contains(pathKey))
		{
			return Error{ .Code = ErrorCode::Conflict,
				.Message = fmt::format("The project path {} is already in the set", QuotePath(path)) };
		}

		// Nothing is added before every check has passed. A directory that the set holds already is spelled alike.
		for (size_t separator = path.find('/'); separator != std::string_view::npos;
			separator = path.find('/', separator + 1))
		{
			m_Paths.try_emplace(keys.substr(0, separator + 1), path.substr(0, separator));
		}
		m_Paths.try_emplace(std::string(pathKey), path);
		return {};
	}

	bool ProjectPathSet::Contains(std::string_view path) const
	{
		// A directory's key ends in '/' and its value does not, so only a path of the set matches
		const auto entry = m_Paths.find(FoldPath(path));
		return entry != m_Paths.end() && entry->second == path;
	}

	std::optional<std::string_view> ProjectPathSet::FindEquivalent(std::string_view path) const
	{
		// Only a project path has an equivalent, so a key of a directory never answers for a path that ends in '/'
		if (!ValidateProjectPath(path).IsOk())
			return std::nullopt;
		return FindFoldedEquivalent(m_Paths, path, MakeFoldedKeys(path));
	}

	Result<void> ValidateProjectPath(std::string_view path)
	{
		if (path.empty())
		{
			return MakeProjectPathError(ErrorCode::InvalidArgument, path, "is empty",
				"Name the file relative to the project root, such as \"Assets/Player.lua\"");
		}
		OX_TRY(CheckProjectPathIsRelative(path));
		if (path.size() > MaxProjectPathBytes)
		{
			return MakeProjectPathError(ErrorCode::InvalidArgument, path,
				fmt::format("is {} bytes long; the limit is {}", path.size(), MaxProjectPathBytes), "");
		}
		OX_TRY(CheckProjectPathCharacters(path));
		return CheckProjectPathSegments(path);
	}

	Result<void> ValidateProjectPath(std::string_view path, const ProjectPathSet& paths)
	{
		OX_TRY(ValidateProjectPath(path));
		// As Insert decides, the directories of path included
		const std::optional<std::string_view> equivalent = paths.FindEquivalent(path);
		if (equivalent.has_value() && *equivalent != path)
			return MakeCaseCollisionError(path, *equivalent);
		return {};
	}

#ifndef OX_DIST
	namespace Detail {

		void SetAtomicWriteFaultHook(AtomicWriteFaultHook hook)
		{
			s_AtomicWriteFaultHook.store(hook);
		}

	}

	void NativeFileSystem::SetTreeWalkHook(TreeWalkHook hook)
	{
		s_TreeWalkHook.store(hook);
	}
#endif

	void NativeFileSystem::RunTreeWalkHook([[maybe_unused]] std::string_view directory)
	{
#ifndef OX_DIST
		const TreeWalkHook hook = s_TreeWalkHook.load();
		if (hook != nullptr)
			hook(directory);
#endif
	}

}
