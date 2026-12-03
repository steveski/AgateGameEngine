#pragma once

// Lua's user configuration (docs/Dependencies.md §5-§6; docs/Architecture.md D16, D63): lua.h includes this file
// through LUA_USER_H, a PRIVATE definition of OnyxLua, so only the Lua sources see it (lua.h:149). It makes every Lua
// state reproducible:
// - luai_makeseed: a constant string-hash seed instead of one mixed from time(), the state's address and the address of
//   lua_newstate (lstate.c:58, 388), so pairs() visits a table's keys in the same order in every state and every run.
// - l_randomizePivot: a constant sort pivot, so table.sort never reads clock() or time() when a partition is
//   unbalanced (ltablib.c:233-259, 394; ltablib.c includes lua.h, and so this file, before its
//   "#if !defined(l_randomizePivot)" guard).
// Consumers of OnyxLua never include this file, so it must not define anything that changes Lua's ABI.
#define luai_makeseed(L) ((void)(L), 0x2E1F6B5Du)
#define l_randomizePivot() (0x2545F491u)
