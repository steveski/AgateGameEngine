#include "oxpch.h"

#include "Onyx/Scene/ComponentRegistry.h"

#include "Onyx/Asset/AssetReference.h"
#include "Onyx/Asset/AssetRegistry.h"
#include "Onyx/Asset/AssetType.h"
#include "Onyx/Core/JSONReader.h"
#include "Onyx/Core/Log.h"
#include "Onyx/Core/Reflection.h"
#include "Onyx/Scene/EnTT.h"
#include "Onyx/Scene/Entity.h"
#include "Onyx/Scene/Internal/Core/SceneStringRule.h"
#include "Onyx/Scene/Scene.h"
#include "Onyx/Scene/SceneSerializer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The component registry (Design/Scene.md §4): one descriptor per component of AllComponents, built from the typed
// Entity templates, and the context rules that every descriptor read applies after Core's strict reader. Reads go
// into a temporary and store only a valid value; they never log, and report every problem in the context's
// ReadDiagnostics with the context's code (Arch D33).
namespace Onyx {

	namespace {

		using ComponentValidator = void (*)(Entity entity, const std::string& pointer, SceneReadContext& context);

		constexpr size_t ComponentCount = GetComponentCount(AllComponents{});

		// The largest magnitude of a Script Integer field: 2^53 - 1, the integer range of Core's JSON reader (Core.md
		// §2.5), within which every JSON number converts to a Lua integer exactly
		constexpr int64_t MaxSafeInteger = 9'007'199'254'740'991;

		// What the text of a message quotes as it is: input that passes this rule; other input is escaped
		constexpr Utils::SceneStringRule QuotableText = { .MaximumLength = 64 };

		// A Script.Fields name is a script property's name (Design/Scripting.md §5.2)
		constexpr Utils::SceneStringRule ScriptFieldNameRule = { .Subject = "A Script.Fields name",
			.Hint = "A Script.Fields name is a property name of the script: UTF-8 without control characters "
					"(U+0000-U+001F, U+007F-U+009F)",
			.MinimumLength = 1 };

		// Where the value of one read came from, which decides how an unknown asset handle or physics layer counts
		// (Scene.md §4, §9)
		struct ReadOrigin
		{
			const JSON* Supplied = nullptr; // The caller's object (FromJSON's value, a merge patch); null in Validate
			bool IsWhole = false;           // FromJSON: the value sets every field, an omitted one to its default
			bool IsValidation = false;      // Validate: every unknown handle and layer is an error
		};

		// How a string field is checked after Core's reader (Scene.md §3.3)
		enum class StringRuleKind : uint8_t
		{
			Plain,       // The string rule with the field's code point bounds
			MultiLine,   // The same with '\n' allowed: UIText.Text (Arch §10.3)
			Tag,         // Scene::ValidateTag: Tag.Tags
			PhysicsLayer // The string rule, then one of context.PhysicsLayers: RigidBody.Layer (§9)
		};

		// The descriptors in ordinal name order, the Validate step of each and the position of each component of
		// AllComponents among them
		struct ComponentTable
		{
			std::array<ComponentDescriptor, ComponentCount> Descriptors = {};
			std::array<ComponentValidator, ComponentCount> Validators = {};
			std::array<size_t, ComponentCount> PositionByListIndex = {};
		};

		const ComponentTable& GetTable();

		// ---- Messages and diagnostics

		// "null", "a boolean", "an integer", "a number", "a string", "an array" or "an object", as Core's readers say
		std::string_view DescribeJSONType(const JSON& value)
		{
			switch (value.type())
			{
				case JSON::value_t::null:
					return "null";
				case JSON::value_t::boolean:
					return "a boolean";
				case JSON::value_t::number_integer:
				case JSON::value_t::number_unsigned:
					return "an integer";
				case JSON::value_t::number_float:
					return "a number";
				case JSON::value_t::string:
					return "a string";
				case JSON::value_t::array:
					return "an array";
				case JSON::value_t::object:
					return "an object";
				case JSON::value_t::binary:
					return "binary data";
				case JSON::value_t::discarded:
				default:
					return "a discarded value";
			}
		}

		// A number as its text ("2.5", "nan"), any other value as its type
		std::string DescribeJSONValue(const JSON& value)
		{
			if (value.is_number_unsigned())
				return fmt::format("{}", value.get<uint64_t>());
			if (value.is_number_integer())
				return fmt::format("{}", value.get<int64_t>());
			if (value.is_number_float())
				return fmt::format("{}", value.get<double>());
			return std::string(DescribeJSONType(value));
		}

		// Input text for a message: in single quotes when it is short, well-formed UTF-8 without control characters,
		// else escaped by fmt's debug form, so a message never copies ill-formed bytes, which the canonical writer
		// refuses
		std::string QuoteInput(std::string_view text)
		{
			if (Utils::ValidateSceneString(text, QuotableText, {}, ErrorCode::InvalidArgument).IsOk())
				return fmt::format("'{}'", text);
			constexpr size_t MaxEscapedBytes = 64;
			if (text.size() <= MaxEscapedBytes)
				return fmt::format("{:?}", text);
			return fmt::format("{:?}...", text.substr(0, MaxEscapedBytes));
		}

