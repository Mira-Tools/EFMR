# Native material entries

Version 1 supports diffuse, light and normal textures with optional emission, cutout and rain maps. The runtime reads `ef-vulkan.mod` in an enabled Mod directory. Keep the existing scripts beside their native counterparts when distributing a Mod for multiple backends.

```ini
version = 1
requires = base-textures
entry = body.ini
entry = misc/face.ini
```

This example selects `body.efvk` and `misc/face.efvk` together. An entry keeps the logical INI name for implicit namespaces, explicit includes and ordering. Its assets stay relative to the script directory. A native-only package may omit the corresponding INIs.

The loader compiles all named scripts before selecting them. Missing or disabled files, duplicate entries, unsupported capabilities and compilation errors leave the group on the legacy path. The usual sibling `.vkini` takes priority over `.ini` there. Other INIs still load, including shared helpers and the scripts of other characters. A nested manifest owns its own directory. See `nativeEntries`, `fallbackPacks` and warnings in `efmr.log` after startup or F10.

## Translucent geometry

Declare `translucent-draws` alongside `base-textures` in the manifest and use the command in place of the indexed draw. Native packs need only the mask texture. The runtime supplies the opacity and composition shaders.

```ini
[TextureOverrideFabric]
hash=11223344
handling=skip
drawindexed.translucent=96,0,0,1,ResourceOpacity,3,0
drawindexed.translucent=24,96,0,0.5

[ResourceOpacity]
filename=textures/opacity.dds
```

The first four arguments are index count, first index, signed base vertex and opacity. Each accepts a scalar expression. Opacity at or below zero omits the draw. Values above one clamp to one. A full opacity draw without a mask is an ordinary indexed draw.

The optional group specifies a named texture, a literal RGBA channel from 0 through 3 and a literal inversion flag of 0 or 1. The mask multiplies opacity for this draw only. Any bound material cutout still applies. Use `handling=skip` at the owning override to replace the original mesh once.

