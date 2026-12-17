---
name: onyx-vendor-update
description: Bump a pinned third-party dependency or data file under Vendor/, change an entry's license record, or restore a vendored tree, with Scripts/Vendor.py (docs/Dependencies.md §7). Invoke only on an explicit request, after the user approved the change at a phase gate; covers update, the Vendor.json edit, sync, verify, the probes and gates to rerun, the documents to change, multi-source entries, license records and recompressed archives.
disable-model-invocation: true
---

# Onyx vendor update

`docs/Dependencies.md` §7 is authoritative (§7.3 holds the procedures), and `python3 Scripts/Vendor.py --help` gives
the exact behaviour of every command. Every pin, license and third-party data file is locked by the user (hard rule
3), and the trees under `Vendor/` change only through `Scripts/Vendor.py` (hard rule 4).

## Critical rules

1. No bump, new dependency, new data file, new download host or change of an entry's `License` without the user's
   approval at a phase gate and its `docs/Decisions.md` entry (Dependencies §1). Without that approval, stop and ask.
2. Never edit, add or delete a file under `Vendor/<Name>/` by hand: `sync` writes the tree, its `LICENSE` and
   `VERSION.txt` and records the `TreeSHA256` in `Vendor/Vendor.json`. Only the Onyx-owned `Vendor/Vendor.json`,
   `Vendor/CMakeLists.txt` and `Vendor/Integration/` are edited directly.
3. Every hash comes from a download that `Vendor.py` made: `update` prints it and you record it. A `SHA256` mismatch in
   `sync` is a hard stop to report, never a hash to replace. A changed archive `SHA256` with an unchanged `TreeSHA256`
   means GitHub recompressed the archive: accept it alone, in a commit with `Work-Package: env-<YYYY-MM-DD>` (Arch D76).
4. Downloads go only through `Vendor.py`, only from the hosts of `ApprovedHosts` (redirects included, Arch D105, D115),
   into the main checkout's `.cache/vendor/downloads/`, which every worktree shares.
5. A bump is its own reviewed commit, `Vendor: Bump <Name> to <Version>`, never mixed with other changes.

## Bump a pin (Dependencies §7.3)

1. Confirm that the approval names the entry and the new version.
2. Download the new source without touching the manifest:
   `python3 Scripts/Vendor.py update <Name> --ref <tag or full commit>`. A tag is resolved with `git ls-remote`
   (without the system and user git configuration); `update` prints the new URL, the `Commit`, the archive `SHA256` and
   the `TreeSHA256` that the current `Keep` and `License` give. An entry with several sources needs `--source <n>`
   (1-based, in `Sources` order). Read the upstream changelog between the two versions.
3. Edit the entry in `Vendor/Vendor.json`: `URL`, `SHA256`, `Commit` (the full 40-digit SHA) and `Version`, plus `Keep`,
   `Exclude`, `StripComponents` or `License` where the upstream layout changed. Keep the canonical layout:
   `python3 Scripts/OnyxJSON.py --check Vendor/Vendor.json` (and `--format` to rewrite it).
4. `python3 Scripts/Vendor.py sync <Name>`, then `python3 Scripts/Vendor.py verify`. `sync` refuses a `SHA256`
   mismatch, a `Commit` other than the one a GitHub archive records, a `Keep` or `Exclude` pattern that matches nothing,
   a kept `VERSION.txt` in any letter case, a kept `License` (any other case of the `LICENSE` that it writes), a kept
   `LICENSE` outside the `License`, names that differ only in case, names that Windows cannot hold and a file or
   directory directly in `Vendor/<Name>/` named like a C or C++ standard header when case is ignored
   (`Scripts/StandardHeaders.json`; a `VERSION` there is `<version>` on macOS and Windows). `verify` reports such a
   name too. Fix the manifest, never the tree.
5. Rerun the relevant research probes as tests (NVRHI and Vulkan-Headers: `docs/Research/RHI.md` §9; Jolt, sol2 and
   miniaudio: `docs/Research/SimulationScripting.md` §6), and adjust `Vendor/CMakeLists.txt` or `Vendor/Integration/`
   where the upstream options or files changed. `OnyxVendorSmoke` compiles every vendored public header with `-Werror`.
6. `python3 Scripts/RunTests.py --gate phase` passes; it builds and tests with GCC and Clang.
7. Update `docs/Dependencies.md` (the pin, the commit prefix, the archive SHA-256, the kept paths and the license in
   §2–§5) and the rows of Arch §0's data additions that name the moved pin or its size (`MiniaudioTestData` and
   `stb_vorbis.c` follow the Miniaudio and Stb pins and `Cereal` the MoltenVK pin; `GltfSampleAssets`,
   `FontLicenses`), and write the `docs/Decisions.md` entry.
8. The change reaches `main` only through the commit gate (review and hooks). A work-package agent hands it to the
   orchestrator with its report (skill `onyx-work-package`).

## Add a dependency or data file (Dependencies §7.3)

1. The user's approval at a gate, as for a bump, names the source, license, size and purpose.
2. Add the entry to `Vendor/Vendor.json` with its `Kind`, `Distribution`, `Platforms`, `License` and `Sources`; a tag's
   full commit comes from `git ls-remote`, and each unknown hash starts as `"SHA256": null` until `update` prints it.
3. `python3 Scripts/Vendor.py sync <Name>` and `python3 Scripts/Vendor.py verify`; then, for code, the integration in
   `Vendor/CMakeLists.txt` (SYSTEM includes, vendor warnings off, Dependencies §1) and smoke-target coverage in
   `Tests/Vendor/VendorSmoke.cpp` (a data file needs no target); `docs/Dependencies.md`, for a `Player` entry the
   `LICENSES/` set of Design/Export.md §6.3, for a data addition its row in Arch §0's data additions, and the
   `docs/Decisions.md` entry.

