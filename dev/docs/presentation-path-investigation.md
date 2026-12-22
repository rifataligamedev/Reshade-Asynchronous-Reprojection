# Presentation-path investigation

This experiment measures how Windows is actually presenting XPAR's output before changing the presentation backend.

## Why measure first

The current renderer uses a D3D12 flip-model swap chain created with CreateSwapChainForComposition, hosted in a DirectComposition visual. Its topmost overlay HWND is layered, non-activating, and click-through. Those properties are part of the input contract; replacing the chain with a normal HWND swap chain is not a safe one-line optimization.

Windows has two relevant presentation routes:

- The existing DXGI composition swap chain can be composed by DWM, and Windows may use hardware composition where the system and surface permit it.
- The newer Composition Swapchain / Presentation Manager API can request independent-flip-capable presentation while retaining a DirectComposition visual. Microsoft's documented buffer-creation path uses D3D11 displayable textures. XPAR renders with D3D12, so using that API requires explicit D3D11/D3D12 shared-resource and fence synchronization, plus presentation-buffer retirement handling.

A normal HWND flip-model swap chain can qualify for DirectFlip/Independent Flip in suitable full-screen-sized window configurations, but it does not preserve the current layered click-through behavior automatically. Do not replace the overlay styles or switch the renderer to an HWND swap chain without a tested input-passthrough design.

## Capture the current presentation mode

1. Start a supported game and wait until the XPAR presenter is running and showing the game.
2. Download the current PresentMon console application from the [PresentMon releases](https://github.com/GameTechDev/PresentMon/releases).
3. Open PowerShell in the repository root and run:

   ~~~powershell
   powershell -ExecutionPolicy Bypass -File .\tools\diagnose-presentation.ps1 -PresentMonPath "C:\Tools\PresentMon-2.3.1-x64.exe" -DurationSeconds 30
   ~~~

   Use the actual path and version of the PresentMon executable you downloaded. If ETW access is denied, run PowerShell as Administrator and add the -RestartAsAdmin switch.

4. Keep the game in the foreground and reproduce a camera turn or the stutter for the full capture. The script writes a CSV and a compact TXT report under presentation-diagnostics.

The script captures only FrameWarpPresenter.exe by default. For the in-process presenter build, pass the game's executable name instead:

~~~powershell
powershell -ExecutionPolicy Bypass -File .\tools\diagnose-presentation.ps1 -PresentMonPath "C:\Tools\PresentMon-2.3.1-x64.exe" -ProcessName "Game.exe" -DurationSeconds 30
~~~

## Reading the result

The important PresentMon PresentMode categories are:

| PresentMon mode | Meaning for this investigation |
|---|---|
| Composed: Flip | Frames are shared with DWM for composition. This is the strongest evidence that the presentation path is worth investigating. |
| Hardware Composed: Independent Flip | Windows is using a hardware overlay plane. The existing path is already avoiding a full DWM-composed copy for those frames. |
| Hardware: Independent Flip | The application is presenting independently of DWM. A backend rewrite is unlikely to be the first big smoothness win. |
| Other / mixed modes | Repeat with the game foregrounded and check whether another overlay, desktop content, or window transition changed the presentation mode. |

The TXT report also gives P50/P95/P99 values for present intervals, present-to-display delay, time inside Present, GPU time, and animation error where the installed PresentMon version exposes those columns. Keep the raw CSV: it is needed for deeper comparisons.

A high share of Composed: Flip is not proof that DWM is the only bottleneck. Compare MsGPUTime, MsInPresentAPI, MsUntilDisplayed, and present-interval tails. A large MsGPUTime points back toward GPU work/contention; long display latency with low GPU time points more toward the display/composition/pacing path.

## Go/no-go for a backend experiment

- If the capture is mostly Composed: Flip, the next implementation candidate is a Presentation Manager path with D3D11 displayable buffers imported into D3D12. It must preserve the existing click-through visual, use explicit cross-API fences, wait for buffer availability without stalling the refresh deadline, and fall back cleanly to the current swap chain.
- If the capture is mostly a hardware independent-flip mode, do not spend the next iteration on a presentation rewrite. The next large target should be GPU contention between the game, XPAR intake, and refresh warp, or the refresh scheduler's deadline tails.
- Any new backend remains opt-in until Windows builds, GPU validation, click-through/input tests, HDR tests, resize/multi-monitor tests, and PresentMon A/B captures all pass.

## References

- [Microsoft: For best performance, use DXGI flip model](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/for-best-performance--use-dxgi-flip-model)
- [Microsoft: Composition swapchain overview](https://learn.microsoft.com/en-us/windows/win32/comp_swapchain/comp-swapchain)
- [Microsoft: Composition swapchain code examples](https://learn.microsoft.com/en-us/windows/win32/comp_swapchain/comp-swapchain-examples)
- [PresentMon console application options and PresentMode definitions](https://github.com/GameTechDev/PresentMon/blob/main/README-ConsoleApplication.md)
