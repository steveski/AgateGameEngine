---
name: onyx-add-component
description: Add an Onyx component or change one (a field, its default, units, range, enumerators, synonyms or cross-field rules) end to end. Use when a work package adds, renames or removes a component or a component field; walks the Components.h amendment, DescribeType, the registry roles, NonDefaultValues, the component law, the Feature Test scene, migrations and the Lua, FeatureMatrix and inspector steps of later phases, each with the command that proves it.
---

# Onyx add component

`docs/Design/Scene.md` §3-§4 and Arch §10 are authoritative. Arch §16.5 counts every component and field without an
allowlist, so a skipped step fails a test or a gate. `<Name>` below is the component name (`RigidBody`).

## Critical rules

1. One name everywhere (Arch §10.1): `<Name>` is the C++ type name minus `Component` and is the JSON key, the Lua
   property and the automation name; field names equal member names; PascalCase with the acronyms of
   `Scripts/Acronyms.json` upper case. A member named like its enum type takes the qualified type:
   `Onyx::BodyType BodyType = Onyx::BodyType::Dynamic;` (GCC rejects the unqualified form).
2. `Onyx/Source/Onyx/Scene/Components.h` is a frozen header. As `AGENTS.md` says, frozen headers, target
   `CMakeLists.txt` files and shared files (`AGENTS.md`, `CLAUDE.md`, `docs/Decisions.md`, `docs/Requirements.md` and
   the registration points of Roadmap §0) change only through an `N.0`, an orchestrator amendment `N.amend-<k>` or
   their named owner; a WP that needs such a change stops and asks. A new or changed component therefore lands as one
   orchestrator amendment that carries every change it needs to build and pass the gate, the component's
   `DescribeType` in `ComponentTypes.cpp`, `NonDefaultValues` and the component law's lists included, because an
   `AllComponents` entry without its `DescribeType` does not link. Ask the orchestrator for it with the exact text of
   every change, the documents of step 1 included.
3. Defaults satisfy every range and cross-field rule. Every data entry path validates before storing (documents,
   merge patches, Lua writes, commands); engine C++ that writes fields directly keeps the rules. Bad data is a
   `Result` error with a JSON Pointer and one log line, never an assert (Arch D33).
4. Renaming or removing a field, or changing its meaning or units, bumps the format version and ships a migration
   step with its fixture pair (step 6); adding a defaulted field needs no bump.
5. Determinism (Arch §14): numbers go through Core's JSON writer and reader only, iteration follows scene or creation
   order (never an `unordered_map`), and no code reads a wall clock.
6. A step is done when its command passes. Run the narrow commands while you work and
   `python3 Scripts/RunTests.py --gate wp` before the handoff (skill `onyx-work-package`).

## 1. The struct and the documents (amendment)

- `Components.h`: the struct before `ComponentList`, under a contract comment like its neighbours' (purpose, units,
  ranges, rules), each field with a default member initializer and a one-line comment; its entry in `AllComponents`
  in Arch §10.3 order; a collider also in `ColliderComponents` (one per entity, Arch §10.4); its `DescribeType`
  declaration at the end. A Scene-owned enum is an `enum class` dense from 0 with a `GetEnumNames` declaration;
  `CameraProjection`, `ExposureMode`, `Tonemapper` and `TextAlignment` come from `Onyx/Core/RenderTypes.h`.
- The documents of the same amendment: the Arch §10.3 row and its verbatim copy in Scene.md §3.2, synonyms in §3.1,
  colors, strings, cross-field rules and asset types in §3.3, the consumers in §12, the new cases in §15, and a
  `docs/Decisions.md` entry when the design changes.
- Proof: `cmake --build --preset linux-clang-debug` builds without a warning.

## 2. `DescribeType` (`Onyx/Source/Onyx/Scene/ComponentTypes.cpp`)

- One specialization: `type.Name("<Name>").Documentation("...")`, then `type.Field("X", &<Name>Component::X, "...")`
  per member in declaration order. Rule F8 of `Scripts/CheckFiles.py` requires each field name to equal its member.
- Only Core's modifiers (Core.md §2.6): `Units`, `Range`, `MinimumExclusive` (> 0), `Length` (code points), `Count`,
  `Unique`, `Color`, `AssetType("Mesh")`, `Synonyms` (did-you-mean only, never accepted as keys) and `Required`, and
  `Constraint(rule, { "FieldA", "FieldB" }, predicate)` per cross-field rule; the first field gets the pointer and the
  rule sentence joins the schema description and every error.
- A string field's documentation states the control-character rule, as `UIText.Text` does, since the schema subset
  has no `pattern` (Arch D39). Asset fields are `AssetHandle` with `AssetType`: paths resolve, wrong types fail and
  unknown handles warn without new code. Entity references are `UUID` fields, which `Instantiate` and
  `DuplicateEntity` remap through `EntityReferenceRemapper` without new code.
- A Scene-owned enum gets its `GetEnumNames` specialization in the same file, index = value.
- Proof: `python3 Scripts/CheckFiles.py files --changed`, then the `ComponentTypes:` cases of step 4.

## 3. Registry roles (`Onyx/Source/Onyx/Scene/ComponentRegistry.cpp`)

`MakeDescriptor<T>` builds every descriptor from `AllComponents`, so a plain component needs nothing here. Edit it
only for a role:
- `Removable` (false only for Transform), `IsCollider` (from `ColliderComponents`) and `FirstActiveWins`
  (Environment, PostProcess and AudioListener: the first active one in scene order applies and loading warns about
  the others, Scene.md §6.1) are set in `MakeDescriptor`.
- A string field with more than the plain string rule gets a `StringRuleKind` in `GetStringRuleKind` (`MultiLine`
  for `UIText.Text`, `Tag`, `PhysicsLayer` for `RigidBody.Layer`).