## Change a license record (Dependencies §7.1)

A `License` change without a new pin, such as GLFW's `Files` with the Wayland ranges (`docs/Decisions.md`, 3.amend-8,
W-b), needs the same approval. A license text from another commit of its source is a bump, and one from a new source
an addition (above), as cereal's `LICENSE` was (the `Cereal` entry, W-a).
1. Edit the entry's `License` (its `Spdx` and its one form) in `Vendor/Vendor.json`. A form that `Vendor.py` lacks is
   first an amendment of `Scripts/Vendor.py` with a self-test case (Dependencies §7.1–§7.2).
2. `python3 Scripts/Vendor.py sync <Name>` (offline when the download is cached) rewrites `LICENSE`, `VERSION.txt` and
   the `TreeSHA256`; then `python3 Scripts/Vendor.py verify`.
3. Update the license in Dependencies §2–§3, the `Files` users or forms of §7.1 and Design/Export.md §6.3, and write
   the `docs/Decisions.md` entry; the known-issue file that the change resolves closes with it.

## Manifest forms (`Vendor.py --help`, Dependencies §7.1)

- Archive source: `URL`, `SHA256`, `Keep` and `Exclude` globs (`*` and `?` within a segment, `**` as a whole segment)
  applied after `StripComponents`. GitHub archives are
  `https://github.com/<owner>/<repo>/archive/refs/tags/<tag>.tar.gz` or `.../archive/<commit>.tar.gz`; `--ref`
  rewrites either form.
- File source: one download (`URL`, `SHA256`) or a member of another entry's pinned archive (`Archive`, `Member` and
  the member's own `SHA256`), written under its last path segment or its `As` path. A `Kind` `File` entry holds only
  File sources; `Source` and `Binary` entries hold archive sources.
- `License`: `Spdx` plus exactly one of `File`, `Extract` (`File`, `Begin`, `End`: `Begin` is found at its first
  occurrence, so it must be unique in the file, as Lua's `* Copyright (C) 1994-` is), `Text` or `Files` (items joined
  in order, each under a `----- <path> -----` line: the path of a whole kept file, or a range object
  `{"File", "Begin", "End"}` that means what `Extract` means, by the same rule and refusals, under a line that names
  its file, as GLFW's nine `<copyright>` ranges of `deps/wayland/*.xml`). The `LICENSE` of every `Player` entry ships
  in exports (Design/Export.md §6.3), so it must carry every text that the shipped files need: cereal's notice ships as
  the macOS-only `Cereal` entry, GLFW's `LICENSE` carries the nine Wayland notices, and the Cousine `OFL.txt` was
  accepted as it is (`docs/Decisions.md`, Phase 2 gate, O-c). A bump of `MoltenVK`, `GLFW` or `FontLicenses` rechecks
  its entry's text; a GLFW bump gives every kept `deps/wayland/*.xml` its range.
- A new source may start with `"SHA256": null`: `update <Name> --source <n>` prints its hash, and `sync` refuses the
  entry until every hash is recorded.

## Entries with special rules

- `PolyHaven` (two downloads from `dl.polyhaven.org`), `Lua` (`www.lua.org`), `MoltenVK` (a release asset) and every
  `Archive` member have no git ref and take no `--ref`: edit the `URL`, or the referenced entry's pin, first, then run
  `update <Name>` (with `--source <n>` where needed) without it.
- `FontLicenses`: source 1 is the member `LICENSES/Apache-2.0.txt` of the `VulkanHeaders` archive, source 2 Cousine's
  `OFL.txt` from `google/fonts` at a pinned commit, moved with `update FontLicenses --source 2 --ref <commit>`.
- `MiniaudioTestData` pins the same archive as `Miniaudio` (its `URL`, `SHA256` and `Commit`), and `FontLicenses` reads
  a member of the `VulkanHeaders` archive: bumping either pin means editing and syncing the dependent entry too (`sync`
  without names syncs every entry).
- `Cereal` follows `MoltenVK`: its `Commit` is the whole content of `ExternalRevisions/cereal_repo_revision` at
  MoltenVK's pinned tag, so a MoltenVK bump also runs `update Cereal --ref <the new tag's cereal_repo_revision>` and
  moves `Cereal`'s `URL`, `SHA256`, `Commit` and `Version` in the same commit. That re-pin is a pin change of its own
  (another commit of cereal's source), so the user's approval of the MoltenVK bump also names Cereal's new revision
  (Critical rule 1).
- `GltfSampleAssets`: one `raw.githubusercontent.com` source per kept file (`glTF/**`, `LICENSE.md`, `metadata.json` of
  each model) at one `Commit`, each with an `As` path `Models/<Model>/...`. A bump moves every URL, the `Commit` and the
  `Version` together, keeps the total at or below 30 MiB (larger needs the user's decision) and updates the CC-BY-4.0
  attributions in `Tests/Data/Notice.md` from each model's `LICENSE.md` and `metadata.json`.

## Restore and verify

- After an accidental edit of a vendored file: `python3 Scripts/Vendor.py sync <Name>` (offline when the download is
  cached), then `python3 Scripts/Vendor.py verify`.
- The `vendor` label (`Vendor: verify`, the tamper test on a copy, the smoke target and the host-Lua test):
  `python3 Scripts/RunTests.py --preset linux-clang-debug --labels vendor`.
- Before handing off, `git status --porcelain` lists only `Vendor/Vendor.json`, the synced `Vendor/<Name>/` trees and
  the files that steps 5 and 7 changed.
