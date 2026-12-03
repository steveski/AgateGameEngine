#include "oxpch.h"

#include "Onyx/Core/Result.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace Onyx {

	std::string_view GetErrorCodeName(ErrorCode code)
	{
		switch (code)
		{
			case ErrorCode::InvalidArgument:
				return "InvalidArgument";
			case ErrorCode::NotFound:
				return "NotFound";
			case ErrorCode::WrongMode:
				return "WrongMode";
			case ErrorCode::Conflict:
				return "Conflict";
			case ErrorCode::Busy:
				return "Busy";
			case ErrorCode::ScriptError:
				return "ScriptError";
			case ErrorCode::IOError:
				return "IOError";
			case ErrorCode::Cancelled:
				return "Cancelled";
			case ErrorCode::Unsupported:
				return "Unsupported";
			case ErrorCode::Unauthorized:
				return "Unauthorized";
			case ErrorCode::PathOutsideProject:
				return "PathOutsideProject";
			case ErrorCode::ParseError:
				return "ParseError";
			case ErrorCode::VersionTooNew:
				return "VersionTooNew";
			case ErrorCode::GPUError:
				return "GPUError";
			case ErrorCode::Internal:
				return "Internal";
		}
		OX_CORE_ASSERT(false, "ErrorCode {} has no name", static_cast<uint32_t>(code));
		return "Internal";
	}

	int32_t GetWireCode(ErrorCode code)
	{
		// JSON-RPC's own codes for invalid params and internal errors, application codes for the rest (Arch §12.2)
		switch (code)
		{
			case ErrorCode::InvalidArgument:
				return -32602;
			case ErrorCode::NotFound:
				return 1001;
			case ErrorCode::WrongMode:
				return 1002;
			case ErrorCode::Conflict:
				return 1003;
			case ErrorCode::Busy:
				return 1004;
			case ErrorCode::ScriptError:
				return 1005;
			case ErrorCode::IOError:
				return 1006;
			case ErrorCode::Cancelled:
				return 1007;
			case ErrorCode::Unsupported:
				return 1008;
			case ErrorCode::Unauthorized:
				return 1009;
			case ErrorCode::PathOutsideProject:
				return 1010;
			case ErrorCode::ParseError:
				return 1011;
			case ErrorCode::VersionTooNew:
				return 1012;
			case ErrorCode::GPUError:
				return 1013;
			case ErrorCode::Internal:
				return -32603;
		}
		OX_CORE_ASSERT(false, "ErrorCode {} has no wire code", static_cast<uint32_t>(code));
		return -32603;
	}

	std::string Error::ToString() const
	{
		std::string text(GetErrorCodeName(Code));
		if (!Message.empty())
		{
			text += ": ";
			text += Message;
		}
		if (!Pointer.empty())
		{
			text += " (at ";
			text += Pointer;
			text += ')';
		}
		if (!Hint.empty())
		{
			text += ". Hint: ";
			text += Hint;
		}
		return text;
	}

}
