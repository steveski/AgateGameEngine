#include "oxpch.h"

#include "Onyx/Core/Internal/Reflection/FieldValues.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>

namespace Onyx::Utils {

	namespace {

		template<typename Integer>
		uint64_t ReadUnsigned(const void* address)
		{
			Integer value = 0;
			std::memcpy(&value, address, sizeof(value));
			return value;
		}

		template<typename Integer>
		void WriteUnsigned(void* address, uint64_t value)
		{
			OX_CORE_ASSERT(value <= std::numeric_limits<Integer>::max(), "The enum value {} does not fit in {} bytes",
				value, sizeof(Integer));
			const auto narrowed = static_cast<Integer>(value);
			std::memcpy(address, &narrowed, sizeof(narrowed));
		}

	}

	uint64_t ReadEnumValue(const void* address, size_t valueSize)
	{
		// The object has the enum's type, so it is read through its bytes (std::memcpy), never through another type
		switch (valueSize)
		{
			case 1:
				return ReadUnsigned<uint8_t>(address);
			case 2:
				return ReadUnsigned<uint16_t>(address);
			case 4:
				return ReadUnsigned<uint32_t>(address);
			case 8:
				return ReadUnsigned<uint64_t>(address);
			default:
				OX_CORE_ASSERT(false, "An enum of {} bytes is not reflectable", valueSize);
				return 0;
		}
	}

	void WriteEnumValue(void* address, size_t valueSize, uint64_t value)
	{
		switch (valueSize)
		{
			case 1:
				WriteUnsigned<uint8_t>(address, value);
				break;
			case 2:
				WriteUnsigned<uint16_t>(address, value);
				break;
			case 4:
				WriteUnsigned<uint32_t>(address, value);
				break;
			case 8:
				WriteUnsigned<uint64_t>(address, value);
				break;
			default:
				OX_CORE_ASSERT(false, "An enum of {} bytes is not reflectable", valueSize);
				break;
		}
	}

	FloatBounds GetFloatBounds(const FieldInfo& field)
	{
		FloatBounds bounds;
		if (field.Minimum.has_value())
		{
			bounds.Minimum = std::max(*field.Minimum, -FloatRangeLimit);
			bounds.MinimumExclusive = field.MinimumExclusive;
		}
		if (field.Maximum.has_value())
			bounds.Maximum = std::min(*field.Maximum, FloatRangeLimit);
		return bounds;
	}

	IntegerBounds GetIntegerTypeRange(FieldKind kind, size_t valueSize)
	{
		OX_CORE_ASSERT((kind == FieldKind::Int || kind == FieldKind::UInt) && (valueSize == 4 || valueSize == 8),
			"An integer field is a 4- or 8-byte Int or UInt");
		IntegerBounds bounds;
		if (kind == FieldKind::Int)
		{
			bounds.Minimum = valueSize == 4 ? std::numeric_limits<int32_t>::min() : -MaxSafeInteger;
			bounds.Maximum = valueSize == 4 ? std::numeric_limits<int32_t>::max() : MaxSafeInteger;
		}
		else
		{
			bounds.Minimum = 0;
			bounds.Maximum = valueSize == 4 ? std::numeric_limits<uint32_t>::max() : MaxSafeInteger;
		}
		return bounds;
	}

	IntegerBounds GetIntegerBounds(const FieldInfo& field)
	{
		// FieldBuilder::Range asserts integral bounds within the type's range, so the conversions are exact
		IntegerBounds bounds = GetIntegerTypeRange(GetValueKind(field), field.ValueSize);
		if (field.Minimum.has_value())
		{
			bounds.Minimum = std::max(bounds.Minimum, static_cast<int64_t>(*field.Minimum));
			bounds.MinimumExclusive = field.MinimumExclusive;
		}
		if (field.Maximum.has_value())
			bounds.Maximum = std::min(bounds.Maximum, static_cast<int64_t>(*field.Maximum));
		return bounds;
	}

}
