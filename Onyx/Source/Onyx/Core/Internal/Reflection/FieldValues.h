#pragma once

#include "Onyx/Core/Base.h"
#include "Onyx/Core/Internal/JSONNumber.h"
#include "Onyx/Core/Reflection.h"

#include <cstddef>
#include <cstdint>

// Type-erased access to reflected members and their numeric bounds (Core.md §2.5, §2.6), shared by Core's reflected
// JSON reader, writer and schema generator. The float and integer limits (FloatRangeLimit, MaxSafeInteger) and the
// float bound check (IsWithinFloatBounds) come from Internal/JSONNumber.h, which JSONObjectReader shares.
// Module-private (Arch D28). Thread-safe: pure functions.
namespace Onyx::Utils {

	// The kind of the value that field stores: OptionalKind for an Optional field, else Kind
	inline FieldKind GetValueKind(const FieldInfo& field)
	{
		return field.Kind == FieldKind::Optional ? field.OptionalKind : field.Kind;
	}

	// The member of field within instance, an instance of the field's type
	inline void* GetMemberAddress(void* instance, const FieldInfo& field)
	{
		return static_cast<std::byte*>(instance) + field.Offset;
	}

	inline const void* GetMemberAddress(const void* instance, const FieldInfo& field)
	{
		return static_cast<const std::byte*>(instance) + field.Offset;
	}

	// The value of an enum object of valueSize bytes (1, 2, 4 or 8; asserted) at address. Reflected enums are dense
	// from 0, so the value is never negative.
	uint64_t ReadEnumValue(const void* address, size_t valueSize);
	// Stores value into the enum object of valueSize bytes at address; asserts that it fits
	void WriteEnumValue(void* address, size_t valueSize, uint64_t value);

	// The bounds of Float components (Float, Vec2-4 and Color3/4, also wrapped in Optional): the declared Range,
	// within ±FloatRangeLimit
	FloatBounds GetFloatBounds(const FieldInfo& field);

	// The bounds of Int and UInt values, inclusive unless MinimumExclusive
	struct IntegerBounds
	{
		int64_t Minimum = 0;
		int64_t Maximum = 0;
		bool MinimumExclusive = false; // Minimum itself is excluded (MinimumExclusive with a declared minimum)
	};

	// The range of the value type alone: int32_t, uint32_t, and ±MaxSafeInteger for the 64-bit types (UInt from 0);
	// kind is Int or UInt and valueSize 4 or 8 (asserted)
	IntegerBounds GetIntegerTypeRange(FieldKind kind, size_t valueSize);
	// The effective bounds of an Int or UInt field, also wrapped in Optional: its type's range intersected with the
	// declared Range
	IntegerBounds GetIntegerBounds(const FieldInfo& field);

}
