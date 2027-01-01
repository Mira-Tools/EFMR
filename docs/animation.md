# Script animation playback

The [control channel](control.md) lists the animation tracks in the current script generation. A player can pause a track, play it or change its speed from 0.1× to 4×. Pausing holds the current pose. Changing speed preserves the current position. Playing a track resumes its clock and selects it in its group.

## Existing scripts

A script under the Mods directory that reads `time` or `frame_number` in an expression gets one track named after its file. Joined entry parts share their entry's track. Until someone changes playback, those expressions see their ordinary values. Each file has its own clock, including files with the same namespace.

Playback affects every direct read of those two operands in that file. This can include UI timers or other script logic. Framework clocks, key delays, menu tooltips and other files keep their own timing. A counter advanced by an assignment such as `$i=$i+1` still advances on each execution. EFMR does not infer the meaning of such assignments or control the game's animation system.

## Author-defined tracks

Add `animation` to the capabilities in `ef-vulkan.mod`. For example, a pack driving [position shape keys](skeleton.md#position-shape-keys) can use this manifest.

```ini
version=1
requires=base-textures,shape-keys,animation
entry=body.ini
```

Add track sections to `body.efvk`. Declaring tracks leaves the file's ordinary `time` and `frame_number` operands alone. Bind each output to a separate nonpersistent variable in the file's namespace.

```ini
[NativeAnimationIdle]
name=Idle
group=example.outfit.body
active=$idle
time=$idle_seconds

[NativeAnimationStretch]
name=Stretch
group=example.outfit.body
active=$stretch
time=$stretch_seconds
frame=$stretch_frame

[NativeAnimationHair]
name=Hair
time=$hair_seconds
```

Use the activity flags in your animation weights. This example goes in the draw command list, with the base and target buffers already declared.

```ini
$idle_weight=$idle * (1 - abs(($idle_seconds % 2) - 1))
$stretch_weight=$stretch * (1 - abs(($stretch_seconds % 2) - 1))
shape=ResourceOut,ResourceBase,ResourceIdle,$idle_weight,ResourceStretch,$stretch_weight
```

* A track without a duration or frequency requires `time`, `frame` or both. The first presented frame starts both at zero. The runtime advances seconds by elapsed time times speed, and frames by speed per presentation. The frame output uses whole frames and retains the fraction internally.
* The runtime publishes the outputs before `[Present]`. They can drive several meshes, shape weights and material parameters. Leave the outputs under runtime control.
* A `group` requires `active`. The first track loaded in a group starts active. Playing another gives it an activity value of 1, sets the old one to 0 and freezes the old clock. Pausing leaves the selected track active. An ungrouped track runs independently.
* Group names are shared across scripts and ignore ASCII letter case. Use a distinctive name to avoid conflicts with other authors. The script decides which outputs to suppress when a track is inactive.
* `name` must be unique within the source file. By default EFMR uses the lowercase section suffix or, for `[NativeAnimation]`, the filename.

F10 preserves playback for tracks with the same relative source path, name and group, including the selected member of a group. If that member disappears, the first remaining member starts active. Untouched automatic clocks continue to follow the runtime's normal reload behaviour. Playback controls last for the current session and do not change saved outfits.

## Duration and frequency drivers

A native package can opt into `animation-drivers` alongside `animation` and `base-textures`. A duration track controls ordinary scalar variables. Use them in shape keys, material parameters, menu visuals or other scalar expressions in the same way as a hand-written weight.

```ini
[Constants]
global persist $manual = 0.25

[NativeAnimationPulse]
name = Pulse
duration = 2
playback = once
default_playing = false
speed_multiplier = 1
waveform = sine
value = $amount
range = 0, 1
baseline = $manual
phase = $phase
active = $enabled
finished = $done
playing = $moving

[NativeCurveLight]
source = $phase
target = $strength
samples = 0, 0.3, 1, 0.3, 0
```

- Specify a positive duration in seconds or `base_frequency` in Hz from 0 through 10. Zero Hz holds the starting phase. The optional starting `speed_multiplier` is in 0–10. Live speed control retains its usual 0.1–4 range. `default_playing` defaults to true.
- `playback=loop` wraps at phase 1. `once` holds the last sample and sets the optional finished output to 1. `release` stops and hands the value back at the end. An explicit `stop` on the [control channel](control.md#animation-tracks) resets the phase and hands the value back in all modes. Play restarts a stopped or finished track. Pause keeps the current sample. A group switch deselects its old track and retains its clock for a later resume.
- `phase` is the normalized position. `value` scales the selected waveform to `range` (default 0 to 1). `sawtooth` is a linear ramp, `step` jumps at the midpoint, `pingpong` rises and falls linearly, `sine` is a smooth pulse, and `jitter` holds a repeatable value in each of 64 phase intervals. The last sample of a one-shot ramp or step is the upper endpoint. The pulse and ping-pong end at the lower endpoint.
- `baseline` points at a separate local variable. Stopped or deselected drivers deliver that value, or the lower endpoint if omitted. The manual variable retains its saved preference. Their script `active` output is 0. A finished one-shot still delivers its last sample. The manager's `active` flag continues to indicate group selection. `playing` is 1 only while the clock runs, so not while the track is paused, stopped or finished, for example to keep a [sound](native-sound.md) with it.
- The existing `time` and `frame` outputs remain available. Time is seconds within this cycle. The frame counter advances with playback and resets on stop or restart. On reload, matching drivers with unchanged playback mode inherit their normalized position and controls. Existing tracks without duration or frequency continue using their original clocks.

## Parameter curves

Declare `animation-drivers` for curves even when no animation clock is needed. A curve reads a local variable. Each output belongs to one writer and must be nonpersistent. Curves can share a source. To keep evaluation independent of file order a curve cannot read another curve's outputs.

`samples` interpolates 2–65,536 evenly spaced values over 0–1. For a nonuniform scalar curve, use a `target` and 2–64 increasing `frame=coordinate,value` lines instead. Both clamp outside the sampled interval. An optional `available_when` names a local variable whose zero value substitutes the `neutral` coordinate (default 0) without overwriting the source. Use a regular script assignment for compound conditions.

A deformation curve publishes one weight per authored frame. Supply exactly one `neutral` frame and name the other weights. The two neighbouring frames have complementary linear weights. At a neutral coordinate all weights are zero. A menu slider can therefore switch between absolute shapes on either side of neutral and preserve the user's value while another outfit is selected.

```ini
[NativeCurveSleeve]
source = $length
available_when = $jacket
frame = 0, $short
frame = 250, neutral
frame = 500, $long
frame = 1000, $longest
```

Use the weights on a base stream and targets in a draw command list. The example also requires `shape-keys`.

```ini
shape = ResourceResult, ResourceBase, ResourceShort, $short, ResourceLong, $long, ResourceLongest, $longest
vb0 = ref ResourceResult
```

The runtime samples before `[Present]` and again after input and post commands, so a changed slider reaches the next mesh draw. Position updates are always relative to the original base. Use [sparse targets](skeleton.md#sparse-position-targets) when only part of the mesh moves.
