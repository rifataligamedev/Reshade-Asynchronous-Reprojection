# Adaptive camera prediction design

Status: design proposal; not implemented. Target branch: `consolidated-testing`.

## Goal

Make the displayed camera track the game's camera more accurately at the intended presentation time, while reducing overshoot during acceleration changes, abrupt reversals, stops, and uncertain input. The improvement must be perceptible as steadier, more immediate camera motion, not merely a better synthetic benchmark.

This is an adaptive layer around the existing predictor, not a replacement for its learned mouse/stick response model.

## Existing behaviour to preserve

`PoseModel` already learns per-axis input gain, delay, and smoothing (`AxisParams`), uses raw mouse/stick histories, and combines those with camera angular motion. `predict()` computes the target time and a horizon `h`, then combines camera-velocity extrapolation with input-derived turn. Negative horizons use real camera history interpolation. Translation is deliberately not extrapolated wholesale because earlier experiments produced visible positional overshoot and uncovered strips.

The adaptive layer must therefore:
- Keep target presentation time, latency selection, and frame-clock semantics unchanged.
- Leave negative-horizon/history interpolation unchanged.
- Leave translation, orbit/pivot handling, handoff blending, and input-paced mode unchanged initially.
- Preserve the current predictor as the confidence-1 reference and fallback.
- Add no per-frame heap allocation, locks, GPU work, or new settings initially.

## Proposed design: confidence-weighted forward prediction

### 1. Separate requested horizon from prediction confidence

Keep the existing requested horizon `h` and `out.horizon` unchanged. Do not silently move the target camera time to make the predictor look better.

For positive `h`, compute the existing full prediction as today, but also identify the portion that is genuinely extrapolative and uncertain. Blend only that uncertain forward contribution toward a conservative prediction:

```
shown_delta = trusted_delta + confidence * speculative_delta
```

- `trusted_delta`: camera/input motion supported by observations already available at prediction time.
- `speculative_delta`: continuation beyond the newest trustworthy observation (for example, carrying camera angular velocity forward, or assuming a still-held input beyond the latest input sample).
- `confidence`: per-axis value in [0, 1], with 1 reproducing today's output exactly and 0 suppressing only speculative continuation.

The first implementation should be conservative about what it classifies as speculative. Do not scale down the complete mouse-history integral: doing so could discard useful, already-observed reversal input and make the camera feel less responsive.

For negative `h`, retain the existing history interpolation path exactly.

### 2. Estimate confidence from independent evidence

Maintain a small fixed-size per-axis state in `PoseModel` (no dynamic allocation):

- Current confidence.
- Last observed angular velocity and its timestamp.
- A filtered acceleration / jerk indicator.
- A short-lived reversal or discontinuity penalty.
- Optional counters for diagnostics/tests.

Update this state when a new source camera arrives, using actual source timestamps rather than assuming a fixed frame rate.

Confidence should respond to three signals:

**A. Direction disagreement**
- Compare the direction of recent camera angular motion with the direction implied by the newest input history after applying the learned gain/delay/smoothing.
- A strong, sustained disagreement is evidence that the old velocity continuation is unsafe.
- A newly observed opposite-direction mouse/stick movement should reduce confidence immediately, not wait for the next full model fit.

**B. Acceleration / jerk**
- Detect rapid changes in angular velocity, including starting, stopping, and changing turn speed.
- Use time-normalized differences and robust clamping so irregular frame intervals or one noisy camera sample do not create extreme values.
- A high jerk should shorten confidence in the velocity continuation, but should not erase trustworthy input already observed.

**C. Model residual / fit quality**
- Use the existing fitted quality as a slow prior, not as a frame-by-frame signal.
- Track recent prediction innovation: compare the prior predicted camera orientation at a source timestamp with the newly observed orientation.
- Normalize the residual by expected angular movement and a noise floor. Large unexplained residuals lower confidence; consistently small residuals allow recovery.
- Avoid treating camera motion that the input model intentionally does not explain (vehicles, scripted turns, camera automation) as a mouse-model failure. The camera-only motion channel remains available.

### 3. Asymmetric confidence dynamics