		// "a, b and c"
		std::string JoinNames(std::span<const std::string_view> names)
		{
			std::string joined;
			for (size_t index = 0; index < names.size(); index++)
			{
				if (index > 0)
					joined += index + 1 == names.size() ? " and " : ", ";
				joined += names[index];
			}
			return joined;
		}

		// "'Crate' (0a9b8c7d6e5f4a3b)"; an entity's name always passes the string rule
		std::string DescribeEntity(Entity entity)
		{
			return fmt::format("'{}' ({})", entity.GetName(), entity.GetUUID().ToString());
		}

		// An asset for a message: its reference path when the registry knows it, else its handle
		std::string DescribeAsset(AssetHandle handle, const SceneReadContext& context)
		{
			if (context.Assets != nullptr)
			{
				std::string path = context.Assets->GetReferencePath(handle);
				if (!path.empty())
					return path;
			}
			return handle.ToString();
		}

		// Appends error to the diagnostics, its message prefixed with the source name as Core's FromDocument does.
		// Errors beyond ReadDiagnostics::MaxErrors are dropped: the read fails either way, and every caller tracks
		// failure itself.
		void AddError(SceneReadContext& context, Error error)
		{
			if (context.Diagnostics.Errors.size() >= ReadDiagnostics::MaxErrors)
				return;
			if (!context.SourceName.empty())
				error.Message = fmt::format("{}: {}", context.SourceName, error.Message);
			context.Diagnostics.Errors.push_back(std::move(error));
		}

		void AddWarning(SceneReadContext& context, Error warning)
		{
			if (!context.SourceName.empty())
				warning.Message = fmt::format("{}: {}", context.SourceName, warning.Message);
			context.Diagnostics.Warnings.push_back(std::move(warning));
		}

		// ---- Context rules

		// Whether supplied, the caller's object, sets key to a value other than null
		bool IsSupplied(const JSON* supplied, const std::string& key)
		{
			if (supplied == nullptr || !supplied->is_object())
				return false;
			const auto found = supplied->find(key);
			return found != supplied->end() && !found->is_null();
		}

		// Whether the caller's input sets the field key: a whole value sets every field, and a merge patch the keys
		// that it holds, null included, since null resets a field to its default
		bool IsFieldSet(const ReadOrigin& origin, const std::string& key)
		{
			if (origin.IsWhole)
				return true;
			return origin.Supplied != nullptr && origin.Supplied->is_object() && origin.Supplied->contains(key);
		}

		// The object that the caller's object holds at key, or nullptr
		const JSON* FindSuppliedObject(const JSON* supplied, const std::string& key)
		{
			if (supplied == nullptr || !supplied->is_object())
				return nullptr;
			const auto found = supplied->find(key);
			return found != supplied->end() && found->is_object() ? &*found : nullptr;
		}

		// The member of field within instance (Core.md §2.6: generic code reaches members through Offset and Kind)
		const void* GetMemberAddress(const void* instance, const FieldInfo& field)
		{
			return static_cast<const std::byte*>(instance) + field.Offset;
		}

		StringRuleKind GetStringRuleKind(const TypeInfo& type, const FieldInfo& field)
		{
			if (&type == &GetTypeInfo<UITextComponent>() && field.Name == "Text")
				return StringRuleKind::MultiLine;
			if (&type == &GetTypeInfo<TagComponent>() && field.Name == "Tags")
				return StringRuleKind::Tag;
			if (&type == &GetTypeInfo<RigidBodyComponent>() && field.Name == "Layer")
				return StringRuleKind::PhysicsLayer;
			return StringRuleKind::Plain;
		}

		// The hint of a string field's rule: "UIText.Text is UTF-8 without control characters (...) other than \n"
		std::string MakeStringHint(const TypeInfo& type, const FieldInfo& field, bool allowsLineFeed)
		{
			std::string hint = fmt::format(
				"{}.{} is UTF-8 without control characters (U+0000-U+001F, U+007F-U+009F)", type.GetName(), field.Name);
			if (allowsLineFeed)
				hint += " other than \\n, which starts a new line";
			const uint32_t minimum = field.MinimumLength.value_or(0);
			if (field.MaximumLength.has_value())
				hint += fmt::format(", {} to {} code points long", minimum, *field.MaximumLength);
			else if (minimum > 0)
				hint += fmt::format(", at least {} code points long", minimum);
			return hint;
		}

		// RigidBody.Layer names one of the project's physics layers (Design/Scene.md §9). An unknown layer is an error
		// with the context code in Validate, under ParseError (a load error, Physics.md's failure table) and, under
		// InvalidArgument, where the caller's input sets Layer (isSet). A layer that the component already held is
		// kept with a NotFound warning instead, so it never fails an unrelated patch, as decision Q-n keeps a held
		// asset handle; physics treats it as Default.
		bool CheckPhysicsLayer(std::string_view layer, const std::string& pointer, bool isSet, const ReadOrigin& origin,
			SceneReadContext& context)
		{
			if (std::find(context.PhysicsLayers.begin(), context.PhysicsLayers.end(), layer)
				!= context.PhysicsLayers.end())
				return true;
			const std::vector<std::string_view> layers(context.PhysicsLayers.begin(), context.PhysicsLayers.end());
			std::string message =
				fmt::format("RigidBody.Layer names the physics layer '{}', which the project does not define", layer);
			std::string hint = layers.empty()
				? std::string("The project defines no physics layers")
				: fmt::format(
					  "The project's physics layers are {} (ProjectSettings Physics.Layers)", JoinNames(layers));
			if (!origin.IsValidation && context.Code == ErrorCode::InvalidArgument && !isSet)
			{
				message += "; the layer is kept and physics treats it as Default until the project defines it";
				AddWarning(context,
					Error{ .Code = ErrorCode::NotFound,
						.Message = std::move(message),
						.Pointer = pointer,
						.Hint = std::move(hint) });
				return true;
			}
			if (const std::optional<std::string_view> closest = FindClosestName(layer, layers); closest.has_value())
				message += fmt::format("; did you mean '{}'?", *closest);
			AddError(context,
				Error{
					.Code = context.Code, .Message = std::move(message), .Pointer = pointer, .Hint = std::move(hint) });
			return false;
		}

