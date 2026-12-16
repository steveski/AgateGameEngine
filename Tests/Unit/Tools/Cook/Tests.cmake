# The cook tests' build edges (docs/Design/Assets.md §8, §13; docs/Design/Testing.md §2.2). OnyxCookerTests.cpp and
# EngineResourceTests.cpp run <bin>/OnyxCooker, and EngineResourceTests.cpp compares its cooks with <bin>/Resources/,
# which OnyxResources fills. OnyxUnitTests therefore depends on both targets, so a build of the tests alone never runs
# against a stale cooker or stale engine resources. The root CMakeLists.txt defines both before it adds Tests/.
if(TARGET OnyxUnitTests)
	add_dependencies(OnyxUnitTests OnyxCooker OnyxResources)
endif()
