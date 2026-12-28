# Candidate: skip unused MEL software enhancement-plane upload

The exact mpv 0.42 map_frame currently initializes/uploads an attached EL before
libplacebo determines whether NLQ residual composition is active. For positively
known software EL and effective BL Dolby Vision representation with present
metadata and NLQ inactive, no EL sample is used by the renderer. Avoid only
the unused EL setup/upload. Keep original attached EL mp_image, BL/RPU, decoder,
pairing, texture owner cleanup, same-frame peak/tone mapping and all FEL/unknown
and hardware EL paths unchanged.

The source-extracted host test checks the exact predicate, including per-frame
NLQ transitions and fail-conservative unknown metadata/format. Actual offscreen
MEL pixel equivalence and FEL positive control are separate gates. Target
build/performance, full P7 frame delivery and device quality remain unverified.
No change to the production delivery lock.