		// The string rule of one string of field (Scene.md §3.3); a layer must also be one of the project's, where
		// isSet and origin decide how an unknown one counts
		bool CheckString(const TypeInfo& type, const FieldInfo& field, std::string_view text,
			const std::string& subject, const std::string& pointer, bool isSet, const ReadOrigin& origin,
			SceneReadContext& context)
		{
			const StringRuleKind kind = GetStringRuleKind(type, field);
			Result<void> checked;
			if (kind == StringRuleKind::Tag)
				checked = Scene::ValidateTag(text, pointer, context.Code);
			else
			{
				const bool allowsLineFeed = kind == StringRuleKind::MultiLine;
				const std::string hint = MakeStringHint(type, field, allowsLineFeed);
				const Utils::SceneStringRule rule = { .Subject = subject,
					.Hint = hint,
					.MinimumLength = field.MinimumLength.value_or(0),
					.MaximumLength = field.MaximumLength.value_or(std::numeric_limits<uint32_t>::max()),
					.AllowsLineFeed = allowsLineFeed };
				checked = Utils::ValidateSceneString(text, rule, pointer, context.Code);
			}
			if (!checked.IsOk())
			{
				AddError(context, checked.GetError());
				return false;
			}
			if (kind == StringRuleKind::PhysicsLayer)
				return CheckPhysicsLayer(text, pointer, isSet, origin, context);
			return true;
		}

		// The Arch §9.1 rule for a handle that a read produced (Scene.md §4). With a registry, a registered handle must
		// name an asset of assetTypeName ("" accepts any); an unknown one is a NotFound error in Validate and, under
		// InvalidArgument, where the caller supplied it; anywhere else it is kept with a warning. Without a registry
		// nothing is checked.
		bool CheckAssetHandle(AssetHandle handle, std::string_view assetTypeName, const std::string& subject,
			const std::string& pointer, bool isSupplied, const ReadOrigin& origin, SceneReadContext& context)
		{
			if (!handle.IsValid() || context.Assets == nullptr)
				return true;
			const std::optional<AssetType> expected =
				assetTypeName.empty() ? std::optional<AssetType>(AssetType::None) : ParseAssetType(assetTypeName);
			OX_CORE_ASSERT(expected.has_value(), "The reflected asset type '{}' is no AssetType", assetTypeName);
			const Result<AssetHandle> resolved = ResolveAssetReference(
				*context.Assets, handle.ToString(), expected.value_or(AssetType::None), pointer, context.Code);
			if (resolved.IsOk())
				return true;

			Error error = resolved.GetError();
			error.Message = fmt::format("{}: {}", subject, error.Message);
			const bool isFailure = error.Code != ErrorCode::NotFound || origin.IsValidation
				|| (isSupplied && context.Code == ErrorCode::InvalidArgument);
			if (!isFailure)
			{
				error.Message += "; the handle is kept and its fallback is used until the asset is registered";
				AddWarning(context, std::move(error));
				return true;
			}
			AddError(context, std::move(error));
			return false;
		}

		// Whether a field of kind has a context rule: strings and asset references do, every other kind has no rule
		// beyond Core's reader
		bool HasContextRule(FieldKind kind)
		{
			return kind == FieldKind::String || kind == FieldKind::StringList || kind == FieldKind::AssetRef
				|| kind == FieldKind::AssetRefList;
		}

		// The context rules of every String, StringList, AssetRef and AssetRefList field of instance, an instance of
		// type. A field without a rule gets no subject or pointer, so a scene of plain components formats nothing.
		bool CheckFields(const TypeInfo& type, const void* instance, const std::string& pointer,
			const ReadOrigin& origin, SceneReadContext& context)
		{
			bool isValid = true;
			for (const FieldInfo& field : type.GetFields())
			{
				if (!HasContextRule(field.Kind))
					continue;
				const void* member = GetMemberAddress(instance, field);
				const std::string subject = fmt::format("{}.{}", type.GetName(), field.Name);
				const std::string fieldPointer = AppendJSONPointer(pointer, field.Name);
				switch (field.Kind)
				{
					case FieldKind::String:
						isValid = CheckString(type, field, *static_cast<const std::string*>(member), subject,
									  fieldPointer, IsFieldSet(origin, field.Name), origin, context)
							&& isValid;
						break;
					case FieldKind::StringList:
						for (size_t index = 0; index < field.List->GetSize(member); index++)
						{
							const auto* text =
								static_cast<const std::string*>(field.List->GetConstElement(member, index));
							isValid = CheckString(type, field, *text, fmt::format("{}[{}]", subject, index),
										  AppendJSONPointer(fieldPointer, index), IsFieldSet(origin, field.Name),
										  origin, context)
								&& isValid;
						}
						break;
					case FieldKind::AssetRef:
						isValid = CheckAssetHandle(*static_cast<const AssetHandle*>(member), field.AssetType, subject,
									  fieldPointer, IsSupplied(origin.Supplied, field.Name), origin, context)
							&& isValid;
						break;
					case FieldKind::AssetRefList:
						for (size_t index = 0; index < field.List->GetSize(member); index++)
						{
							const auto* handle =
								static_cast<const AssetHandle*>(field.List->GetConstElement(member, index));
							isValid = CheckAssetHandle(*handle, field.AssetType, fmt::format("{}[{}]", subject, index),
										  AppendJSONPointer(fieldPointer, index),
										  IsSupplied(origin.Supplied, field.Name), origin, context)
								&& isValid;
						}
						break;
					default:
						break;
				}
			}
			return isValid;
		}

