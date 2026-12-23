# Adaptive present-lead response experiment

Branch: `adaptive-present-lead-experiment`

This experiment is integrated into `consolidated-testing` and can be switched live from the XPAR menu under **Experimental Performance**. It is off by default; the established controller remains in use unless enabled.

## Why

The existing controller updates its timing target after 120 matched presents, then moves the active lead toward that target by at most 0.03 ms per refresh. At 120 Hz, a 3 ms increase therefore takes about 0.83 s to apply after the target changes; at 60 Hz it takes about 1.67 s. The target measurement window itself also takes longer at lower refresh rates.

This can leave the presenter using an undersized lead during a sustained GPU-load increase, increasing the chance of missing the composition deadline. The current slow downward movement is useful for avoiding oscillation and preserving latency, so the experiment intentionally keeps the downward rate unchanged.

## Experimental changes

- Re-evaluate after 60 matched presents instead of 120.
- Use the 95th percentile of the ready-time samples rather than the 99th percentile. With half-sized windows, p99 can effectively become the single worst sample; p95 is intended to retain headroom without letting one isolated timing spike dominate.
- Increase the upward slew limit from 0.03 to 0.08 ms per refresh (at 120 Hz, 9.6 ms/s), while retaining the 0.01 ms downward limit (1.2 ms/s).
- Leave the existing late-present margin logic, pressure detection, progressive-work shedding, and manual present-lead setting intact.

## What must be measured

Compare this branch with `performance-investigation` under the same workloads, display mode, GPU clocks, and game settings. Include both steady load and abrupt load changes.

Primary outcomes:
- missed/late refreshes and presents displayed one refresh later;
- distribution of present-to-display and GPU-ready timing, especially P95/P99;
- frame-time consistency during load transitions;
- active lead and its time to recover after pressure clears.

Also check camera-motion smoothness: the lead changes the planned wake-up/camera time, so a faster rise could trade a missed refresh for a small temporal shift. A win requires fewer deadline misses without introducing visible pacing oscillation or unnecessary latency.

## Safety and status

- The experiment is opt-in in `consolidated-testing`; the default controller remains the established 120-present / P99 / 0.03 ms-upward-slew behavior.
- No Windows build, D3D12 runtime test, PresentMon capture, or Pascal GPU test has been performed here.
- Do not treat it as a proven improvement until the above A/B measurements pass.
