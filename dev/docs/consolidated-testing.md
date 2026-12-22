# Consolidated testing branch

This branch is the single place to build and evaluate the current XPAR performance experiments.

It is based on `performance-investigation` and carries forward the optional tether-span pyramid, the adaptive present-lead changes, the presentation-path diagnostic script and notes, the optional three-pass tether solver, and the withdrawn split-queue investigation notes.

## Included changes

- **Performance-investigation baseline:** retains the existing implementation and the optional tether-span pyramid experiment.
- **Adaptive present lead:** the automatic controller now evaluates after 60 matched presents, uses P95 ready-time samples, and can increase the lead by up to 0.08 ms per refresh. The downward limit remains 0.01 ms per refresh. Existing pressure detection, late-present margin, work shedding, and manual lead behavior are retained.
- **Optional Pascal tether solver:** the original five-pass solver remains the default. The separate three-pass shader is selected only when explicitly requested and when its pipeline compiled successfully. Otherwise the original shader is used.
- **Presentation diagnostics:** includes `tools/diagnose-presentation.ps1` and the instructions in `dev/docs/presentation-path-investigation.md`. This is diagnostic-only; it does not change the presentation backend.
- **Split-queue investigation:** documentation only. The prototype runtime changes were withdrawn because of a motion-vector resource-lifetime hazard; no unsafe split-queue implementation is included.

## Optional experiment switches

Set these environment variables before starting the presenter:

| Variable | Effect | Default |
|---|---|---|
| `FW_ADAPTIVE_PRESENT_LEAD=1` | Enables the faster present-lead controller (60-sample windows, P95, faster upward adjustment) | Established controller |
| `FW_TETHER_SPAN_PYRAMID=1` | Enables the optional tether-span pyramid; `=0` or unset leaves it off | Off |
| `FW_TETHER_FINE_PASSES=3` | Selects the optional three-pass fine tether solver, if its shader pipeline compiled successfully | Original five-pass solver |

The faster adaptive present-lead experiment is included but now requires `FW_ADAPTIVE_PRESENT_LEAD=1`. Without it, XPAR retains the established controller (120 matched presents, P99, and the original upward slew limit). The manual present-lead setting remains available as before.

## Suggested first test

Build and run this branch as one package. Start with all three switches unset so the established controller and original tether solver remain in use. Then enable one experiment at a time, without changing builds, to compare its effect. Keep the same game scene, display mode, resolution, refresh rate, and GPU clock behavior for each comparison.

For presentation-path diagnosis, follow `dev/docs/presentation-path-investigation.md`. The diagnostic script requires a separately obtained PresentMon executable; it is not needed just to build or run XPAR.

## Validation status and limitations

- The changes have been integrated into this branch and source files have been checked for the expected combined changes.
- This integration has **not** been built with Windows/MSVC/FXC, run through D3D12, or tested on a Pascal GPU.
- The three-pass solver and tether-span pyramid remain optional because their real GPU performance and image quality have not been validated.
- The adaptive present-lead experiment also needs Windows capture and smoothness testing. Faster lead adaptation is a hypothesis, not a measured performance win. It is opt-in so the default behavior remains the established controller.
- Do not interpret successful GitHub merges as proof that the combined branch compiles or behaves correctly.

The goal is one build for all testing. Keep this branch as the single integration target and add future experiments here after reviewing them for compatibility.