		// ---- Script.Fields (Design/Scripting.md §5.2, §5.3)

		bool IsFiniteNumber(const JSON& value)
		{
			return value.is_number() && (!value.is_number_float() || std::isfinite(value.get<double>()));
		}

		// The shape of every Script.Fields value (Scene.md §4): null, a boolean, a finite number, a string or an array
		// of 2-4 finite numbers
		bool HasScriptFieldShape(const JSON& value)
		{
			if (value.is_null() || value.is_boolean() || value.is_string())
				return true;
			if (value.is_number())
				return IsFiniteNumber(value);
			return value.is_array() && value.size() >= 2 && value.size() <= 4
				&& std::all_of(value.begin(), value.end(), IsFiniteNumber);
		}

		// An integer, or an integral number, within ±MaxSafeInteger
		bool IsSafeInteger(const JSON& value)
		{
			if (value.is_number_unsigned())
				return value.get<uint64_t>() <= static_cast<uint64_t>(MaxSafeInteger);
			if (value.is_number_integer())
			{
				const int64_t number = value.get<int64_t>();
				return number >= -MaxSafeInteger && number <= MaxSafeInteger;
			}
			if (!value.is_number_float())
				return false;
			const double number = value.get<double>();
			return std::isfinite(number) && std::trunc(number) == number
				&& std::abs(number) <= static_cast<double>(MaxSafeInteger);
		}

		bool IsHexDigit(char character)
		{
			return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f')
				|| (character >= 'A' && character <= 'F');
		}

		// An sRGB color (Arch D15): 4 numbers from 0 to 1, or "#RRGGBB" or "#RRGGBBAA" in any hex case
		bool IsScriptColor(const JSON& value)
		{
			if (value.is_array())
			{
				return value.size() == 4 && std::all_of(value.begin(), value.end(), [](const JSON& channel) {
					return channel.is_number() && channel.get<double>() >= 0.0 && channel.get<double>() <= 1.0;
				});
			}
			if (!value.is_string())
				return false;
			const std::string& text = value.get_ref<const std::string&>();
			return (text.size() == 7 || text.size() == 9) && text.front() == '#'
				&& std::all_of(text.begin() + 1, text.end(), IsHexDigit);
		}

		// Whether value has the JSON form of type (Design/Scripting.md §5.2); its shape is already checked
		bool MatchesScriptFieldType(ScriptFieldType type, const JSON& value)
		{
			switch (type)
			{
				case ScriptFieldType::Number:
					return value.is_number();
				case ScriptFieldType::Integer:
					return IsSafeInteger(value);
				case ScriptFieldType::Boolean:
					return value.is_boolean();
				case ScriptFieldType::String:
					return value.is_string();
				case ScriptFieldType::Vec2:
					return value.is_array() && value.size() == 2;
				case ScriptFieldType::Vec3:
					return value.is_array() && value.size() == 3;
				case ScriptFieldType::Vec4:
					return value.is_array() && value.size() == 4;
				case ScriptFieldType::Color:
					return IsScriptColor(value);
				case ScriptFieldType::Entity:
					return value.is_null() || (value.is_string() && UUID::Parse(value.get_ref<const std::string&>()));
				case ScriptFieldType::Asset:
					return value.is_null() || value.is_string();
				case ScriptFieldType::Unknown:
				default:
					return true;
			}
		}

		// What a field of type holds, for messages
		std::string_view DescribeScriptFieldForm(ScriptFieldType type)
		{
			switch (type)
			{
				case ScriptFieldType::Number:
					return "a finite number";
				case ScriptFieldType::Integer:
					return "an integer from -9007199254740991 to 9007199254740991";
				case ScriptFieldType::Boolean:
					return "a boolean";
				case ScriptFieldType::String:
					return "a string";
				case ScriptFieldType::Vec2:
					return "an array of 2 numbers";
				case ScriptFieldType::Vec3:
					return "an array of 3 numbers";
				case ScriptFieldType::Vec4:
					return "an array of 4 numbers";
				case ScriptFieldType::Color:
					return "an sRGB color: 4 numbers from 0 to 1, \"#RRGGBB\" or \"#RRGGBBAA\"";
				case ScriptFieldType::Entity:
					return "a 16-digit lowercase hex entity UUID or null";
				case ScriptFieldType::Asset:
					return "a 16-digit lowercase hex asset handle, an asset path or null";
				case ScriptFieldType::Unknown:
				default:
					return "any value";
			}
		}

