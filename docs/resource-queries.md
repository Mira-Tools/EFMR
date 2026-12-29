# Resource and pool queries

## Buffers and textures

`ResourceFile->Size` reads the byte count from file metadata. EFMR caches
the count until script reload. The first command that needs the bytes still
loads the file. A bound range reports its own byte length. A
`match_byte_width` predicate checks the entire allocation.

`ps-t0->Array` reads the layer count of the underlying texture, including
when the game exposes one layer through that slot. `ref` preserves the
allocation. `copy_desc` inherits the count unless the destination overrides
it. A named resource with a literal `array = N` declaration returns that
number directly, including a buffer whose declaration sets an element count.
Reading the buffer through a pipeline slot returns `-4` for `->Array`.

| Query result | Meaning |
| --- | --- |
| `-1` | The requested size or layer count is unknown. |
| `-2` | No resource is bound. |
| `-3` | A buffer size was requested from a texture. |
| `-4` | A layer count was requested from a buffer or volume. |

The upload path supports single-layer 2D Mod images. Querying a game
texture's layer count does not enable array uploads.

## EFMI resource filters

```ini
[FilterSleeve]
match_format = BC7_UNORM_SRGB
match_dhash = 1042084108210420
match_confidence = 0.90

[FilterChoice]

[CommandListReplaceSleeve]
FilterChoice = ref FilterSleeve
run = SnapshotInitialTextures
ps-t[FilterChoice] = ref ResourceSleeve
drawindexed = 300, 0, 0
run = RestoreInitialTextures
FilterChoice = null
```

Use the difference hash of the original texture in the sampled view's colour
space. A filter compares the original pixel shader bindings, including when
an earlier rule has already replaced them. All slots tied for the nearest
match qualify. A later rule needs an equal or smaller distance to replace a
slot again. The inclusive limit is `floor((1 - match_confidence) * 64)`.
The default confidence is 0.75. A zero and a nonzero hash have distance 64.

`@FilterChoice` returns zero for an empty filter. A reference follows the
selected filter's identity, format and confidence. Use `copy` for an
independent copy of the metadata. Assigning `null` clears a reference.
`FilterChoice->Format` and `FilterChoice->Confidence` read the selected
metadata. `ps-t0->HammingDistance(FilterSleeve)` returns a distance from 0
to 64, `-1` for unavailable comparison data and `-2` for an empty binding.
Slot replacement requires a valid `match_dhash`. A format alone cannot
select every texture in that format.

EFMR samples a 9 by 8 grid from a full upload of a read-only, single-layer
2D texture. It prefers the smallest available mip with both dimensions at
least 256, falling back to the top level. It samples only the needed texels
and BC blocks, with separate linear and sRGB results. It skips swizzled
views, missing upload data and GPU-written levels. After F10 a newly
enabled filter may need the game to upload the texture again if the
staging bytes have already changed. There is no GPU readback for matching.
File queries accept a selected DDS level or decoded WIC image up to 64 MiB.

## EFMI commands and frame values

`no_view_cache` works with `ref`, `copy`, `copy_description` and
`unless_null`. The script VM resolves each transfer's bindings again
on execution. Legacy `analyse_options` and `dump` directives have no
effect on the Vulkan capture configuration.

`frame_time` is the last game-frame interval in seconds. `fps` uses
the reciprocal of a smoothed interval with 10% weight on each new sample,
ignoring zero intervals and pauses longer than a second. Both start at
zero. `hunting` reports whether draw capture is enabled. `frame_analysis`
reports whether it is recording.

For EFMI menus, `cursor_screen_x` and `cursor_screen_y` are desktop pixel
coordinates. `cursor_window_x` and `cursor_window_y` are client pixels.
Native packages keep their existing client coordinates for both names.
`cursor_x` and `cursor_y` are normalized client coordinates.
`cursor_showing`, `cursor_hotspot_x` and `cursor_hotspot_y` query the
system pointer only when requested by a loaded script.

## Recognized graphics helpers

Some EFMI CrossIB packages use a 4,096-point draw to copy a vertex
constant buffer through a pixel UAV. EFMR checks the declarations, entire
command sequence and both shader bodies before selecting a direct copy.
The source is the actual b1, b2 or b3 register. A complete 4,091-row
declaration supplies five zero rows at the end. A complete 4,096-row
Mod buffer bound by an earlier component keeps all its own rows. A
truncated mapped range cancels the replacement and rolls back the draw.

The high-resolution hover printer uses the original compute stage to
lay out text and native quads to render it. The recognized program uses
one 1,024 by 384 font, four-tap interpolation and premultiplied blending.
EFMR checks the full shader source and graphics state. The stock Core
printer retains its own point lookup. A different geometry shader or
pixel UAV cannot opt into these paths by reusing a filename.

## Pools

```ini
[PoolParts]
pool_size = 4

[PoolMirror]

[CommandListInspect]
PoolMirror = ref PoolParts
$capacity = PoolMirror->Size
$slot = PoolMirror[-1]->Index
$same = @PoolMirror === @PoolParts
$bytes = PoolMirror[-1]->Size
```

Here the capacity is four, the wrapped slot is three, and both pool
identities compare equal. `$bytes` reads the buffer size in slot three.
`#PoolParts` is shorthand for the capacity and `#PoolParts[-1]` for the
resolved slot. A declared pool defaults to one slot. Pool identities are
valid for comparisons within one script load.

An unassigned FIFO key returns `-1` for `->Index` unless the pool allocates
on a read miss. An ordinary custom resource returns `-2` and a pipeline
slot returns `-3`. `@PoolParts[3]` identifies the resource held in the slot,
so two slots referencing the same resource compare equal.
