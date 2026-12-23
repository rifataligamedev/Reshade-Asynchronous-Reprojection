# Smoothness bottleneck investigation (Step 2)

Branch: `consolidated-testing`

## Decision

Step 2 is complete to the extent supported by the repository, CI, and previously recorded measurements. The investigation identifies a measured CPU cost and a historically measured refresh-critical GPU cost, ranks the next targets, and records what cannot be claimed without a fresh capture from the current build.

**Do not treat any historical GPU number as a measurement of the current build.** No current-build game/GPU capture is stored in the repository, and the user has no existing capture to provide. The current GPU bottleneck therefore cannot be conclusively ranked across their hardware yet.

## Priority order

### 1. Camera-estimator CPU cost — confirmed current benchmark regression

The corrected Windows CI benchmark on commit `174a827` reports:

- Median: **1.775 ms per game frame**
- Five-batch range: **1.768–1.799 ms**
- Existing target: **under 1.5 ms**
- Difference from target: **18.3% over**
- Workload: the presenter's 80×45 motion-sample grid, 10% outliers, turning and translation.
- Method: each estimator is warmed for 80 frames, FOV lock is asserted before timing, then 50 trained frames are timed; five independent batches are reduced to the median. Benchmark input uses a private RNG so it cannot perturb correctness tests.

The Windows build succeeded. The camera-estimator correctness assertions passed; its test executable failed only the 1.5 ms performance assertion. The other 11 CI tests passed. This is a repeatable synthetic CPU benchmark, not a measurement of a particular game or user's CPU, but it is the strongest current, controlled performance regression in CI.

**Action for Step 3:** inspect and reduce the trained estimator's steady-state CPU work while preserving the correctness tests and the 1.5 ms target. Do not hide the failure by loosening the threshold. Also keep calibration/startup cost separate from steady-state cost.

### 2. Continuous-warp tether solve — highest-priority GPU candidate from historical measurements

The renderer's source comments record **1.3–1.6 ms per refresh** for the continuous-warp tether solve across Armored Core VI, Resident Evil Requiem, Cyberpunk, and Resident Evil 2. Those notes describe an older 20-pass workload and missed refreshes. The current implementation has since changed: it has adaptive far-step work, a fused five-pass fine solver by default, and a separate optional three-pass fine solver.

The current renderer already marks the field preparation and tether solve separately (`kPassWarpFieldEnd`, `kPassWarpSolveStart`, `kPassWarpSolveEnd`) and reports their average GPU times. The optional three-pass solver remains off by default because no current GPU A/B timing and visual validation exists.

**Action for Step 3:** do not reduce solver work further blindly. First use the existing per-stage timings to determine whether the current tether solve still dominates; if it does, compare the already-integrated three-pass option against the five-pass default. Keep the default unchanged unless the measured gain and image quality justify it.

### 3. GPU deadline pressure and queue contention — high impact, current runtime status unknown

The presenter already measures GPU completion against the actual wake-up-to-composition budget, tracks late presents, and uses a rolling upper-tail timing estimate. The split-intake scheduler uses a rolling P99 over a 32-sample window for each intake piece and for the warp, alongside an EMA and safety margin. Sustained GPU pressure can temporarily reduce XPAR's own motion-estimation refinements, then restore them after headroom returns.

These are useful deadline safeguards, but their presence does not prove that deadline misses are happening in the current workload. A GPU-bound game, intake burst, and refresh warp can contend even when their average timings look acceptable.

**Action for Step 3:** preserve this logic. Avoid changing queue topology or present lead until late-present counts and GPU-ready-time tails show a real scheduling problem.

### 4. Other historically expensive GPU stages — secondary candidates

The source retains useful prior measurements:

- Share analysis: about **0.9 ms per game frame at 1080p render** in Resident Evil 2.
- Warp claim-neighbour checks: about **0.33 ms of a 1.8 ms warp at 4K** in Armored Core VI.
- Flow pyramid luma generation: about **0.7 ms at 4K**.
- The original serial coarsest flow search: about **0.77 ms per game frame**; the current code dispatches the parallel 64-thread-per-pixel version for the normal multi-frame search, so the old serial number is not a current cost.
- A weapon-correction path was historically reported at **4–4.5 ms per refresh at 4K** in Metro 2033 Redux. The shader has since gained a plain-pixel path that avoids some of the expensive per-pixel weapon lookup, so this figure must not be attributed to the current path without remeasurement.

These are clues for interpreting a capture, not a current ranking. In particular, there is no measurement showing that the `CopyResource` calls are the dominant cost; do not optimize copies solely because they move full-resolution textures.

## What the current instrumentation can already tell us

- Normal diagnostics report game-frame GPU time by major stage and refresh-warp GPU time for claims, field analysis, tether solve, plain pixels, and the remaining warp.
- Intake diagnostics separate texture access, depth/motion, colour copies, and remaining HUD/mask/motion work.
- The scheduler tracks rolling P99 timings for warp and intake pieces and records late-present behaviour.
- The presenter logs GPU-ready timing percentiles used by its adaptive present-lead controller, and only sheds estimator work when measured GPU completion approaches the actual deadline budget.
- The optional `FW_PROFILE` mode timestamps every shader dispatch but waits on submitted work and prints at exit. That synchronization changes the workload, so it is useful for locating a suspicious shader, **not** for judging normal frame pacing or total performance.
- Major intake and refresh-warp passes report both average GPU time and rolling per-pass P95/P99 samples. Each pass retains up to 128 recent samples; the presenter drains and reports them with its normal diagnostics interval. Use these tails alongside the separate end-to-end deadline measurements: per-pass tails identify expensive stages, while deadline timing captures CPU preparation, GPU queue wait, and total XPAR execution against the planned wake-up.

## Explicit non-priorities

- **NGX split queues:** the earlier prototype was withdrawn because it did not have a safe, stable motion-vector lifetime across intake and Latewarp. The prior prototype also showed substantially slower warp execution. Do not revive it without a dedicated stable motion snapshot and a demonstrated benefit.
- **Presentation-backend rewrite:** do not replace the current composition swap chain unless PresentMon shows the current path is predominantly composed and the input/click-through contract can be preserved. If the current path is already hardware independent flip, focus on GPU contention and deadline tails instead.
- **Artifact-versus-smoothness trade-offs:** do not spend the next iteration reducing artifacts at the expense of missed refreshes or extra latency. Keep image-quality checks as guardrails while prioritizing frame pacing.

## Step 2 conclusion

The next engineering target is **current-build GPU execution and presentation timing**, not another round of camera-estimator micro-optimization. The estimator's longer Windows CI benchmark now passes its unchanged 1.5 ms CPU target (latest result: 1.375 ms/frame); this remains a synthetic CPU benchmark, not a game/GPU measurement. Use current per-pass P95/P99 timings to rank refresh-warp and intake costs, and use the deadline breakdown (CPU wake-to-submit, GPU queue wait, GPU execution, total ready P95/P99, and missed-refresh counts) to determine whether smoothness is limited by XPAR execution, GPU contention, or presentation timing. The continuous-warp tether solve remains a candidate only if current measurements show it is still expensive.

The remaining limitation is specific: without a current-build capture on the target GPU, no honest investigation can say which GPU stage is the user's largest real-world bottleneck. This limitation is documented rather than filled with a guess.