		// An Asset field's text: a handle follows CheckAssetHandle, and a path becomes its handle, since writers store
		// handles (Design/Assets.md §2.4); without a registry only handles pass
		bool CheckScriptAsset(JSON& value, const std::string& subject, const std::string& pointer, bool isSupplied,
			const ReadOrigin& origin, SceneReadContext& context)
		{
			if (!value.is_string())
				return true;
			const std::string& text = value.get_ref<const std::string&>();
			if (const std::optional<AssetHandle> handle = AssetHandle::Parse(text); handle.has_value())
				return CheckAssetHandle(*handle, {}, subject, pointer, isSupplied, origin, context);
			if (context.Assets == nullptr)
			{
				AddError(context,
					Error{ .Code = context.Code,
						.Message = fmt::format("{} names the asset path {}, which cannot be resolved here; use the "
											   "asset's 16-digit lowercase hex handle",
							subject, QuoteInput(text)),
						.Pointer = pointer });
				return false;
			}
			const Result<AssetHandle> resolved =
				ResolveAssetReference(*context.Assets, text, AssetType::None, pointer, context.Code);
			if (!resolved.IsOk())
			{
				Error error = resolved.GetError();
				error.Message = fmt::format("{}: {}", subject, error.Message);
				AddError(context, std::move(error));
				return false;
			}
			value = resolved.GetValue().ToString();
			return true;
		}

		// The Script.Fields rules of Scene.md §4: names and strings follow the string rule, every value has the shape
		// of HasScriptFieldShape, and with a resolver each matches its declared type while an undeclared name is kept
		// with a warning naming the script. Asset paths of declared Asset fields become handles in script.
		bool CheckScriptFields(
			ScriptComponent& script, const std::string& pointer, const ReadOrigin& origin, SceneReadContext& context)
		{
			if (!script.Fields.is_object())
				return true;
			const std::string fieldsPointer = AppendJSONPointer(pointer, "Fields");
			const JSON* suppliedFields = FindSuppliedObject(origin.Supplied, "Fields");
			bool isValid = true;
			for (auto entry = script.Fields.begin(); entry != script.Fields.end(); ++entry)
			{
				const std::string& name = entry.key();
				if (const Result<void> named =
						Utils::ValidateSceneString(name, ScriptFieldNameRule, fieldsPointer, context.Code);
					!named.IsOk())
				{
					AddError(context, named.GetError());
					isValid = false;
					continue;
				}

				const std::string entryPointer = AppendJSONPointer(fieldsPointer, name);
				const std::string subject = fmt::format("Script.Fields '{}'", name);
				JSON& value = entry.value();
				if (!HasScriptFieldShape(value))
				{
					AddError(context,
						Error{ .Code = context.Code,
							.Message = fmt::format("{} must be null, a boolean, a finite number, a string or an array "
												   "of 2 to 4 finite numbers, not {}",
								subject, DescribeJSONValue(value)),
							.Pointer = entryPointer });
					isValid = false;
					continue;
				}
				if (value.is_string())
				{
					const Utils::SceneStringRule rule = { .Subject = subject,
						.Hint = "A Script.Fields string is UTF-8 without control characters (U+0000-U+001F, "
								"U+007F-U+009F)" };
					if (const Result<void> text = Utils::ValidateSceneString(
							value.get_ref<const std::string&>(), rule, entryPointer, context.Code);
						!text.IsOk())
					{
						AddError(context, text.GetError());
						isValid = false;
						continue;
					}
				}

				if (!context.ResolveScriptFieldType)
					continue;
				const ScriptFieldType type = context.ResolveScriptFieldType(script.Script, name);
				if (type == ScriptFieldType::Unknown)
				{
					const std::string message = script.Script.IsValid()
						? fmt::format("{} names no property that the script {} declares; the value is kept unchecked",
							  subject, DescribeAsset(script.Script, context))
						: fmt::format("{} is kept unchecked: the Script component names no script", subject);
					AddWarning(context,
						Error{ .Code = ErrorCode::NotFound,
							.Message = message,
							.Pointer = entryPointer,
							.Hint = "The script's Properties may not declare it, or the script cannot load" });
					continue;
				}
				if (!MatchesScriptFieldType(type, value))
				{
					AddError(context,
						Error{ .Code = context.Code,
							.Message = fmt::format("{} must be {}, since the script declares it {}, not {}", subject,
								DescribeScriptFieldForm(type),
								GetEnumNames<ScriptFieldType>()[static_cast<size_t>(type)], DescribeJSONValue(value)),
							.Pointer = entryPointer });
					isValid = false;
					continue;
				}
				if (type == ScriptFieldType::Asset)
				{
					isValid = CheckScriptAsset(
								  value, subject, entryPointer, IsSupplied(suppliedFields, name), origin, context)
						&& isValid;
				}
			}
			return isValid;
		}

		// ---- Reading

