# KI-3.2-1: cgltf_validate takes time quadratic in a glTF's node depth, minutes at MaxGltfNodes

- **Status:** Open
- **Area:** Tools
- **Plan:** The orchestrator decides at the Phase 3 gate between a node-depth limit that `GltfSource::Load` checks in
  linear time before `cgltf_validate` (a new Design/Assets.md §10 limit, recorded in docs/Decisions.md), a fix of the
  cycle check in cgltf itself (a pin update through skill `onyx-vendor-update`, which needs the user's approval at a
  gate, `AGENTS.md` hard rule 3), or accepting the cost as it is.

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
None: a running cook cannot be cancelled. Removing the file from the project keeps later scans from cooking it again.

## Resolution
None yet.
