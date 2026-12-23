# Consolidated testing branch

This branch is the single place to build and evaluate the current XPAR performance experiments.

It is based on `performance-investigation` and carries forward the optional tether-span pyramid, the adaptive present-lead changes, the presentation-path diagnostic script and notes, the optional three-pass tether solver, and the withdrawn split-queue investigation notes.

## Included changes

- **Performance-investigation baseline:** retains the existing implementation and the optional tether-span pyramid experiment.
- **Camera-estimator CPU work:** distant samples now use an analytic rotation-only fit instead of solving unused translation terms; preliminary fits use fewer iterations, while the final six-parameter inlier refit retains its five-iteration budget when enough inliers are available. This is intended to reduce CPU work on each game frame; the CI timing check is being investigated separately from estimator correctness.
- **Adaptive present lead:** the optional faster controller evaluates after 60 matched presents, uses P95 ready-time samples, and can increase the lead by up to 0.08 ms per refresh. The established default remains 120 matched presents, P99, and 0.03 ms maximum upward slew. The downward limit remains 0.01 ms per refresh. Automatic GPU-deadline protection is a separate default-on behavior described below.
- **Optional Pascal tether solver:** the original five-pass solver remains the default. The separate three-pass shader is selected only when explicitly requested and when its pipeline compiled successfully. Otherwise the original shader is used.
- **Presentation diagnostics:** includes `tools/diagnose-presentation.ps1` and the instructions in `dev/docs/presentation-path-investigation.md`. This is diagnostic-only; it does not change the presentation backend.
- **Split-queue investigation:** documentation only. The prototype runtime changes were withdrawn because of a motion-vector resource-lifetime hazard; no unsafe split-queue implementation is included.
- **Reflex-inspired fast gather:** an opt-in compact shader for small, pure camera turns. It uses a CPU-inverted screen homography to replace iterative per-pixel search with one projective lookup, and is selected only when masks, UI layers, tethering, movers, frame generation, history fill, and soft-edge handling are unnecessary, and the existing dithered edge mode is active. All other scenes use the established warp.
- **Reflex-style late camera sample:** an optional update to the current frame's mapped inverse-homography slot after command recording and before submission. It re-predicts from newer input in Auto prediction mode 5, caps the advance at 3 ms, and keeps the original matrix if the enabled edge budget or small-turn checks fail. It requires the fast-gather option. See dev/docs/reflex2-technique-transfer.md.

## Command-recording overhead optimization

The presenter now binds its shader-visible descriptor heap once after each command-list reset instead of redundantly rebinding the same heap in every compute dispatch. Compute root-signature and pipeline-state binding are also cached per command list, including the texture-conversion path; both caches are invalidated after every command-list reset. NGX can replace the command list's descriptor heap, compute root signature, and PSO. If the optional mask diagnostic dispatches after Latewarp, XPAR restores its own descriptor heap and invalidates both compute-state caches immediately before that dispatch; otherwise the normal finish-frame path restores the heap before presentation. The final presentation path also rebinds the presenter's heap before its graphics pass.

These changes do not alter shader code, dispatch dimensions, resource transitions, or rendered output. They target CPU/driver command-recording overhead only. The expected benefit is fewer redundant D3D12 state-setting calls in dispatch-heavy frames; the size of the improvement has not yet been measured on hardware, so this is a source-level optimization rather than a claimed FPS or GPU-time gain.

## Runtime controls in the XPAR menu

All five experiments are now controlled from the **Experimental Performance** section of the XPAR/ReShade menu. They can be switched while the game is running; no restart or environment-variable editing is needed. Each choice is saved per game in ReShade's configuration and is off by default.

