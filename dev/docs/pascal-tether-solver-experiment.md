# Pascal tether-solver experiment

This experiment is integrated into `consolidated-testing` and is available as an opt-in setting in the XPAR menu under **Experimental Performance**.

## What changed

The normal fine solver performs five local refinement passes in one compute dispatch:

- one pass at step 2
- four passes at step 1

When **Fast tether solver (3 passes)** is enabled in the XPAR menu, the experimental path performs three passes instead:

- one pass at step 2
- two passes at step 1

The existing textures, queue structure, output resolution, and all other warp stages remain in place. The normal five-pass shader is unchanged and remains the default. The three-pass version is a separate optional shader; if it fails to compile, XPAR falls back to the normal shader. Set the environment variable before launching the presenter; the setting is read once when the solver first runs.

Both pass counts are odd, so the result is written to the same final groupshared buffer. The experimental shader also uses a smaller tile: 24×24 values instead of 28×28, because three passes need a four-block border rather than six. This cuts its groupshared-memory use from about 21.5 KiB to 15.8 KiB (roughly 26%), which may let Pascal GPUs keep more workgroups active at once.

## Why test this

The fine solver repeats the neighbour-correction calculation several times. Removing two iterations cuts work in this stage, while the smaller tile reduces shared-memory pressure. Pascal GPUs can be sensitive to shared-memory use because it limits how many workgroups can run at once. Together, these changes may improve the refresh-critical solver.

This does **not** mean the whole warp becomes 40% faster: the rest of the solver and final warp still run. The shorter solve may also leave more residual distortion, especially during fast motion. It must be judged on both frame timing and image quality.

## How to compare

On the same scene and camera movement, compare the default path against the menu's **Fast tether solver (3 passes)** option:

- GPU time for the continuous-warp field preparation and solver stages (the solver now has its own timestamp markers)
- total warp GPU time and missed refresh deadlines
- visible tearing, stretching, edge stability, and motion smoothness

Use repeatable captures and compare several runs. Reject the experiment if it produces unstable image quality or no meaningful timing improvement.

## Validation status

- Source-level control-flow review performed.
- Three-pass output-buffer selection and the four-block tile border checked by inspection; the final output area is exactly the 16×16 region each group owns.
- The fast shader is a separate pipeline; the original five-pass shader remains unchanged.
- Added separate GPU timestamp markers for the solver stage and included its average time in the presenter's existing "refresh warp GPU by pass" log.
- The Windows CI build successfully compiled the presenter and baked the optional shader entry point. This verifies C++ and FXC shader compilation, not GPU execution.
- The D3D12 end-to-end pipeline test has not been run, so actual GPU timing and image output remain unverified.
- Not tested on Pascal hardware. The option remains off by default until GPU timing and visual A/B validation are available.
