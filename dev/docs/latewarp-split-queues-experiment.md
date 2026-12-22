# NGX Latewarp split-queue investigation

## Finding

There is a credible performance opportunity: in the normal paced NGX Latewarp path, game-frame intake and the refresh warp are submitted to the same direct queue. A long intake can therefore sit ahead of the next warp. XPAR already has a separate intake queue and deadline-aware gate for placing intake work between warps, but the current main-loop policy enables that split path only for XPAR's own warp engine.

## Why this is not a safe one-line switch

Latewarp consumes the source colour, HUD-less/UI layers, depth, and motion vectors. The split-queue renderer keeps some of those textures in a stable shown set while intake writes the back set. However, kPMotion is deliberately not part of the shown set: XPAR's own intake and warp pipeline accesses it as a current-frame working texture. Simply adding it to the shown set would change the meaning of many existing private_[kPMotion] accesses and risks breaking the existing own-warp path. Leaving it out risks Latewarp reading motion vectors while a later intake overwrites them.

A correct NGX split path therefore needs a dedicated, lifetime-safe motion-vector snapshot (or a carefully scoped refactor of all current-frame motion accesses), plus verification that the NGX feature's input resources remain valid across the queue handoff. The other source textures and the existing release fence are not sufficient on their own.

## Decision

No runtime code change is enabled by this investigation. The attempted opt-in prototype was withdrawn rather than leave a path with an unresolved resource-lifetime hazard. NGX remains unchanged, and the existing split-queue behaviour for XPAR's own warp remains untouched.

## Validation still needed

Before implementing this safely, add a dedicated double-buffered Latewarp motion resource, copy the completed motion field into it as part of intake completion, and make Latewarp read that stable resource. Then compile with MSVC and the NGX SDK and test HUD/depth/motion correctness, queue fences, resize/HDR transitions, device removal, and frame pacing on an NGX-supported GPU. Compare missed presents and P95/P99 warp GPU duration with the same scene and settings.
