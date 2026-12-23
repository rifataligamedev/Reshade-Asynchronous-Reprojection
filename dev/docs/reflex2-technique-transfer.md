# Reflex 2 technique transfer to XPAR

## Research summary

NVIDIA describes Reflex 2 as two cooperating systems:

- **Reflex Low Latency:** coordinates CPU and GPU work so the game submits rendering work just in time, reducing queued frames.
- **Frame Warp:** updates the rendered image using a newer camera immediately before presentation.

NVIDIA's public explanation and latency measurements are in the [Reflex 2 announcement](https://www.nvidia.com/en-us/geforce/news/reflex-2-even-lower-latency-gameplay-with-frame-warp/) and the [Reflex technology page](https://www.nvidia.com/en-us/geforce/technologies/reflex/). The advertised up-to-75% latency reduction is a workload-specific combined result, not a general FPS or shader-speed claim.

The independent [Reflex 2 Warp Lab](https://github.com/chasmlol/reflex2-warp-lab) calls the real NGX Latewarp runtime directly and documents tests against one runtime build. Its README and [reverse-engineering findings](https://github.com/chasmlol/reflex2-warp-lab/blob/main/docs/FINDINGS.md) report:

1. A depth-aware forward-splat pass with nearest-surface priority, followed by a resolve/gather pass.
2. A simpler gather path for rotations under 2 degrees when the centre remains on screen.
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

## Implemented experiment: late camera matrix update

The second transferable technique is now an opt-in experiment paired with the compact gather path.

Important distinction: Warp Lab found NVIDIA's 128-byte MatrixBuffer mode replaces the four matrix pointers and selects scatter+gather; it is not the same kernel as NVIDIA's small-turn gather. XPAR's adaptation is deliberately narrower: it stores only the inverse 3x3 homography needed by its own pure-turn gather shader. It is inspired by the late-update contract, not a byte-for-byte implementation of NVIDIA's buffer ABI.

- Each in-flight renderer frame has a 256-byte slot in a persistently mapped D3D12 upload buffer. The shader reads the inverse homography from a structured-buffer SRV in the warp's otherwise-unused t6 slot; this keeps the existing root-signature size and ordinary descriptor-table copy cost unchanged.
- The slot is selected from the renderer's existing frame/allocator ring. The renderer waits for that allocator's fence before reusing its slot, so the CPU does not overwrite a matrix still being read by the GPU.
- XPAR records the compact gather dispatch using the current matrix first. Before the command list is submitted, the presenter can call the pose model again using a slightly later camera time, incorporating newer input history.
- The sample window is capped at 3 ms, but the actual camera advance can use only the remaining portion of Auto 5's existing 0.25 ms-per-refresh upward-slew budget. It is restricted to Auto prediction mode 5 and checked against the same configured edge budget when edge limiting is enabled. The matrix helper also rechecks depth independence and the small-turn envelope. If any check fails, the original matrix remains in the slot.
- The GPU reads the latest matrix when the command list eventually executes. Because XPAR has not submitted that command list yet, it does not need NVIDIA's cross-queue fence wait or a queue split.

This is not a full copy of Streamline's callback/fence protocol. It is the equivalent safe opportunity available in XPAR's own presenter: update a frame-owned upload slot after recording and before submission. The feature is off by default and only applies when the compact gather path was actually selected.

## What remains engine-specific

Reflex Low Latency's full just-in-time scheduling still cannot be reproduced by a ReShade add-on: the game engine owns simulation and render submission. XPAR already controls its own presenter timing, but it cannot move the game's simulation/input sampling point in the same way an engine-integrated SDK can.

## Validation status

- Source-level eligibility, matrix-slot lifetime, descriptor binding, and fallback paths reviewed. When the optional mask diagnostic dispatches after NGX Latewarp, XPAR restores its descriptor heap and invalidates cached compute state immediately before that dispatch.
- Homography inversion, buffer packing, and forward/inverse mapping checked independently with numerical test cases.
- The Windows CI build on the earlier integrated revision successfully ran the shader baker, which compiles the embedded shader entry points, including this optional gather shader. The latest command-list state fixes are awaiting their own CI result.
- The D3D12 end-to-end pipeline test, actual GPU execution, and Pascal hardware testing have not been run. Shader compilation alone does not validate descriptor behavior or rendered output on a device.
- No latency, performance, or image-quality gain is claimed until the options are measured against the default path in the same scene.