- A `JSON` field needs its own value checks, as `CheckScriptFields` gives `Script.Fields`.
- Proof: the `ComponentRegistry:` cases of step 4, with a new `"ComponentRegistry: <behaviour>"` case in
  `Tests/Unit/Scene/Serialization/ComponentRegistryTests.cpp` for each role or rule message you add.

## 4. The tests that list components

- `Tests/Unit/Scene/Serialization/ComponentLawTests.cpp`: the type in `OX_LAW_COMPONENTS` in `AllComponents` order
  (the `static_assert` compares the two) and `TYPE_TO_STRING_AS("<Name>", Onyx::<Name>Component);`, which names the
  CTests `ComponentLaw: Copy equals a JSON round trip<<Name>>` and so on.
- `Tests/Support/Scene/NonDefaultValues.h` and `NonDefaultValues.cpp`: declare and define
  `GetNonDefaultValues<<Name>Component>()`. The first value differs from the default in every field, the values
  together visit every enumerator of every enum field, and each value passes every rule with the physics layers
  "Default" and `NonDefaultPhysicsLayer`; asset fields use a `BuiltinAssets` handle of their type where one exists.
  The scene mutation tests and the play copy, Lua and inspector laws of later phases reuse these values.
- `Tests/Unit/Scene/Serialization/ComponentTypesTests.cpp`: `SynonymCases` holds exactly the synonyms of Scene.md
  §3.1, `RangeCases` every field with units or a range (§3.2; colors are implied), and the control-character case
  counts the string fields in `stringFieldCount`.
- Proof:

```sh
python3 Scripts/RunTests.py --preset linux-clang-debug --labels unit --tests '^(ComponentTypes|ComponentLaw): '
python3 Scripts/RunTests.py --preset linux-clang-debug --labels unit --tests '^(ComponentRegistry|SceneSerializer): '
python3 Scripts/RunTests.py --preset linux-clang-debug --labels unit --tests '^(Prefab|SceneMigrations): '
```

## 5. Feature Test presence (Arch D54, from WP 3.5)

- `Tests/FeatureTest/Assets/Scenes/FeatureTest.oxscene`: the component on an entity active in the hierarchy, every
  field non-default on some instance and every enumerator on some instance (Design/Testing.md §5); inactive entities
  carry extra copies, and the primary camera and the first `Environment`, `PostProcess` and `AudioListener` keep
  their features on. Write the scene canonically: it must save, load and save byte for byte.
- Proof: `python3 Scripts/RunTests.py --preset linux-clang-debug --labels unit --tests '^FeatureTest: '`, which runs
  `FeatureTest: every component appears on an active entity, every field is non-default on some instance and every
  enumerator appears`.

## 6. Migrations (a renamed or removed field, or a changed meaning or unit)

- `Onyx/Source/Onyx/Scene/SceneMigrations.cpp`: raise `CurrentVersion` of the Scene and Prefab tables together with
  `SceneFormatVersion` (frozen in `SceneSerializer.h`, so part of the amendment); they share the entity schema. Add
  one pure step per table, `Result<JSON>(JSON document)`: no I/O, globals or clock, an error naming the problem.
- Fixtures, kept forever: `Tests/Data/Migrations/Scene/V<N>.json` and `V<N+1>.json`, the same under `Prefab/`, each
  canonical (written by Core's writer) with the old and the migrated document.
- Proof: `python3 Scripts/RunTests.py --preset linux-clang-debug --labels unit --tests '^SceneMigrations: '`, which
  runs `SceneMigrations: every production step has fixtures and newer versions fail with VersionTooNew`.

## 7. Later phases

- Phase 8 (WP 8.1): `ComponentLaw: the play copy preserves every non-default field` runs over the same values. A
  component that the renderer, physics or audio uses reaches them as Runtime's flat data, never as entities: the
  `RenderScene` (D9), and Physics and Audio know no entities (D10).
- Phase 9: the Lua proxy comes from `TypeInfo` (Design/Scripting.md §9.4) and `Components: every TypeInfo field
  round-trips through Lua` covers it; the component's Feature Test case in
  `Tests/FeatureTest/Assets/Tests/ComponentsTests.lua` writes and reads every field and checks each observable effect
  (D78; skill `onyx-add-script-api`), or `CoverageCheck` fails.
- Phase 10: rows in `Tests/FeatureTest/FeatureMatrix.json` for `<Name>.<Field>`, `<Name>.<Field>=<Enumerator>` and
  each boolean value (`<Name>` alone for a field-less component), each naming a test that observes the behaviour;
  a set-then-get round trip never suffices (D93). `Scripts/CheckCoverage.py` checks them in the coverage label.
- Phase 11: a drawer for each field in the editor's `FieldDrawerRegistry` (by `FieldKind`, or an override for one
  field), proven by `FieldDrawerRegistry: every field of every component, ProjectSettings, MaterialAsset, import
  settings and EditorPreferences has a drawer` in the editor label.
- Automation needs no code: `component.list_types`, `schema.get` and `scene.set_components` serve every descriptor.
- Proof: each named case through `--tests` (`--labels editor` for the drawer case), then
  `python3 Scripts/RunTests.py --gate wp`, whose coverage step runs `CoverageCheck` and, from WP 10.4, the matrix.

## Before the handoff

1. `python3 Scripts/Format.py`, `python3 Scripts/Tidy.py --preset linux-clang-debug --changed` and
   `python3 Scripts/CheckLayering.py`.
2. `python3 Scripts/CheckFiles.py files --changed` (F8) and `python3 Scripts/NewWorkPackage.py check`.
3. `python3 Scripts/RunTests.py --gate wp`; list the amendment, the Scene.md §15 rows and the new CTests in the
   handoff report.