		// Core's options for a read with context: its code, the pointer prefix and, with a registry, paths resolved
		// by the reference rule (Arch §9.1); a path that names no registered asset is NotFound under either code
		JSONReadOptions MakeReadOptions(const std::string& pointer, const SceneReadContext& context)
		{
			JSONReadOptions options = { .Code = context.Code, .PointerPrefix = pointer };
			if (context.Assets != nullptr)
			{
				options.ResolveAssetPath = [registry = context.Assets, code = context.Code](
											   std::string_view path, std::string_view assetType) {
					const std::optional<AssetType> expected =
						assetType.empty() ? std::optional<AssetType>(AssetType::None) : ParseAssetType(assetType);
					OX_CORE_ASSERT(expected.has_value(), "The reflected asset type '{}' is no AssetType", assetType);
					return ResolveAssetReference(*registry, path, expected.value_or(AssetType::None), {}, code);
				};
			}
			return options;
		}

		// Reads json as a whole T, missing fields taking defaults: Core's strict reader (every error it finds, at most
		// 32), then, when that succeeds, the context rules. Every problem goes to the diagnostics; nullopt if any.
		template<typename T>
		std::optional<T> ReadComponentValue(
			const JSON& json, const std::string& pointer, const ReadOrigin& origin, SceneReadContext& context)
		{
			const TypeInfo& type = GetTypeInfo<T>();
			const JSONReadOptions options = MakeReadOptions(pointer, context);
			std::optional<T> value(std::in_place);
			if (const Result<void> read = FromJSON(type, json, &*value, options); !read.IsOk())
			{
				std::vector<Error> errors = ValidateJSON(type, json, options);
				if (errors.empty())
					errors.push_back(read.GetError());
				for (Error& error : errors)
					AddError(context, std::move(error));
				return std::nullopt;
			}

			bool isValid = CheckFields(type, &*value, pointer, origin, context);
			if constexpr (std::is_same_v<T, ScriptComponent>)
				isValid = CheckScriptFields(*value, pointer, origin, context) && isValid;
			if (!isValid)
				return std::nullopt;
			return value;
		}

		// ---- The typed operations behind the descriptors

		// The collider rule (Arch §10.4) before AddComponent, which asserts it: a collider joins no other collider
		Result<void> CheckColliderRule(
			Entity entity, const ComponentDescriptor& adding, const std::string& pointer, ErrorCode code)
		{
			if (!adding.IsCollider)
				return {};
			for (const ComponentDescriptor& descriptor : GetTable().Descriptors)
			{
				if (!descriptor.IsCollider || !descriptor.Has(entity))
					continue;
				return Error{ .Code = code,
					.Message = fmt::format("{} cannot be added to {}, which holds the collider {}: an entity holds at "
										   "most one collider",
						adding.Name, DescribeEntity(entity), descriptor.Name),
					.Pointer = pointer,
					.Hint = fmt::format("Remove {} first, for example in the same components patch with "
										"\"{}\": null",
						descriptor.Name, descriptor.Name) };
			}
			return {};
		}

		// Stores a valid value: in place when the entity has T (a component pending removal included), else added,
		// which the observer hears
		template<typename T>
		void StoreComponent(Entity entity, [[maybe_unused]] T value)
		{
			if constexpr (std::is_empty_v<T>)
			{
				if (!entity.HasComponent<T>())
					entity.AddComponent<T>();
			}
			else if (T* stored = entity.TryGetComponent<T>(); stored != nullptr)
				*stored = std::move(value);
			else
				entity.AddComponent<T>(std::move(value));
		}

		template<typename T>
		bool HasComponentOf(Entity entity)
		{
			return entity.HasComponent<T>();
		}

