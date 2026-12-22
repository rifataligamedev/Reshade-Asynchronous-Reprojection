# Pascal tether-solver experiment

This branch contains an isolated, opt-in experiment for reducing the refresh-critical continuous-warp solver work.

## What changed

The normal fine solver performs five local refinement passes in one compute dispatch:

- one pass at step 2
- four passes at step 1

With `FW_TETHER_FINE_PASSES=3`, the experimental path performs three passes instead:

- one pass at step 2
- two passes at step 1

The existing textures, queue structure, output resolution, and all other warp stages remain in place. The normal five-pass shader is unchanged and remains the default. The three-pass version is a separate optional shader; if it fails to compile, XPAR falls back to the normal shader. Set the environment variable before launching the presenter; the setting is read once when the solver first runs.

Both pass counts are odd, so the result is written to the same final groupshared buffer. The tile halo and load pattern are intentionally unchanged in this first experiment to keep the change narrow.

## Why test this

The fine solver repeats the neighbour-correction calculation several times. Removing two of its five iterations could reduce the cost of this stage, which runs for every refresh. This may help GPUs with less compute headroom, including Pascal.

This does **not** mean the whole warp becomes 40% faster: the rest of the solver and final warp still run. The shorter solve may also leave more residual distortion, especially during fast motion. It must be judged on both frame timing and image quality.

## How to compare

On the same scene and camera movement, compare the default path against `FW_TETHER_FINE_PASSES=3`:

- GPU time for the continuous-warp field preparation and solver stages (the solver now has its own timestamp markers)
- total warp GPU time and missed refresh deadlines
- visible tearing, stretching, edge stability, and motion smoothness

Use repeatable captures and compare several runs. Reject the experiment if it produces unstable image quality or no meaningful timing improvement.

## Validation status

- Source-level control-flow review performed.
- Three-pass output-buffer selection checked by inspection; both variants finish in the same buffer because both use an odd number of passes.
- Added separate GPU timestamp markers for the solver stage and included its average time in the presenter's existing "refresh warp GPU by pass" log.
- Not built with MSVC/FXC, not run through D3D12, and not tested on Pascal hardware.
- This is an experiment branch only; it is not enabled by default and must not be merged without build, GPU timing, and visual A/B validation.
