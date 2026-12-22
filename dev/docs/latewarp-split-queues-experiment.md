# NGX Latewarp split-queue experiment

## Purpose

Test whether NGX Latewarp benefits from the same split-queue intake scheduling already used by XPAR's own warp engine.

In the normal NGX path, paced game-frame intake and the refresh warp are submitted to the same direct queue. A long intake can therefore sit ahead of the next warp. The split path records intake on the separate intake queue and uses the existing intake gate to place that work between refresh warps.

## Opt-in

Set the environment variable:

```text
FW_SPLIT_LATEWARP=1
```

The default remains unchanged. The option only affects paced operation when NGX Latewarp is available. It does not disable NGX or change the selected warp engine.

## Resource-lifetime changes

- Latewarp now reads the completed shown set while the intake queue writes the back set.
- The motion-vector texture (`kPMotion`) is double-buffered with the other Latewarp source textures.
- The Latewarp output remains private to the refresh queue.
- The existing shown-set release fence prevents the intake queue from overwriting a source set while a refresh warp may still read it.
- The existing intake gate schedules intake pieces around measured warp deadlines.

## What must be validated

This is an experimental path, not a default-on optimization. It has not yet been compiled with MSVC, exercised with the NGX SDK, or tested on an NGX-supported GPU.

A valid comparison should use the same game scene, resolution, refresh rate, and settings with the option off and on. Compare:
- missed/replaced presents and displayed-frame pacing;
- warp GPU duration and its P95/P99;
- intake GPU duration and intake-gate gap distribution;
- source-frame age at display;
- correctness of HUD, depth, motion-vector, and no-warp-mask inputs;
- device removal, resize, HDR transitions, and game focus changes.

Keep the option off if the NGX SDK reports failures, the output differs unexpectedly, or the warp's P99 duration worsens. Do not merge or enable by default until those checks pass.