The runtime recognizes the skinned forward passes from their vertex and fragment interfaces. It keeps an opaque draw until [depth-copy validation and composition](draw-analysis.md#depth-copy-composition) succeed. Recognized shadow passes apply the same mask with per-pixel dithering and keep the game's distance fade. Unrecognized passes, unavailable mask resources and unsupported pipelines keep the ordinary mesh. A new manifest can coexist with legacy EFM TTL callers in other packages.

## Splitting large entries

Add `entry-parts` to the manifest to assemble multiple UTF-8 source files under one logical entry. List the parts directly below their entry in reading order.

```ini
version = 1
requires = base-textures, menu, entry-parts
entry = Menu.ini
part = Menu.parts/images.efpart
part = Menu.parts/layout.efpart
part = Menu.parts/actions.efpart
```

The entry file supplies the namespace and asset directory. A part can continue a section on a new line. Parts are never selected independently and cannot cross package boundaries or change the namespace. A missing, disabled, repeated, empty or invalid part leaves the package on its legacy path.

Use `python -B tools/entry_parts.py Menu.efvk preview` to partition a file without modifying it. The inactive manifest fragment only describes the split. Keep the original capabilities and other entries when merging it into a package.

## Applying textures

Immutable textures can share one GPU allocation across hard links and byte-identical copies. The runtime checks file identity first. For independent files up to 512 MiB it samples short windows and compares every byte of a candidate against a verified source. On volumes without a change journal it uses a full SHA-256 digest. This work happens on a cache miss. Explicit colour formats and reduced mip chains keep separate entries. After F10 each path must pass its own validity check. A shader write gets a private texture.

The runtime learns which shader and image requests preceded a slow PNG upload. It stores up to 1,024 pairs of path hashes in `ShaderCache/EFMR/ImageHints.bin`. A later launch resolves these hints only against current script declarations. F10 discards outstanding predictions and resolves the hints again. Each background result must match the locked source's file identity and journal change number. A missing or stale prediction falls back to ordinary loading in the same draw.

Material merges and predictions share two background decode slots of up to 64 MiB each. A PNG that took at least 75 ms to decode within two seconds of the first request can use one slot at startup. Unused predictions expire after two seconds and are collected at the next budget check. Vulkan allocation, upload and binding retain their original order.

For writable targets initialized from PNG files of up to 64 KiB, the first decode checks every RGBA byte of eligible single-level images. A completely zero image can use a Vulkan zero clear on a fresh private target. Reuse requires a byte-for-byte match of the encoded file, including its colour metadata.

When the file cache exceeds 512 MiB, the runtime can release a large, inexpensive image that has been idle for three minutes and was only used in its upload frame. It checks at most one path per frame and keeps images below 8 MiB, uploads that took over 12 ms, pending GPU references and files it cannot reopen at the same version. Reusing a released image requires a fresh upload at the original quality.

Under memory pressure, unpinned images become eligible after two seconds of inactivity. The runtime prefers inexpensive one-use images, then ranks slower images by measured upload cost. Images used across frames get a 32 ms allowance in that ranking to limit bursts of reuploads on a return visit. The runtime normally releases one image per frame. A deficit above 512 MiB, an exhausted driver budget or a device without a budget estimate allows up to four releases per frame.

Inside an `.efvk` draw callback, stage the textures for one material and apply them together.

```ini
material.diffuse = ref ResourceOutfitColor
material.lightmap = ref ResourceOutfitLight
material.normal = ref ResourceOutfitNormal
material = textures
drawindexed = 300, 0, 0

material.diffuse = ResourceTrim
material = textures
drawindexed = 60, 300, 0
material = clear
```

All three fields accept a resource, pool element, game pixel texture or `null`. They retain the source view and mip chain. Use sRGB views for colour authored in sRGB and linear views for light and normal data. The renderer resolves the roles on a recognised game pass. An unrecognised role keeps the game binding.

Applying textures replaces the previous selection and empties the pending fields. The second draw above uses just the trim override. An emitted draw keeps its own resource versions. Clearing the material discards pending and active overrides. The caller's next indexed draw starts empty, including after a script failure.

## Emission

Declare `requires = base-textures, glow` for a package that uses emission. Each value accepts a script expression. The following example completes a hue cycle in six seconds and reads the strength from a menu variable.

```ini
material.glow = ResourceEmissive
material.hue = time * 60
material.intensity = $strength
material = effects
drawindexed = 300, 0, 0
material = effects
```

| Field | Default | Meaning |
| --- | --- | --- |
| `glow` | `null` | Colour texture with coverage in alpha |
| `hue` | 0 | Rotation in degrees |
| `saturation`, `value` | 0 | Additive HSV offsets in percentage points |
| `mix` | 1 | Fraction of the three HSV offsets to apply, clamped to 0–1 |
| `intensity` | 1 | Linear emission multiplier |

`material = effects` snapshots the pending map and parameters, then resets them to their defaults. Applying again with no pending map turns emission off. Base textures remain active. A captured packet uses a dedicated SPIR-V variant with a 16-byte parameter block. Legacy draws can still select their own ShaderRegex pipeline in the same scene.

The main two-target pass needs a two- or four-component floating-point UV at location zero and a four-component colour output at location zero. The variant reads the first mip at repeating UVs. On covered pixels it writes the adjusted RGB multiplied by coverage and intensity, preserving game alpha and other outputs. Zero coverage preserves the original pixel. Unsupported shaders keep their original shading. Restart the game when first enabling glow so existing pipelines can acquire the variant.

## Checking a package

Build `ef_audit` with GPU tests enabled and run `ef_audit.exe <Mods> --material-probe` on a trusted fixture. The probe runs compute shaders and counts texture bindings in emitted packets using synthetic main-pass slots. Compare the same fixture with and without its manifest. The per-pass `packetCRC` covers draw ranges, texture names, dimensions, formats and emission parameters. It excludes pixel data. The probe cannot verify the game's slot assignment or final pixels.

## Cutout and rain

From 0.1.0.85, add `cutout` or `rain` to `requires` when using the corresponding maps. A package using all four capabilities declares `requires = base-textures, glow, cutout, rain`.

```ini
material.diffuse = ResourceCoat
material.rain = ResourceCoatWater
material = textures
material.cutout = ResourceCoatMask
material.glow = ResourceCoatLight
material = effects
drawindexed = 300, 0, 0
material = clear-effects
material = clear-textures
```

`material.cutout` follows the FXMap coverage rule. A texel with alpha below 1 discards the fragment before the game's shading, using repeating UV0 and the first mip. A shadow, depth or motion pass can use the same mask without emission. The pass needs a fragment stage with a recognised UV input. Forced early fragment tests cannot reliably discard earlier depth writes and keep the original pipeline. The log counts unsupported cutout draws as `unavailableCutouts`.

`material.rain` applies with the base textures. On a recognised three-plane projection, the runtime replaces the image used exclusively by the three samples. For animated drops, the shader reads the same image twice with different offsets. The native variant redirects the first load only, retaining the game's second lookup and sampler. Unrecognised patterns keep the game texture. The log separates `rainMaps`, `rainSamples` and `unavailableRain`. Check the result in wet weather before migrating a package. From version 1.1.0.257, `squad_wet` and `squad_rain` in `efmr-options.ini` make the squad wet in any weather for this check, see [Squad wetness](squad-wetness.md).

`clear-effects` and `clear-textures` clear the active group while preserving any newly staged values. To clear both groups and their pending values use `material = clear`. Restart after first enabling a capability that changes shader variants. F10 reloads scripts and textures on existing pipelines.

## Moving texture coordinates

Declare `uv-transform` to scale and shift the coordinates of one draw, for scrolling patterns and picture sheets. The transform is applied in front of the game's sampling and never reaches another draw.

```ini
material.uv = 1, 1, time * 0.1 % 1, 0
material.glow.uv = 2, 2, 0, $pulse
drawindexed = 300, 0, 0

; The cells of a 4 x 2 sheet, 12 per second
$cell = time * 12 // 1 % 8
material.uv = 0.25, 0.5, $cell % 4 * 0.25, $cell // 4 * 0.5
drawindexed = 60, 300, 0
material.uv = null
```

The four values are the scale of u and v, then the offset. Each is an expression, so a variable, an [animation driver or a curve](animation.md#duration-and-frequency-drivers) can supply it.

| Field | Moves |
| --- | --- |
| `material.uv` | every read of UV0: the game's textures, the emission and the cutout map |
| `material.diffuse.uv`, `.lightmap.uv`, `.normal.uv` | the samples of that texture, whatever the game did to its coordinates before |
| `material.glow.uv`, `material.cutout.uv` | the emission or cutout map |

- A field takes effect at once, like `no_fade`, and lasts until it is set again, set to `null` or cleared by `material = clear`. The save modes keep it. Both a transform of everything and one of a single texture apply, in this order.
- A cutout moves in the depth and shadow passes as well. `material.uv` also moves the coordinates of a game program that tests coverage there.
- Textures repeat, and every level of detail does too: leave a margin between the cells of a sheet, or store it without mips. Keep an offset small with `% 1`, a large one loses precision.
- Identity values cost nothing. Any other value selects a program of its own, once per combination of moved fields and pass. The values themselves never compile anything.
- A program whose reads cannot be moved as a whole keeps the original coordinates. A [translucent draw](#translucent-geometry) keeps them in its lit pass, since the compositor only repeats programs it knows. Draws with a custom shader are left to their author.
- Scripts outside of a native package, `.ini` or `.vkini`, accept the same fields without a declaration. The DX11 loader skips the lines.

Restart the game when a package first uses this. The interval log counts moved draws as `draw edits` and those without a usable program as `unavailable`.

Checked offline on compiled programs and pixel by pixel on the graphics card. Not yet seen in the game.

## Dissolving outfits

Declare `dissolve` to let an outfit change sweep through the mesh: the old parts vanish along a front, the new ones appear behind it. For the time of the sweep both are drawn, each cut at the same plane, in every pass of the mesh. The game's materials are not touched. Without a section nothing changes.

```ini
version = 1
requires = base-textures, dissolve
entry = body.ini
```

```ini
[NativeTransitionOutfit]
watch = $outfit, $jacket
duration = 0.6
from = 0, 0, 1.7
to = 0, 0, 0
edge = 0.04
light = 6, 3, 1
enabled = $fancy
active = $changing
progress = $front

[TextureOverrideBody]
hash = 11223344
match_index_count = 1200
handling = skip
vb0 = ResourcePositions
ib = ResourceIndices
transition = NativeTransitionOutfit, CommandListParts

[CommandListParts]
if $outfit == 1
    drawindexed = 900, 0, 0
else
    drawindexed = 600, 900, 0
endif
if $jacket
    drawindexed = 300, 1500, 0
endif
```

`transition` runs the command list. While one of the watched variables changes it runs it twice, first with the values of before for the leaving parts, then with the current ones. Everything that depends on a watched variable has to be decided inside of that list, draws and textures alike. Anything outside of it is drawn once and whole.

| Setting | Meaning |
| --- | --- |
| `watch` | 1 to 32 variables of this file. Any change starts the sweep |
| `from`, `to` | two points of the mesh at rest. The front starts as a plane through the first and ends at the second |
| `duration` | seconds, limited to 0.05–2 |
| `edge`, `light` | width of a glowing line along the front and its colour, in the units of the emission. Optional |
| `enabled` | zero takes changes over at once |
| `active`, `progress` | outputs for other effects: 1 during a sweep, and its position from 0 to 1 |

- The points are coordinates of the vertex buffer in `vb0`, before the pose. The sweep follows the body, and an arm that is raised in the game still belongs to the height at which it was modelled. Take the two points from the model file: many meshes of the game point up along Z.
- All values are expressions. They are evaluated once per frame, after keys and menus.
- Another change during a sweep goes to the new side at once, while the old parts keep leaving. A change back turns the front around. There are never more than two layers, and nothing is left one duration after the last change. Loading, F10 and switching a package off start without a sweep.
- Only skinned meshes dissolve. A rigid part changes at once.
- Nested lists may name other transitions. Inside a running one they only draw their current values.

A single draw can be cut by hand, for example by an [animation driver](animation.md#duration-and-frequency-drivers). The values are the progress, both points and optionally the width and colour of the edge. At 0 the part is whole, at 1 it is gone.

```ini
material.dissolve = $gone, 0, 0, 1.7, 0, 0, 0, 0.04, 6, 3, 1
drawindexed = 900, 0, 0
material.dissolve = null
```

Each pass needs a program of its own that discards. The runtime builds them in the background as soon as the mesh is drawn for the first time, so that the first change does not stall. A pass whose program cannot be edited shows the new parts whole and leaves the old ones out. Draws with a custom shader are treated the same way. A translucent part is opaque while it dissolves. The light only shows in the game's lit two-target pass.

Restart the game when a package first uses this. The interval log counts `dissolved` and `undissolved` draws under `draw edits`, and `transitions` lists sections, running and started sweeps.

Checked offline: the scripts, the programs of five kinds of pass, and each pixel of two layers on the graphics card. Not yet seen in the game.

## Videos as textures

Declare `video` to play a file in any texture slot: a diffuse map, an emission map, `ps-t` slots or the screen of a room that a texture override finds by its hash.

```ini
[ResourceClip]
type = Video
filename = screen.mp4
loop = on
time = $phase * 12.5

[TextureOverrideScreen]
hash = 11223344
match_index_count = 600
handling = skip
material.glow = ResourceClip
material = effects
drawindexed = 600, 0, 0
```

| Setting | Meaning |
| --- | --- |
| `filename` | a file inside of the package, relative to the script. Any format that Windows decodes: MP4 with H.264, WMV, AVI. HEVC needs its extension from the Microsoft Store |
| `loop` | an expression. Zero holds the last picture at the end. Default `on` |
| `time` | an expression in seconds, read once per frame, so a variable, an [animation](animation.md#author-defined-tracks) or a [performance](motion.md) can drive it. It may jump, which takes a moment. Omitted, the video plays while something shows it and waits otherwise |
| `format` | `B8G8R8A8_UNORM_SRGB` (default) or `B8G8R8A8_UNORM` for linear values |

- Only the picture is used. For its sound see [`NativeSound`](native-sound.md).
- The decoder works on a thread of its own, a few pictures ahead, and only while a draw binds the texture. It rests a moment after the last one, and after 15 seconds its memory is released. A draw never waits for it: the texture is black until the first picture arrives, and after a file that cannot be read.
- Pictures above 2048 pixels on the long edge arrive reduced. Each video keeps at most four images with all mips, and all videos together 256 MiB. A video that does not fit stays black and is named in the log.
- A video is no target and no source for `copy_desc` before its first picture, when its size is still unknown.
- F10 starts it again.

The log names failures as `Video left out: <file>: <reason>`. The interval log lists `videos playing`, the `pictures` shown, those that were `late` because every image was in use, and the memory of images and uploads. The images are part of `memory MiB usage`.

Checked offline with generated files: every pixel, seeking, looping and the images on the graphics card. Not yet seen in the game.

## Reading and restoring materials

Declare `material-state` from 0.1.0.86 for callbacks that read staged fields or temporarily replace another material. Texture reads return the pending view by reference. Numeric reads use the pending value or its default. Applying a group resets its pending fields.

```ini
material.diffuse = ResourceHat
ResourceSavedHat = ref material.diffuse
material = textures
material = save
material.glow = ResourceTrim
material.intensity = 4
material.intensity = material.intensity * $pulse
material = effects
drawindexed = 120, 0, 0
material = restore
drawindexed = 60, 120, 0
```

`save` and `restore` preserve the pending fields and both active groups. Use `save-active` with `restore-active` when a nested command should keep its changes to pending fields. Both forms nest in reverse order within one caller draw, including its post commands. Unpaired or mismatched operations fall back to the original draw. Neither form restores vertex buffers, ordinary game texture slots, or script variables.

## Overriding a single active field

From 0.1.0.88 declare `active-material` when directly reading or changing an applied value. The conditions `material.main` and `material.shadow` select recognised two- and five-target material passes. Both are false on unknown passes. They do not require an external shader filter.

```ini
if material.main
    material = save-active
    material.active.diffuse = ResourceAlternate
    material.active.textures_enabled = 1
    drawindexed = 120, 0, 0
    material = restore-active
endif
```

This example also needs `material-state` for the save and restore pair. The `active.` prefix selects the applied version of any named texture. Updates preserve other slots and pending assignments. The two enable flags `textures_enabled` and `effects_enabled` can suspend an applied group without clearing it. Direct writes leave the current flag alone. Applying a complete group enables it.

The applied numeric fields have already been mixed. `hue_turns` is measured in full rotations and `saturation_offset` and `value_offset` are in units of one, so an offset of 0.1 adds ten percentage points. `intensity` remains a linear multiplier. The `glow`, `rain`, `cutout` and `discard` capability checks still apply to active texture assignments.

## Camera fade

The runtime removes recognized screen-space camera dithering at shader creation, including game draws without a Mod entry. The same code is used for subsequent material and vertex overrides. Texture cutouts, zero alpha and independent discard tests remain active. For soft surfaces the opacity edit requires two instance thresholds tested against the same noise and a zero result on rejection. Effects that select a material weight instead keep their original opacity. The interval log reports distance, opacity and coverage edits under `visible modules`.

Declare `camera-fade` in `requires` to request the additional per-draw fade rule. The value can come from a key, a preference or a menu variable.

```ini
material.no_fade = $keep_visible
drawindexed = 300, 0, 0
material = clear
```

Zero leaves the module-wide behavior in effect. A nonzero value additionally suppresses the recognised instance-based dither test on compatible main and shadow passes. Both material save modes preserve this override. Clearing the material restores the default.

Without an explicit value the default comes from an existing RabbitFX switch bound directly to the pass's `w172`, when one is loaded. From 0.1.0.212 the [`no_fade` preference](visibility.md#native-feature-settings) supplies it otherwise, so native packs no longer need RabbitFX for this. The preference covers the same passes as the legacy rules. These are material passes with two or five colour targets, and depth or single-target passes in which the instance fade itself is recognised. Declaring `camera-fade` is only needed to set `material.no_fade`.

The renderer checks the pixel coordinate source, noise calculation, instance parameters and consumers of each dither condition. A separate texture-driven coverage decision retains the zero-coverage test. The interval counter `nativeNoFade` counts additional per-draw variants.

## Face shadow discard

The `discard` capability in 0.1.0.88 enables nonempty `material.discard` bindings. Apply them with `material = textures`. The runtime looks for an exclusive red-channel sample used by the game's five-target face shadow pass and keeps its sampler, bias and threshold. Unsupported passes, including ambiguous screen-space fades, keep the original image. Inspect `discardMaps` in the runtime log. An explicit null in a pending discard field is also supported under the older `material-state` contract.

Run `ef_audit.exe <Mods> --shadow-probe` to check packet selection with synthetic five-target bindings. This verifies script behaviour separately from identifying the actual game shader.