Confidence must fall quickly and recover gradually:
- On a clear reversal or large innovation, reduce confidence immediately over the current update.
- On ordinary acceleration, reduce it proportionally to the measured change rather than switching abruptly.
- Recover with a time-based exponential rise only after multiple consistent observations.
- Clamp all time constants and inputs; handle zero/negative/non-finite `dt` safely.
- Reset or heavily damp confidence after source discontinuities, camera cuts, frame-clock resets, and invalid samples.

This avoids a long period of poor prediction after one noisy sample while still reacting quickly to genuine reversals.

### 4. Per-axis and per-source handling

Yaw and pitch need separate confidence because a horizontal turn should not unnecessarily suppress vertical camera response. However, couple them for obvious camera cuts/discontinuities where both axes jump together.

Mouse, stick, and camera-only motion must remain distinguishable. A reversal in mouse input should reduce confidence in the mouse-derived speculative tail; it must not automatically suppress unrelated camera-only movement or the other axis.

### 5. Interaction with late latch

The same confidence state and prediction function must be used by both the normal prediction and the existing late-latch re-prediction. A late input sample may improve confidence or reveal a reversal; the late-latch result must not reuse a stale confidence snapshot.

Do not broaden late latch eligibility or change its scheduling in this work. First prove the adaptive predictor in deterministic CPU tests; then verify it composes correctly with the current late update.

## Deterministic test plan

Extend `tests/pose_tests.cpp` with controlled traces that know the true camera at the requested display time:

1. Steady yaw and pitch: adaptive output should remain close to the current predictor (no unnecessary loss of responsiveness).
2. Acceleration and deceleration ramps: reduce overshoot without introducing a visible lag step.
3. Abrupt reversal: measure RMS error over the whole trace, peak error in the first 150 ms after reversal, and recovery time.
4. Sudden stop: measure how long the displayed camera continues moving after input stops.
5. Noisy/jittering input: ensure confidence does not flap frame-to-frame.
6. Dropped and irregularly spaced source frames: verify time-normalized behaviour and no dependence on a fixed frame rate.
7. Camera-only scripted turn / vehicle-like movement: verify input reversal does not suppress independent camera motion.
8. Camera cut and timestamp discontinuity: verify safe reset and finite output.
9. Mouse and stick independently, then mixed input.
10. Negative horizon and input-paced modes: assert bit-for-bit or tight numerical equivalence to the pre-change path where practical.

For each trace, compare:
- Existing predictor (baseline).
- Adaptive predictor.
- Conservative hold/interpolation reference.

Record RMS angular error, peak error, integrated absolute error, worst per-refresh step, post-stop drift, reversal overshoot, confidence trajectory, and CPU cost. A result is only a win if it improves the difficult transitions without materially regressing steady tracking or smoothness.

## Acceptance gates

Do not enable the adaptive behaviour by default until all are true:

- Steady-motion error and worst-step smoothness are no worse than the baseline beyond a small, predeclared tolerance.
- Reversal and stop overshoot improve by a meaningful amount across multiple trace timings and frame rates.
- Acceleration/deceleration improve or remain neutral; no new snap when confidence changes.
- Irregular frame timing and dropped frames remain stable.
- Negative-horizon, translation, orbit, and input-paced behaviour remain unchanged.
- Focused Windows CI builds and runs both estimator and pose tests successfully; the full test suite is run before the consolidated user build.
- CPU overhead is measured and negligible relative to the presenter budget.

If a gate fails, keep the feature experimental/off by default and revise the model rather than relaxing the test.

## Implementation sequence

1. Capture and publish the current reversal-test metrics from Windows CI; strengthen the test so it asserts measurable baseline properties without guessing a target.
2. Add deterministic acceleration, deceleration, stop, jitter, and irregular-frame traces.
3. Implement confidence estimation as a separately testable, allocation-free helper.
4. Integrate confidence only into the speculative forward angular contribution; keep an exact baseline switch for A/B tests.
5. Run focused CI and inspect metrics for every trace.
6. Test the interaction with late latch and the GPU/presentation-timing workstream.
7. Only after the full suite and integration review, consider enabling it by default in the single consolidated build.

## Explicit non-goals

- Do not replace the learned input model with generic mouse extrapolation.
- Do not increase maximum prediction horizon to chase responsiveness.
- Do not predict camera translation wholesale.
- Do not change the presentation lead, queue topology, NGX dependency, or shader pipeline as part of this feature.
- Do not claim Reflex 2 equivalence or real-game improvement without hardware latency and visual testing.
