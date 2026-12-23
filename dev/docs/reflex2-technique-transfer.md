# Reflex 2 technique transfer to XPAR

## Research summary

NVIDIA describes Reflex 2 as two cooperating systems:

- **Reflex Low Latency:** coordinates CPU and GPU work so the game submits rendering work just in time, reducing queued frames.
- **Frame Warp:** updates the rendered image using a newer camera immediately before presentation.

NVIDIA's public explanation and latency measurements are in the [Reflex 2 announcement](https://www.nvidia.com/en-us/geforce/news/reflex-2-even-lower-latency-gameplay-with-frame-warp/) and the [Reflex technology page](https://www.nvidia.com/en-us/geforce/technologies/reflex/). The advertised up-to-75% latency reduction is a workload-specific combined result, not a general FPS or shader-speed claim.

The independent [Reflex 2 Warp Lab](https://github.com/chasmlol/reflex2-warp-lab) calls the real NGX Latewarp runtime directly and documents tests against one runtime build. Its README and [reverse-engineering findings](https://github.com/chasmlol/reflex2-warp-lab/blob/main/docs/FINDINGS.md) report:

1. A depth-aware forward-splat pass with nearest-surface priority, followed by a resolve/gather pass.
2. A simpler gather path for small rotations (the lab's static analysis describes a 2-degree selection threshold).
3. A no-warp mask for pixels such as HUD and first-person weapons.
4. Blue-noise/randomized fallback to the original image around holes and disocclusions.
5. A 128-byte GPU matrix buffer that is read when the GPU executes the warp, allowing the camera data to be updated after command recording.
6. No motion-vector use or multi-frame image history in the specific runtime build tested by the lab. Its measured direct-runtime warp was about 0.026 ms at 1280x720 on an RTX 5090. This is one author's test of one runtime/driver combination, not a universal Reflex 2 cost.

There is a discrepancy between NVIDIA's launch wording about predictive inpainting from prior-frame data and the lab's direct-runtime tests, which found original-frame fallback plus dithering. The latter is useful implementation evidence but should not be generalized to every runtime version or game integration.

## What XPAR already has

XPAR's own warp already contains several concepts that overlap with Reflex 2:

- Depth-aware forward splatting and nearest-depth claim resolution.
- A no-warp mask for the HUD and other held elements.
- Separate handling for the HUD/UI layer.
- Dithered edge fallback and additional history-based filling.
- A fast path that divides simple pixels from complex pixels, sending only the remainder to the full shader.

Replacing XPAR's warp with the much simpler NVIDIA runtime algorithm would discard XPAR's moving-object, tether, mask, and history handling. It would not be a safe general improvement.

Reflex Low Latency's CPU/GPU scheduling also cannot be reproduced fully by a ReShade add-on: the game engine owns its simulation and render submission schedule. XPAR can manage its own presenter deadlines and queueing, but it cannot move the game's simulation/input sampling point in the same way an engine-integrated SDK can.

## Implemented experiment: direct gather for small pure turns

The useful gap identified in XPAR's own engine was the inverse mapping for a simple, depth-independent camera turn. The existing shader's general search path iterates up to six times to find the source pixel for an output pixel. For a pure turn, the mapping is a 2D projective homography and can be inverted directly.

The new opt-in path:

1. Is enabled only by **Experimental Performance → Reflex-style fast gather (small turns)**.
2. Requires XPAR's existing depth-independent/pure-turn classification.
3. Requires no mask, UI layer, tether field, moving-object correction, frame-generation image, reticle layer, history-dependent fill, or soft-edge handling.
4. Requires the existing dithered edge mode so off-screen fallback matches the established path exactly.
5. Builds and inverts the 3x3 screen-space homography on the CPU.
6. Checks that the matrix is finite/invertible and that the centre/edge samples remain within a conservative small-turn envelope.
7. Passes the inverse homography through unused warp constants and dispatches a separate compact shader. That shader performs one projective lookup per output pixel, preserves the normal nearest/bilinear sampling choice and edge dithering, and avoids compiling the large general-purpose resolver into every thread.
8. Falls back automatically to the established path whenever any eligibility check fails or the optional shader cannot be created.

The experiment changes neither the existing depth-aware splat nor the quality-handling paths. It adds one optional shader pipeline, with non-fatal compilation failure and no NGX requirement. It is disabled by default and can be toggled at runtime.

## Not implemented in this patch

The GPU-late-latched matrix-buffer technique is promising, but it is not a safe drop-in change. XPAR currently calculates the target camera on the CPU and records its transform into the presenter's command constants. A true late latch needs a per-frame GPU-visible matrix buffer, a safe lifetime across in-flight command lists, a fresh camera update after command recording, and synchronization that does not stall the GPU or race a buffer the GPU is reading. That requires a separate design and measurement pass.

## Validation status

- Source-level eligibility and fallback paths reviewed.
- Homography inversion and forward/inverse mapping checked independently with numerical test cases.
- No Windows/MSVC build or FXC shader compilation was run.
- No D3D12 runtime or Pascal GPU test was run.
- No performance or image-quality gain is claimed until the option is measured against the default path in the same scene.
