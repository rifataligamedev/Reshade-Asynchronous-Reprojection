# Adaptive present-lead response experiment

Integrated in `consolidated-testing` as an opt-in setting under the XPAR menu's **Experimental Performance** section. It is off by default; the established controller remains in use unless enabled.

## Why

The existing controller updates its timing target after 120 matched presents, then moves the active lead toward that target by at most 0.03 ms per refresh. At 120 Hz, a 3 ms increase therefore takes about 0.83 s to apply after the target changes; at 60 Hz it takes about 1.67 s. The target measurement window itself also takes longer at lower refresh rates.

This can leave the presenter using an undersized lead during a sustained GPU-load increase, increasing the chance of missing the composition deadline. The current slow downward movement is useful for avoiding oscillation and preserving latency, so the experiment intentionally keeps the downward rate unchanged.

## Experimental changes

- Re-evaluate after 60 matched presents instead of 120.
- Use the 95th percentile of the ready-time samples rather than the 99th percentile. With half-sized windows, p99 can effectively become the single worst sample; p95 is intended to retain headroom without letting one isolated timing spike dominate.
- Increase the upward slew limit from 0.03 to 0.08 ms per refresh (at 120 Hz, 9.6 ms/s), while retaining the 0.01 ms downward limit (1.2 ms/s).
- Keep the existing late-present margin logic and manual present-lead setting. Automatic GPU-deadline work shedding is separate from this option: it now activates only after measured GPU-ready time approaches the actual wake-up-to-composition budget for two consecutive windows, then restores full estimator work after four clear windows.

## Integrated deadline timing diagnostics

The presenter now breaks each matched frame's wake-up-to-GPU-ready interval into:

- **Wake to submit:** CPU-side scheduling and command recording after the planned wake-up.
- **Queue wait:** from the command-list submission timestamp to the GPU's first timestamp, including prior GPU work ahead of XPAR.
- **GPU execution:** from the first to the final timestamp in XPAR's refresh command list.
- **Total ready:** wake-up to GPU completion, which remains the automatic lead controller's measurement.

The breakdown is reported as P95 values (total ready also reports P99) over the matched timing window. It is diagnostic only and does not alter the controller. The submission QPC is captured immediately before ExecuteCommandLists, so the queue-wait interval cannot be shortened by taking the CPU timestamp after the GPU has already started.

This separates three different causes of deadline pressure: CPU-side preparation, contention/backlog on the GPU queue, and XPAR's own execution time. Per-pass GPU timestamps now report both average costs and rolling P95/P99 tails for the major intake and refresh-warp stages. PresentMon remains necessary to classify the actual Windows presentation mode and correlate XPAR's timing with display intervals.

## What must be measured

Compare the established controller with the opt-in faster controller in the same consolidated build, under the same workloads, display mode, GPU clocks, and game settings. Include both steady load and abrupt load changes.

Primary outcomes:
- missed/late refreshes and presents displayed one refresh later;
- distribution of present-to-display and GPU-ready timing, especially P95/P99;
- frame-time consistency during load transitions;
- active lead and its time to recover after pressure clears.

Also check camera-motion smoothness: the lead changes the planned wake-up/camera time, so a faster rise could trade a missed refresh for a small temporal shift. A win requires fewer deadline misses without introducing visible pacing oscillation or unnecessary latency.

## Safety and status

- The experiment is opt-in in `consolidated-testing`; the default controller remains the established 120-present / P99 / 0.03 ms-upward-slew behavior.
- The Windows CI build successfully compiled the presenter on the integrated revision, but no PresentMon capture or display-pacing A/B test has been performed.
- The hardware-independent test suite has an intermittent camera-estimator CPU-cost failure; that is tracked separately and is not evidence for or against the lead controller.
- No Pascal GPU test has been performed. Do not treat this experiment as a proven improvement until the above A/B measurements pass.