- **Faster adaptive present lead:** switches between the established controller (120 matched presents, P99, 0.03 ms maximum upward slew) and the faster experiment (60 matched presents, P95, 0.08 ms maximum upward slew). The downward slew remains unchanged.
- **Tether span pyramid:** its optional pipelines are prepared when the presenter starts. If they cannot be created, the menu option is returned to off and the established span search remains active.
- **Fast tether solver (3 passes):** selects the optional three-pass shader, which is compiled during renderer initialization. If its pipeline is unavailable, XPAR switches the option back off and uses the original five-pass solver.
- **Reflex-style fast gather (small turns):** selects an exact inverse 2D homography for small, depth-independent turns. It automatically falls back unless the scene is a simple pure turn with no mask, UI layer, tether field, moving-object correction, history fill, or soft-edge mode; it also requires dithered edge handling.
- **Reflex-style late camera sample:** requires fast gather and Auto prediction mode 5. It updates only the current frame's mapped homography before submission, and only if the newer prediction remains inside the existing lead-slew and edge limits.

All five options remain off by default. The former environment-variable switches are no longer needed for these experiments.

## Automatic GPU-deadline protection

Separate from those five opt-in experiments, the presenter has an automatic deadline-protection path. When paced presentation is active, it compares the measured upper-tail GPU-ready time with the actual wake-up-to-composition budget. It requires two consecutive pressured measurement windows before temporarily reducing the number of refinements in XPAR's own motion estimator (from the normal 13 refinements to four). It restores the normal refinement schedule after four clear windows. It does not reduce the game's supplied motion vectors, and it clears its pressure state if pacing or present statistics become unavailable.

The intake scheduler also uses rolling upper-tail GPU timings for each intake piece and the warp, with an EMA-based safety margin. Timing history is reset when queue mode or the intake queue changes. These are scheduling safeguards, not evidence of a GPU-time reduction; they can trade some estimated-motion accuracy for a better chance of meeting a refresh deadline.

## Smoothness bottleneck investigation

The source, historical GPU measurements, existing timing instrumentation, and corrected Windows CI benchmark have been reviewed and ranked. See `dev/docs/smoothness-bottleneck-investigation.md` for the evidence, confidence levels, and next engineering priorities. The current trained camera-estimator benchmark is 1.775 ms/frame against the unchanged 1.5 ms target; the GPU tether-solve figures are historical and must be rechecked against a current runtime capture before changing defaults.

## Suggested first test

Build and run this branch as one package. Start with all five switches unset so the established controller and original tether solver remain in use. Then enable one experiment at a time, without changing builds, to compare its effect. Keep the same game scene, display mode, resolution, refresh rate, and GPU clock behavior for each comparison.

For presentation-path diagnosis, follow `dev/docs/presentation-path-investigation.md`. The diagnostic script requires a separately obtained PresentMon executable; it is not needed just to build or run XPAR.

## Validation status and limitations

- The Windows CI workflow successfully configured and built the add-on, presenter, shader pack, and test executables on the earlier integrated revision. The build-time shader baker compiles the embedded shader entry points, including the optional gather and tether kernels.
- The hardware-independent test run on that revision passed 11 of 12 tests. The camera-estimator correctness checks passed, but its CPU-cost check failed at 1.789 ms per game frame against the 1.5 ms target. This is a performance-test failure, not a shader or C++ build failure; it still needs investigation.
- The tether-span CPU equivalence simulation passed its tested grids. This does not replace the D3D12 GPU pipeline comparison.
- The latest NGX command-list restoration and typed-null gather-descriptor fixes are awaiting their own Windows CI result.
- The D3D12 end-to-end pipeline test is excluded from CI because it requires suitable GPU hardware. No real D3D12 runtime, image-quality, refresh-pacing, or Pascal-GPU test has been completed.
- The optional tether solver, span pyramid, compact gather, and late-camera path remain off by default because their real GPU performance and image quality have not been validated. The adaptive present-lead experiment also needs capture-based smoothness testing.
- Do not interpret a successful C++/shader build or GitHub merge as proof of runtime correctness or a performance gain.

The goal is one build for all testing. Keep this branch as the single integration target and add future experiments here after reviewing them for compatibility.
