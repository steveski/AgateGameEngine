-- The Script area of the Feature Test (Design/Testing.md §5.1). In Phase 3 an inert class (docs/Decisions.md, Q-p):
-- its Properties declare every declarable field type, the Script component of FeatureTest.oxscene sets each of them
-- in Script.Fields, and it defines no callbacks. WP 9.5 adds its Test.Case registrations.
---@class ScriptTests : ScriptInstance
local ScriptTests = {}

ScriptTests.Properties = {
	-- The short form infers Number, Boolean, String, Vec2, Vec3 and Vec4 from the default
	Speed = 2.5,
	Enabled = true,
	Label = "Feature Test",
	Size = Vec2(2.0, 1.0),
	Offset = Vec3(0.0, 1.0, 0.0),
	Weights = Vec4(0.25, 0.5, 0.75, 1.0),
	-- The table form, with a range, and for the types that need it
	Count = { Type = "Integer", Default = 3, Min = 0, Max = 10, Description = "How many times a case repeats" },
	Tint = { Type = "Color", Default = Color.FromHex("#FF8800") },
	Target = { Type = "Entity", Description = "Another entity of the scene" },
	Template = { Type = "Asset", AssetType = "Prefab", Description = "A prefab that the cases instantiate" },
}

return ScriptTests
