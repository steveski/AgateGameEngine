#pragma once

#include "Onyx/Core/Assert.h"
#include "Onyx/Core/Base.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace Onyx {

	// What failed, by cause (Arch §7, §12.2). The values are stable: JSON-RPC wire codes and error.data.Kind derive
	// from them (GetWireCode, GetErrorCodeName). Validation failures carry the caller's code (Arch D33).
	enum class ErrorCode : uint16_t
	{
		InvalidArgument = 1, // -32602: command params or Lua arguments fail validation
		NotFound,            // 1001: entity, asset, file, VFS path
		WrongMode,           // 1002: command not allowed in this mode
		Conflict,            // 1003: same ID with other content, revision, case collision
		Busy,                // 1004: human drag in progress
		ScriptError,         // 1005: Lua compile or runtime error
		IOError,             // 1006: OS read, write or spawn failure
		Cancelled,           // 1007: rpc.cancel, Stop during play.step
		Unsupported,         // 1008: stub, --gpu none, disabled user config
		Unauthorized,        // 1009: missing or wrong session token
		PathOutsideProject,  // 1010: "..", absolute path, symlink
		ParseError,          // 1011: bad JSON or file content (any document), corrupt pak
		VersionTooNew,       // 1012: FormatVersion above the supported one
		GPUError,            // 1013: device or feature failure
		Internal             // -32603: bug caught at a boundary
	};

	// The enumerator name ("NotFound"), which is error.data.Kind on the wire
	std::string_view GetErrorCodeName(ErrorCode code);
	// The JSON-RPC error code of Arch §12.2: -32602, 1001-1013 or -32603
	int32_t GetWireCode(ErrorCode code);

	// A failure caused by data or the environment, never by a programmer error (Arch §7)
	struct Error
	{
		ErrorCode Code = ErrorCode::Internal;
		std::string Message = {}; // One sentence naming the offending file, field or entity
		std::string Pointer = {}; // Optional RFC 6901 JSON Pointer into the input that caused it
		std::string Hint = {};    // Optional: how to fix it

		// "NotFound: <Message> (at <Pointer>). Hint: <Hint>", without the parts whose fields are empty
		std::string ToString() const;
	};

	// Value or Error for failures caused by data or the environment, never for programmer errors (Arch §7). Implicitly
	// constructed from a T or an Error, so "return value;" and "return Error{ ... };" both work. There is no converting
	// constructor: a value that needs a user-defined conversion into T is converted first ("return
	// Scope<VFSFile>(CreateScope<DirectoryFile>());", "return std::string("text");"), and an arithmetic conversion
	// into T stays at the call site, where -Wconversion and -Wsign-conversion report it. The accessors assert the
	// matching state. Thread-compatible like T.
	template<typename T>
	class [[nodiscard]] Result
	{
	public:
		static_assert(!std::is_same_v<std::remove_cv_t<T>, Error>, "A Result cannot hold an Error as its value");
		static_assert(!std::is_reference_v<T> && !std::is_array_v<T>, "A Result holds a value type");

		Result(T value)
			: m_Storage(std::in_place_index<0>, std::move(value))
		{}

		Result(Error error)
			: m_Storage(std::in_place_index<1>, std::move(error))
		{}

		bool IsOk() const { return m_Storage.index() == 0; }

		T& GetValue() &
		{
			OX_CORE_ASSERT(IsOk(), "Result::GetValue on an error: {}", std::get<1>(m_Storage).ToString());
			return std::get<0>(m_Storage);
		}

		const T& GetValue() const&
		{
			OX_CORE_ASSERT(IsOk(), "Result::GetValue on an error: {}", std::get<1>(m_Storage).ToString());
			return std::get<0>(m_Storage);
		}

		// Moves the value out of an rvalue Result, so a temporary never yields a dangling reference
		T GetValue() &&
		{
			OX_CORE_ASSERT(IsOk(), "Result::GetValue on an error: {}", std::get<1>(m_Storage).ToString());
			return std::move(std::get<0>(m_Storage));
		}

		const Error& GetError() const
		{
			OX_CORE_ASSERT(!IsOk(), "Result::GetError on a value");
			return std::get<1>(m_Storage);
		}
	private:
		std::variant<T, Error> m_Storage;
	};

	// Success or Error: Result<void>() succeeds
	template<>
	class [[nodiscard]] Result<void>
	{
	public:
		Result() = default;

		Result(Error error)
			: m_Error(std::move(error))
		{}

		bool IsOk() const { return !m_Error.has_value(); }

		const Error& GetError() const
		{
			OX_CORE_ASSERT(!IsOk(), "Result::GetError on a success");
			return m_Error.value(); // NOLINT(bugprone-unchecked-optional-access): asserted above
		}
	private:
		std::optional<Error> m_Error;
	};

}
