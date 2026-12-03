@AGENTS.md

## Claude Code notes

The line above imports `AGENTS.md`, the canonical guide; these notes add what only Claude Code needs.

- **Keep this file.** Claude Code reads an `AGENTS.md` on its own only while no `CLAUDE.md`, `.claude/CLAUDE.md` or
  `CLAUDE.local.md` exists in the working directory or above it, so this import is what loads the guide. A personal
  `CLAUDE.local.md` may add private notes beside this file, but it never replaces this file and is never committed.
- **Skills** live in `.claude/skills/<name>/SKILL.md`; Claude loads one when its description matches the task, or you
  type `/<name>`. Use `onyx-work-package` as a WP agent before the first edit and again before the handoff,
  `onyx-review` as a fresh-context reviewer, `onyx-phase-gate` as the orchestrator at a phase end and
  `onyx-build-test` to build and test; `onyx-code-style` loads with C, C++ and GLSL sources. Later WPs add
  `onyx-vendor-update` (2.1; `disable-model-invocation: true`, so only a typed `/onyx-vendor-update` runs it),
  `onyx-add-component` (3.4), `onyx-add-command` (4.1), `onyx-make-game` (4.3), `onyx-gpu-testing` (5.4),
  `onyx-render-feature` (6.0), `onyx-debug` (8.4) and `onyx-add-script-api` (9.0).
- **The `onyx` MCP server** (from Phase 4): `.mcp.json` starts `OnyxEditor mcp` with the command
  `${ONYX_EDITOR:-OnyxEditor}`. Its tools carry the server prefix, as in `mcp__onyx__editor_get_status`, and load on
  demand through tool search (D97). Relative project paths resolve against the session's project
  directory (`CLAUDE_PROJECT_DIR`), so a game here is `Games/<Name>` for `project_create`.
- **`ONYX_EDITOR`** names the editor that the server runs, as an absolute path into a build of this checkout. It
  belongs in the `env` block of the untracked `.claude/settings.local.json`, which
  `python3 Scripts/AgentRun.py setup --preset linux-clang-release` writes (WP 4.6). That preset is one no gate builds:
  `setup` also installs the distributable player runtime under `bin/Runtimes/`, which every gate removes from the
  presets it runs. Without `ONYX_EDITOR`, `OnyxEditor` must be on `PATH`. Never commit the path.
- **Permissions**: `.claude/settings.json` is shared and secret-free. It holds only `enabledMcpjsonServers` with the
  `onyx` server and the allow rule `mcp__onyx__*`, exactly what the user approved at the Phase 1 gate (Arch §0), so it
  changes only with the user's approval. Claude Code applies it after you accept workspace trust once in an
  interactive session; until then `claude -p` connects the server but ignores the allow rule. Approvals you grant go
  to `.claude/settings.local.json`, which git ignores.
- **Worktrees**: work-package worktrees come only from `python3 Scripts/NewWorkPackage.py create`, run by the
  orchestrator (WPs 2.0 and 2.3 used plain `git worktree add`); never Claude Code's own worktree option, tool or
  worktree-isolated subagents. A session in `.claude/worktrees/wp-N.k` reads that worktree's `CLAUDE.md`, `AGENTS.md`,
  skills and `.claude/settings.json`; it also loads the main checkout's `CLAUDE.md` and `AGENTS.md` first (an ancestor
  directory), and where the two differ the worktree's copies govern the WP. `.claude/settings.local.json`,
  `ONYX_EDITOR` and workspace trust come from the main checkout's root.
- **Costs**: nothing may be billed beyond what the user already pays (D117, D118: U5 declined). Never start a
  `claude -p` session or an agent run, and never set an API key; CI uses standard GitHub-hosted runners only.
