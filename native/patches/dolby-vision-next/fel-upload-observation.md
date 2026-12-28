# Candidate: opt-in software enhancement-layer call segmentation

This diagnostic-only patch follows the MEL guard. Existing upload, mapping,
texture destroy, callback ownership and direct-buffer wait calls are unchanged.
The BL calls upload with a null diagnostic pointer; only software EL is counted.
No new GPU synchronization, shader/peak/sampling changes, pool, or public ABI.

`VIDALL_PERF_V3 stage=software-el-upload` uses the existing explicit
`vidall-perf-observation` opt-in. It reports VO-lifetime cumulative counts at
existing checkpoints/reset/destroy and a final snapshot after queue destruction.
Do not add cumulative snapshots or nested CPU intervals. Logical and stride
bytes describe attempted source spans, not actual bus traffic. The outer EL
frame wall includes the plane upload calls and existing direct-buffer polling;
`queue_update` includes other mapping/culling work. Handle transitions are
observed API identities, not measured driver heap allocation/reuse. Destroy
time is the existing API call, not eventual GPU deallocation. Callback count
means requested async callback, not completion. The existing pl_upload_plane
API has no GPU timer argument; GPU upload completion is explicitly unavailable.
Any further allocator or completion instrumentation needs separate evidence.
Default off, no per-plane logging, no media identifiers or addresses.