		template<typename T>
		Result<void> AddComponentOf(Entity entity)
		{
			const ComponentDescriptor& descriptor = ComponentRegistry::Get<T>();
			if (entity.HasComponent<T>())
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format("{} already has {}", DescribeEntity(entity), descriptor.Name),
					.Hint = "An entity holds each component at most once; patch the present one instead" };
			}
			OX_TRY(CheckColliderRule(entity, descriptor, {}, ErrorCode::InvalidArgument));
			entity.AddComponent<T>();
			return {};
		}

		template<typename T>
		Result<void> RemoveComponentOf(Entity entity)
		{
			if constexpr (std::is_same_v<T, TransformComponent>)
			{
				return Error{ .Code = ErrorCode::InvalidArgument,
					.Message = fmt::format(
						"Transform cannot be removed from {}: every entity has one", DescribeEntity(entity)),
					.Hint = "Change the Transform's fields instead" };
			}
			else
			{
				// Removing an absent component is a no-op, like an RFC 7396 null
				if (entity.HasComponent<T>())
					entity.RemoveComponent<T>();
				return {};
			}
		}

		template<typename T>
		JSON WriteComponent(Entity entity)
		{
			OX_CORE_ASSERT(entity.HasComponent<T>(), "The entity has no {} to write", GetTypeInfo<T>().GetName());
			if constexpr (std::is_empty_v<T>)
			{
				const T value = {};
				return ToJSON(GetTypeInfo<T>(), &value);
			}
			else
				return ToJSON(GetTypeInfo<T>(), &entity.GetComponent<T>());
		}

		template<typename T>
		bool ReadComponent(Entity entity, const JSON& value, const std::string& pointer, SceneReadContext& context)
		{
			bool isValid = true;
			if (!entity.HasComponent<T>())
			{
				if (const Result<void> collider =
						CheckColliderRule(entity, ComponentRegistry::Get<T>(), pointer, context.Code);
					!collider.IsOk())
				{
					AddError(context, collider.GetError());
					isValid = false;
				}
			}
			std::optional<T> read =
				ReadComponentValue<T>(value, pointer, ReadOrigin{ .Supplied = &value, .IsWhole = true }, context);
			if (!isValid || !read.has_value())
				return false;
			StoreComponent<T>(entity, std::move(*read));
			return true;
		}

		template<typename T>
		bool PatchComponent(Entity entity, const JSON& patch, const std::string& pointer, SceneReadContext& context)
		{
			if (!entity.HasComponent<T>())
			{
				AddError(context,
					Error{ .Code = context.Code,
						.Message = fmt::format(
							"{} has no {} to patch", DescribeEntity(entity), ComponentRegistry::Get<T>().Name),
						.Pointer = pointer,
						.Hint = "A merge patch changes a present component; add the component with a whole object" });
				return false;
			}
			// RFC 7396 on the canonical object: null removes a key, so the strict read resets that field to its
			// default; objects such as Script.Fields merge by key; arrays and other values are replaced
			JSON merged = WriteComponent<T>(entity);
			merged.merge_patch(patch);
			std::optional<T> read = ReadComponentValue<T>(merged, pointer, ReadOrigin{ .Supplied = &patch }, context);
			if (!read.has_value())
				return false;
			StoreComponent<T>(entity, std::move(*read));
			return true;
		}

		template<typename T>
		void CopyComponent(Entity source, Entity destination)
		{
			OX_CORE_ASSERT(source.HasComponent<T>(), "The source entity has no {} to copy", GetTypeInfo<T>().GetName());
			if constexpr (std::is_empty_v<T>)
			{
				if (!destination.HasComponent<T>())
					destination.AddComponent<T>();
			}
			else
			{
				// A copy first: both entities may live in one scene, whose storage AddComponent may grow
				T value = source.GetComponent<T>();
				StoreComponent<T>(destination, std::move(value));
			}
		}

		template<typename T>
		void ValidateComponent(Entity entity, const std::string& pointer, SceneReadContext& context)
		{
			// The stored value read back as a whole: its rules hold exactly when that read succeeds
			const JSON written = WriteComponent<T>(entity);
			static_cast<void>(ReadComponentValue<T>(written, pointer, ReadOrigin{ .IsValidation = true }, context));
		}

		// ---- The table

		// The last "::" segment of the C++ type name ("struct " on MSVC precedes the namespace)
		std::string_view GetUnqualifiedName(std::string_view typeName)
		{
			const size_t separator = typeName.rfind("::");
			if (separator != std::string_view::npos)
				typeName.remove_prefix(separator + 2);
			return typeName;
		}

		template<typename T>
		ComponentDescriptor MakeDescriptor()
		{
			const TypeInfo& type = GetTypeInfo<T>();
			OX_CORE_ASSERT(
				GetUnqualifiedName(entt::type_name<T>::value()) == fmt::format("{}Component", type.GetName()),
				"The component {} must be named after its type {} minus \"Component\" (Arch §10.1)", type.GetName(),
				entt::type_name<T>::value());
			return ComponentDescriptor{ .Name = type.GetName(),
				.Type = &type,
				.Removable = !std::is_same_v<T, TransformComponent>,
				.IsCollider = ContainsComponent<T>(ColliderComponents{}),
				.FirstActiveWins = std::is_same_v<T, EnvironmentComponent> || std::is_same_v<T, PostProcessComponent>
					|| std::is_same_v<T, AudioListenerComponent>,
				.Has = &HasComponentOf<T>,
				.Add = &AddComponentOf<T>,
				.Remove = &RemoveComponentOf<T>,
				.ToJSON = &WriteComponent<T>,
				.FromJSON = &ReadComponent<T>,
				.ApplyMergePatch = &PatchComponent<T>,
				.Copy = &CopyComponent<T> };
		}

		template<typename... Component>
		ComponentTable BuildTable(ComponentList<Component...>)
		{
			const std::array<ComponentDescriptor, ComponentCount> listed = { MakeDescriptor<Component>()... };
			const std::array<ComponentValidator, ComponentCount> validators = { &ValidateComponent<Component>... };
			std::array<size_t, ComponentCount> order = {};
			std::iota(order.begin(), order.end(), size_t(0));
			std::ranges::sort(
				order, [&listed](size_t left, size_t right) { return listed[left].Name < listed[right].Name; });

			ComponentTable table;
			for (size_t position = 0; position < ComponentCount; position++)
			{
				table.Descriptors[position] = listed[order[position]];
				table.Validators[position] = validators[order[position]];
				table.PositionByListIndex[order[position]] = position;
				OX_CORE_ASSERT(
					position == 0 || table.Descriptors[position - 1].Name != table.Descriptors[position].Name,
					"Two components are named {}", table.Descriptors[position].Name);
			}
			return table;
		}

		// Built on first use (a thread-safe static initialization), immutable afterwards
		const ComponentTable& GetTable()
		{
			static const ComponentTable Table = BuildTable(AllComponents{});
			return Table;
		}

		// "There is no component 'PointLigth'; did you mean 'PointLight'?", the suggestion within Core.md C8's distance
		// of 2 (FindClosestName)
		Error MakeUnknownComponentError(std::string_view name, std::string pointer, ErrorCode code)
		{
			std::vector<std::string_view> names;
			names.reserve(ComponentCount);
			for (const ComponentDescriptor& descriptor : GetTable().Descriptors)
				names.push_back(descriptor.Name);
			std::string message = fmt::format("There is no component {}", QuoteInput(name));
			if (const std::optional<std::string_view> closest = FindClosestName(name, names); closest.has_value())
				message += fmt::format("; did you mean '{}'?", *closest);
			return Error{ .Code = code,
				.Message = std::move(message),
				.Pointer = std::move(pointer),
				.Hint = fmt::format("The components are {}", JoinNames(names)) };
		}

	}

	std::span<const ComponentDescriptor> ComponentRegistry::GetAll()
	{
		return GetTable().Descriptors;
	}

	const ComponentDescriptor* ComponentRegistry::Find(std::string_view name)
	{
		const std::span<const ComponentDescriptor> descriptors = GetAll();
		const auto found = std::ranges::lower_bound(descriptors, name, {}, &ComponentDescriptor::Name);
		return found != descriptors.end() && found->Name == name ? &*found : nullptr;
	}

	bool ComponentRegistry::ApplyComponentsPatch(
		Entity entity, const JSON& patch, const std::string& pointer, SceneReadContext& context)
	{
		OX_CORE_ASSERT(entity.IsValid(), "ApplyComponentsPatch needs a valid entity");
		OX_CORE_ASSERT(
			!entity.GetScene()->IsDeferring(), "ApplyComponentsPatch runs only while the scene does not defer");
		if (!patch.is_object())
		{
			AddError(context,
				Error{ .Code = context.Code,
					.Message = fmt::format("A components patch must be an object, not {}", DescribeJSONType(patch)),
					.Pointer = pointer,
					.Hint = "A components patch maps component names to an object (add or patch) or null (remove)" });
			return false;
		}

		// The keys in name order, which is the object's own order
		bool isValid = true;
		std::vector<const ComponentDescriptor*> removals;
		std::vector<std::pair<const ComponentDescriptor*, const JSON*>> writes;
		for (auto member = patch.begin(); member != patch.end(); ++member)
		{
			const std::string& name = member.key();
			const std::string componentPointer = AppendJSONPointer(pointer, name);
			const ComponentDescriptor* descriptor = Find(name);
			if (descriptor == nullptr)
			{
				AddError(context, MakeUnknownComponentError(name, componentPointer, context.Code));
				isValid = false;
			}
			else if (!member.value().is_null())
				writes.emplace_back(descriptor, &member.value());
			else if (descriptor->Removable)
				removals.push_back(descriptor);
			else
			{
				AddError(context,
					Error{ .Code = context.Code,
						.Message = fmt::format("{} cannot be removed from {}: every entity has one", descriptor->Name,
							DescribeEntity(entity)),
						.Pointer = componentPointer,
						.Hint = fmt::format("Patch the fields of {} instead", descriptor->Name) });
				isValid = false;
			}
		}

		// Validation on a copy of the entity in a private scratch scene, which the target scene's observer and
		// capacity never see, under the entity's own name and UUID, which messages name: removals, then additions and
		// patches, as they will apply
		Scene scratch("ComponentsPatch");
		const Entity probe = scratch.CreateEntity(entity.GetName(), entity.GetUUID());
		for (const ComponentDescriptor& descriptor : GetAll())
		{
			if (descriptor.Has(entity))
				descriptor.Copy(entity, probe);
		}
		for (const ComponentDescriptor* descriptor : removals)
			OX_CORE_VERIFY(
				descriptor->Remove(probe).IsOk(), "Removing {} from the scratch entity failed", descriptor->Name);
		for (const auto& [descriptor, value] : writes)
		{
			const std::string componentPointer = AppendJSONPointer(pointer, descriptor->Name);
			const bool isStored = descriptor->Has(probe)
				? descriptor->ApplyMergePatch(probe, *value, componentPointer, context)
				: descriptor->FromJSON(probe, *value, componentPointer, context);
			isValid = isStored && isValid;
		}
		if (!isValid)
			return false;

		// The validated values move to the target: its observer hears every removal and addition
		for (const ComponentDescriptor* descriptor : removals)
		{
			OX_CORE_VERIFY(descriptor->Remove(entity).IsOk(), "Removing {} failed", descriptor->Name);
			// The observer's requests join the removal's flush, so a callback may have destroyed the entity: then
			// nothing is left to patch
			if (!entity.IsValid())
				return true;
		}
		for (const auto& write : writes)
			write.first->Copy(probe, entity);
		return true;
	}

	void ComponentRegistry::Validate(Entity entity, SceneReadContext& context)
	{
		OX_CORE_ASSERT(entity.IsValid(), "Validate needs a valid entity");
		const ComponentTable& table = GetTable();
		for (size_t position = 0; position < table.Descriptors.size(); position++)
		{
			const ComponentDescriptor& descriptor = table.Descriptors[position];
			if (descriptor.Has(entity))
				table.Validators[position](entity, AppendJSONPointer("/Components", descriptor.Name), context);
		}
	}

	const ComponentDescriptor& ComponentRegistry::GetByListIndex(size_t index)
	{
		const ComponentTable& table = GetTable();
		OX_CORE_ASSERT(index < table.PositionByListIndex.size(), "Component index {} is out of range", index);
		return table.Descriptors[table.PositionByListIndex[index]];
	}

}
