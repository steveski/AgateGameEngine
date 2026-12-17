# KI-3.2-1: cgltf_validate takes time quadratic in a glTF's node depth, minutes at MaxGltfNodes

- **Status:** Closed (Work-Package 3.amend-9)
- **Area:** Tools
- **Plan:** Done: at the end of Phase 3 the orchestrator chose the node-depth limit that `GltfSource::Load` checks in
  linear time before `cgltf_validate`, and orchestrator amendment 3.amend-9 landed it (`docs/Decisions.md`,
  "2026-12-17 — Import limits and Phase 3 notes (3.amend-9)", X-a and X-b); the cgltf fix through a pin update and
  accepting the cost were rejected

## Problem
Design/Assets.md §3.2 step 4 runs `cgltf_validate` on every glTF that passes the range checks, and §10 admits up to
`MaxGltfNodes` (2^20) nodes. To find parent cycles, `cgltf_validate` (`Vendor/Cgltf/cgltf.h`, cgltf v1.15, the loop at
line 1749) walks the parent chain of every node with a slow and a fast pointer, so a node at depth d costs O(d) steps
and a document whose nodes form one chain of n nodes costs O(n^2). `cgltf_parse` already refuses a node with two
parents and a scene root with a parent, and `GltfModelBuilder` builds the tree on an explicit stack, so only the time
grows; no stack or memory limit is reached.

To reproduce, write chains of 2^k nodes (each node lists the next one as its only child, scene 0 holds node 0) and cook
them with the Clang Debug build:

```
TMP=build/linux-clang-debug/TestOutput/Tmp
python3 -c "
import json, sys
n = 1 << int(sys.argv[1])
nodes = [{'children': [i + 1]} for i in range(n - 1)] + [{}]
json.dump({'asset': {'version': '2.0'}, 'scene': 0, 'scenes': [{'nodes': [0]}], 'nodes': nodes}, open(sys.argv[2], 'w'))
" 17 "$TMP/Chain17.gltf"
time build/linux-clang-debug/bin/OnyxCooker --input "$TMP/Chain17.gltf" --output "$TMP/chain-out"
```

Measured in `linux-clang-debug` while another build ran: 2^14 nodes 2.1 s, 2^15 4.8 s, 2^16 11.7 s and 2^17 32.6 s,
each cook successful. Extrapolating the quadratic term (four times the time per doubling) from 2^17, a chain of 2^20
nodes would take over half an hour in this Debug build; WP 3.2's glTF geometry work estimated about 11 minutes in an
optimized build.

## Impact
A hostile or degenerate model blocks the import that cooks it (the editor's scan or `asset.import`, `OnyxCooker`) for
minutes; it neither crashes nor produces wrong data, and documents with shallow trees, which real models have, are not
affected.

## Workaround
None needed since the fix.

## Resolution
Closed by orchestrator amendment 3.amend-9 (decisions X-a, X-b and X-v). `Onyx/Source/Onyx/Asset/CookedFormats.h` has
`MaxGltfNodeDepth = 1024`: a node's depth is the number of nodes on its path from a root of the node forest, the root
included. After the range checks and before `cgltf_validate`, `GltfSource::Load`
(`OnyxTools/Source/OnyxTools/Import/Internal/GltfSource.cpp`) runs `CheckNodeHierarchy`, which climbs the parent links
once, without recursion, in time linear in the node count (about 26 ms for 131,072 nodes in Clang Debug). Parent links
that form a cycle are a `ParseError` at `/nodes/<i>` that names a node of the cycle, and so is the first node in index
order that lies deeper than the limit, with its depth and the limit; such a file cooks nothing. `cgltf_validate`'s walk
up the parents of every node then takes at most `MaxGltfNodes × MaxGltfNodeDepth` (2^30) steps for the worst file that
passes (Design/Assets.md §3.2, §10). Real models are far shallower: a skeleton's chain is tens of bones.

The reproduction above now exits 1 after 2.6 s of CPU time (4.9 s while another build ran) with one Error diagnostic at
`/nodes/1024`, "Assets/Chain17.gltf: node 1024 lies at depth 1025, deeper than the 1024 (MaxGltfNodeDepth) that a
model's node tree may reach", and no product. These cases of `Tests/Unit/Tools/Import/GltfImporterTests.cpp` cover the
limit and the cycle check:
- `GltfImporter: a chain of MaxGltfNodeDepth nodes cooks`
- `GltfImporter: a chain of MaxGltfNodeDepth + 1 nodes is an error at node 1024 that names the limit`
- `GltfImporter: of several nodes deeper than MaxGltfNodeDepth, the error names the first in index order`
- `GltfImporter: a chain of 2^17 nodes is an error at node 1024, before cgltf_validate` (3.39 s alone in Clang Debug,
  where the cook of the same chain took 12.70 s on the amendment's base and 32.6 s above; nearly all of it is the Debug
  build's JSON handling of the 4.2 MB document)
- `GltfImporter: a parent cycle that no root reaches is an error at one of its nodes` (a closed chain of 2^16 nodes, a
  node that is its own child, and a chain that hangs from a cycle of three nodes)
- `GltfImporter: a forest of chains that each reach MaxGltfNodeDepth cooks`

Cached products are cooked again once: the amendment raised `ImporterVersion::Model` to 2 (X-v), so the entries that
the old importer cooked match no key, the editor's next scan cooks every model once more, and a model deeper than the
limit then gets this error instead of keeping its old products.
