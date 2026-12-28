# Candidate-only delayed peak A/B
Same V2 SDK, libmpv/libplacebo source patch inventory and all runtime libraries unchanged.
The optional `PlayerOptions.hdrPeakTiming` is fixed before initialization for a fresh session.
Omitted and `same-frame` leave upstream's default unchanged. Explicit `delayed` invokes
`allow-delayed-peak-detect=yes` only on the Vulkan backend, failing on option rejection or
explicit disabled peak detection. Never switch this during a session. Keep existing
tone mapping, RPU/EL processing, sync, frame drop, and peak computation policy.

Upstream permits up to one processed-frame delayed peak result. Source PTS gaps may
make that longer than one source frame. Hard cuts may flicker; this is an opt-in
experiment, not a claim of equivalent quality or native Dolby Vision display.
Use same V2 SDK, fresh same-frame/delayed sessions, fixed fixture/settings, three warmed
repeats per mode (P5, matched P8.1/HDR10 4K60, scene cuts/one-frame flash/fades/ramp).
Report unique GPU submits, raw decoder/VO counts, actual EOF, peak-read/skip/force
aggregate, wall-stage times. Target >=57 distinct GPU submits/s and no new errors;
not physical presentation. Measure per-PTS HDR luminance/image differences separately
if calibrated/offscreen capture is available; otherwise quality/physical output unverified.
Neither aggregate counters nor the source-extracted I/O/metadata fixture prove per-frame
display fidelity. Retain P7 MEL/FEL and ordinary EOF regressions. No default change.
