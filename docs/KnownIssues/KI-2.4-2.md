# KI-2.4-2: On Linux and macOS, Process ends a child's descendants only in its process group and until it is reaped

- **Status:** Open
- **Area:** Platform
- **Plan:** No fix planned in Phase 2: Design/Core.md §3.3 and §6 choose a process group with `SIGKILL` on POSIX,
  which has no portable way to end processes that left the group, nor to signal the group safely once its leader is
  reaped. WP 4.1 (`ProcessRunner`, which kills timed-out editors) and the WP that implements `player.run` revisit it
  if an orphan appears, for example with a Linux `prctl(PR_SET_PDEATHSIG)` that a child sets for itself at startup.

## Problem
`Process::Kill` and `Process::~Process` send `SIGKILL` to the child's process group
(`Onyx/Source/Onyx/Platform/Posix/ProcessPosix.cpp`), which every descendant shares unless it makes a group of its own
with `setpgid` or `setsid`. A child that runs children of its own through `Process::Start` puts each of them into a new
group (`POSIX_SPAWN_SETPGROUP`), so killing that child leaves its children running: they are re-parented to init and
end only when they finish by themselves. The same holds when such a child dies of a signal, since no destructor runs.
Windows has no such gap: a child's own `Process` creates a job nested in the parent's job, and `TerminateJobObject` and
`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` reach nested jobs (`Onyx/Source/Onyx/Platform/Windows/ProcessWindows.cpp`).

To reproduce on Linux or macOS: a helper child that starts `OnyxUnitTests --onyx-helper Sleep 60000` through
`Process::Start`, prints the grandchild's process ID and sleeps; `Process::Kill` on the helper ends the helper while
the grandchild keeps running. `Process: Kill ends the child with its descendants and reports Killed`
(`Tests/Unit/Platform/ProcessTests.cpp`) covers a grandchild that stays in the group, which ends with it.

A second case needs no group of its own. `Pump` reaps the child once it has exited and both output pipes have ended;
from then on its process ID, and with it the group ID, may belong to other processes, so `Kill` and the destructor
send no signal at all. A descendant that stayed in the child's group but does not hold the pipes, such as a server that
the child started in the background with its output sent elsewhere, therefore outlives the `Process`. Windows has no
such gap either: the destructor closes the job, whose `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` ends what is left of it.

To reproduce on Linux or macOS: start `/bin/sh -c 'sleep 30 </dev/null >/dev/null 2>&1 & echo $!'` through
`Process::Start`, pump until `Pump` returns true and destroy the `Process`: the printed process, which is in the
child's process group, keeps running.

## Impact
On Linux and macOS, when a test or an agent kills an Onyx process that runs a child of its own (an editor during
`player.run`), that child outlives it until it ends by itself; so does a descendant that stays in a child's group
without holding its output pipes once `Pump` has reaped that child. Kill, the destructor and a `RunProcess` timeout
still end the child and every descendant that stayed in its group while the child is not reaped, also after the child
itself has exited while such a descendant holds its output pipes: `Process` reaps the child only once both pipes have
ended, so its process-group ID stays reserved until then (`Process: a timeout kills descendants that hold the pipes
after the child has exited`, `Process: Kill after the child's own exit ends descendants that hold the pipes`).

## Workaround
None needed in Phase 2, where no Onyx program starts children of its own. A program that does bounds its children's
lifetimes (a frame limit, an exit on a closed stdin), so an orphan ends by itself.

## Resolution
None yet.
