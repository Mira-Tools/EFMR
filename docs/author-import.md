# Importing EFF and BEM author packages

The offline importer builds an independent EFMR native package. It reads EFF Format 3 author data, BEM v1 binary containers and BEM native ZIPs. The game never runs an EFF action interpreter, web page, external shader source or Lua program from the input. The original package and the user's saved choices stay in place.

Run the commands at the EFMR repository root. Source checkouts use `python -B -m tools.migration`. The installed command is `efvk-migrate` after installing `tools/migration[author]` with pip. Conversion uses NumPy. A native menu also uses Pillow, and Zstandard payloads need Python 3.14 or later. Use a separate output directory that does not exist.

A BEM ZIP may wrap its files in one folder, name payloads `0.bin` or keep them beside the manifest. A ZIP that holds several `.bem` files is a collection. Inspecting it lists one mapping per file under `packages`, with an `error` in place of a damaged one. Remove the packages you do not want. With a catalog, packages of other characters keep their template and get a `catalog_error`. The conversion writes one folder per package ID and publishes nothing when one of them fails.

## Identify the game draws

An EFF target identifies a Unity asset and a BEM target identifies a component. Neither uniquely specifies the Vulkan draw. Get an inventory first. The examples use PowerShell 7.

```powershell
python -B -m tools.migration .\Coat\mod.ini --author inspect > coat.json
python -B -m tools.migration .\Model.bem --author inspect > model.json
```

The inventory contains source identities and a template under `bindings`. Complete each entry you wish to replace and remove the others. Omitting a binding retains the original draw. The following example uses fictitious identifiers.

```json
{
  "name": "S_actor_example_cloth_01_lod0",
  "path": "assets/example/coat.fbx",
  "geometry_sha256": "<keep the digest from inspect>",
  "hash": "1234abcd",
  "count": 300,
  "first": 0,
  "strides": [16, 8, 12],
  "bones": ["Root/Spine", "Root/Spine/Arm"],
  "textures": {"_EmissionMap": "glow"},
  "parameters": {"_EmissionStrength": "intensity"}
}
```

- Keep the outer package ID, format, source digest and each selected target identity. The outer EFF digest identifies its INI. Per-binding geometry digests pin the editable snapshots. The BEM digest covers the complete file.
- `hash`, `count` and `first` describe the original draw's IB region. Use [draw analysis](draw-analysis.md) to check the active game version. Enter the exact target strides in binding order. Draws with the same hash, count and first index cannot be assigned twice.
- EFF uses the target path and full bone paths in palette order. BEM uses the resource identifier and its exact bone names. A separate `bone_aliases` object maps an exact source path or name to an exact target entry. Supply it only when the inverse binds and mesh spaces agree. Missing or ambiguous mappings fail the conversion.
- EFF stream 0 supports XYZ, XYZ with a packed normal/tangent frame, and 40-byte float frames. Stream 1 defaults to concatenated float UVs and vertex colour. For a packed layout provide `attributes` in BEM catalog order as `[Unity semantic, Unity format, dimension, stream]`. Supported UV and colour formats are Float32, Float16, UNorm8, SNorm8, UNorm16 and SNorm16. Stream 2 can be absent on static meshes, rigid at 4 bytes, normalized at 12 bytes or float at 32 bytes. Shape targets require 16-byte positions.
- BEM preserves position and UV bytes and remaps the skinning palette. Static meshes use their supplied vertex streams. The target attributes, when supplied, must agree with the source declaration. EFF morphs and BEM displacement frames use `shape.sparse` with compact target positions and a 32-bit map.
- EFF defaults map `_BaseMap`, `_BumpMap` and `_MetallicGlossMap` to diffuse, normal and lightmap. BEM maps by the original texture name. Explicit `textures` values accept `diffuse`, `lightmap`, `normal`, `glow`, `cutout`, `rain` and `discard`. Check colour space, channel meaning and UVs in the target material.
- Map scalar `parameters` to `intensity`, `hue`, `saturation`, `value`, `mix` or `opacity`. Emission parameters need a glow texture. The EFF `material.color` binding of channel a on `_BaseColor` uses the key `_BaseColor.a`. Translucent draws currently use a single instance at first instance zero. Other batches keep the ordinary replacement mesh.
- Set `menu_key` on the outer JSON object to a chord such as `F7` to create a paged native menu. The original program's panel layout is replaced by labelled buttons, sliders and actions. The importer keeps active character keys scoped to matched draws. Leave out the menu key to omit the panel.

## Dances of EFF packages

A package for EFF's stage holds sampled poses, a camera, music and timelines that join them. The importer writes one folder per timeline for EFMR's [performances](motion.md#performances-converted-from-eff). No draws and no character metadata are needed.

```powershell
python -B -m tools.migration .\Dances\mod.ini --author inspect > dances.json
python -B -m tools.migration .\Dances\mod.ini --author convert --mapping .\dances.json --output .\Converted
```

`motions` in the inventory lists the performances. Remove those you do not want. You can change `name`, which also names the folder. Everything else has to stay as it is. `unused_motions` in the report names those you left out. Copy the folders from `Converted\Motions` into `data\EFMR\Motions` and press F10. A package that also holds an outfit converts both at once; without entries in `bindings` only the dances are written.

| In the package | Result |
|---|---|
| `[Animation…]` with bone tracks, also through `[Variant…]` | `dance.efmotion`, one body per build. The builds `loli`, `girl`, `lady` and `male` start at 0, 0.752, 0.830 and 0.900 m of leg, and `default` serves those without an entry. With other names only, the limits lie halfway between the legs the poses were made for. |
| `face.N.control` | Expressions in the same file, as keys at 30 per second with an error below 0.0005 |
| `camera.curve` | `camera.efmotion` with the same keys, curves and cuts. `camera.height_ref` is worked into distance and height. Without one EFMR still follows the height of the character, where EFF keeps the camera as it is. |
| `camera.transform`, `camera.fov`, `camera.cuts` | The same file with a key for each thirtieth of a second |
| `[Audio…]` of the timeline | The music file with `offset` and `volume`. The game's own music is always muted meanwhile. |
| Several slots | Up to four dancers in the order of the stage. Further ones are reported. |
| A bone animation without a timeline | A performance of its own |

Both encodings of `.effanim` files are read: plain samples and those packed with the Animation Compression Library. The importer decodes the latter itself, so nothing has to be installed. Rotations are stored in 48 bits, which is exact to about 0.005 degrees.

Not converted, and listed under `issues`: props, which need a model that no draw of the game replaces, `[StageRule…]`, contacts between characters, offsets of a slot, changes in the size of bones, and value tracks of the package's own models. Slopes, story scenes and everything else around a performance follow EFMR's own rules. The result has to be checked in the game.

## Use BEM character metadata

If you have the BEM tools' verified character catalog, the matching skeleton metadata and a known working EFMI or EFMR script, use them together. No game assets or third-party catalog are distributed with EFMR.

```powershell
python -B -m tools.migration .\Coat\mod.ini --author inspect --catalog .\catalog\actor.json --skeleton .\catalog\skeletons\actor.json --reference .\KnownGood > coat.json
```

The importer accepts an exact mesh and single triangle submesh, the catalog's verified original index evidence, and a matching local IB hash and count. It checks the character identity, version snapshot and layout. EFF also requires identical world and UI bone paths and compatible inverse bind poses, including those of the source snapshots. A target with absent or conflicting evidence stays in `review`. Count-only candidates appear there for investigation. Disabled script subtrees and old bridge-specific files do not supply evidence. A successful check still depends on the catalog and reference being valid for the installed game.

## Materials of one BEM component

The game draws each material of a mesh separately. In most meshes all materials cover the whole index buffer. Leave `slots` empty for them. Some meshes have one index range per material. List those in the order of the materials, so that their counts add up to `original_index_count`.

```json
"count": 2778,
"slots": [
  {"hash": "1234abcd", "count": 2052, "first": 0},
  {"hash": "5678abcd", "count": 726, "first": 2052}
]
```

Each replacement piece then uses the game's material of its own slot, and pictures for a kept mesh reach the right one. Take the hashes from a capture. An inspection with a catalog lists the ranges under `slots` in `review` with the local selectors that match them. Materials over a shared range cannot be told apart: pieces are drawn with every shader of the range, and different pictures for a kept mesh are reported and left out. Pieces with the material of another component keep the shader of the first slot.

The remaining values of `material_overrides`, `material_parameter_bindings` and the material bindings of drivers go to the game's own materials as [`NativeEngineMaterial`](live-objects.md#引擎材质) sections. The report lists them under `engine_materials`. A scalar property named under `parameters` in the binding stays with the draw instead. Three rules decide what arrives:

- A material of the game has one set of values. Pieces that show together, share a slot and ask for different values leave it as the game sets it, and an issue names the properties. Pieces that never show together each get their own section.
- `material_slot` of a driver counts the pieces that are visible at that moment, or the materials of a kept mesh. While the driver plays it overrides sliders and fixed values. When it stops without either, the material goes back to the game's value instead of the lower end of its range.
- Shader pass names with other characters than letters, digits and underscores have no native setting.

`root_offset` and `target.prop_offsets` become [`NativeNode`](live-objects.md#节点偏移) sections for the scene and menu models, listed under `nodes`. A root path that starts at `Bip001` is placed below `Root`.

`bone_aliases` in `sources` shows the other names a package knows for its bones. The `bones` of a binding may use any of them.

## Skeletons of BEM 1.6

A package can bring a skeleton with other proportions, moved joints or added bones. The importer writes the tables for the runtime's [retarget](skeleton.md#skeletons-of-another-shape) and binds every part that the new bones need. A mesh whose bones all stay as in the game takes the ordinary path, and so does a package whose skeleton changes nothing.

```powershell
python -B -m tools.migration .\Model.bem --author inspect --catalog .\catalog\actor.json --skeleton .\catalog\skeletons\actor.json --rolling-cb 2 > model.json
```

- `rolling_cb` in the mapping is the vertex constant slot of the rolling configuration, as for [EFF poses](#cross-component-eff-poses). A skeleton of its own cannot be converted without it.
- The game's pose is read from the matrices of the bound parts. Keep the binding of every part that owns bones, also of parts the package hides or keeps. Kept parts that hang on moved bones of the game are redrawn with the new pose.
- `skeletons` in the mapping holds the game's inverse bind matrices, which an inspection with `--skeleton` fills in. They often differ from the rest pose. Without them the importer takes those that the package repeats for unmoved bones and derives the rest, which can shift the affected vertices.
- The report lists for each resource the changed and added nodes, the parts that supply poses (`suppliers`), where the bind matrices came from (`binds`) and how far the hands moved at rest (`hands`).
- `inferred` names the bones of the game that no bound part owns. They hang from their parents at their rest pose. `Root` and `Bip001` are usually among them.

Weapons and props stay on the game's hands. A package's own `prop_offsets` still apply. The scene and menu models share their draws, so the scene model's skeleton serves both, and an issue says when the two differ. Pieces on a skeleton of their own cannot be translucent. Draws with several instances or with matrices in a constant buffer keep the original.

## Sounds of BEM drivers

A driver's `sound` becomes a [`NativeSound`](native-sound.md) that starts with the driver, after `offset_seconds`, and ends when it pauses, stops or finishes. `gain` is its volume, and `loop` repeats it. A driver that has nothing but a sound is converted too. The sound also ends when the model has been out of sight for two seconds, so nobody keeps hearing a character that left.

`sounds` in the report names the section and the file. At most eight sounds are converted, and only kinds that Windows decodes: WAV, MP3, M4A, AAC, FLAC, OGG and WMA. A native sound lasts ten seconds at most. The importer measures this for WAV files. Others that are longer stay silent and are named in the log as `Sound left out`. Start and end follow the picture to within a frame, but a long loop runs on its own clock and can drift from the movement.

## Web pages of BEM packages

A BEM package can hold a page of its own, `ui/index.html` with everything it loads, and a cover. The importer copies both into the converted folder and never opens them. EFMR does not show pages. A manager that does has to serve only the files of `ui`, without access to the network, and to answer the page's requests through the [control channel](control.md#values-and-set). `import-report.json` describes the options for this under `ui`.

| Field of `ui` | Meaning |
|---|---|
| `entry`, `files`, `bytes` | The start page, relative to the folder of the Mod, and the size of what was copied. |
| `omitted` | Files that no page can load, such as scripts for other programs. They are not copied, because EFMR reads the scripts of every subfolder. |
| `info` | Name, author and version of the package and the character it is for. |
| `groups` | Option groups with their choices in order. The value of `variable` is the index of the choice. |
| `parameters` | Sliders with `min`, `max`, `step`, `default` and `neutral`. The value of `variable` is the one of the package. |
| `available_when`, `constraints` | The package's own conditions, unchanged. The whole selection has to fulfil every constraint; otherwise the game's own model is shown. |
| `drivers` | `section` is the one that [`list`](control.md#animation-tracks) reports for `play`, `pause`, `speed` and `stop`. |

`variable` is spelled as in the reply to `values`, which gives the index for `set`. Changes that belong together go into one `set`, so that the page's choices take effect at once or not at all. This needs a native menu: convert with `menu_key`. An issue says so when it is missing.

A page with a path that leaves its folder, a name that Windows treats specially, two names that only differ in case, or a link makes the conversion fail. A page may have up to 8192 files and 512 MiB. Without an `index.html` the page is left out.

## Further index buffers of a component

The scene model and the model of the character menu normally share their meshes. Where they do not, the binding of one of them leaves the other as it was. List the other draw under `also`, and both show the same replacement. The vertex layout and the order of the bones have to agree.

```json
"hash": "1234abcd", "count": 300, "first": 0,
"also": [{"hash": "5678abcd", "count": 300, "first": 0}]
```

This works for a component with a single index range and without a skeleton of its own or poses from other parts.

## Cross-component EFF poses

For a confirmed rolling pose layout add `--rolling-cb 2` to the catalog inspection to use VS constant buffer 2 and the matrix stream at VS t0. Set the slot to the actual captured configuration. Omit it for ordinary in-component binding.

For an otherwise compatible target with missing bones, inspection looks for independent suppliers with verified original index evidence and a matching local selector. Both model roots and every referenced bone must agree on its full path and inverse bind. The result lists each donor's IB range and remap under `rolling`. The owner retains its palette prefix. At most 15 donors can supply additional rows and the merged palette has at most 256 bones. If several suppliers own the same bone they must have equivalent bindings.

The output uses EFMR's [spatial identity and pose dependencies](skeleton.md#cross-component-poses). A supplier without a replacement contributes its pose and replays its original draw. The merged replacement requires one instance at first-instance zero, a 65,536-byte configuration with 4,091 declared vector rows, and a 16-byte matrix stride. The original draw stays visible until identity is established and the required poses are available. Multi-instance and inline-palette draws stay on the ordinary game path for that target. Late-pose draws cannot also request translucency.

## Convert and check

```powershell
python -B -m tools.migration .\Coat\mod.ini --author convert --mapping .\coat.json --output .\Trial\Mods\Coat
ef_audit.exe .\Trial\Mods --material-probe
ef_audit.exe .\Trial\Mods --shadow-probe
ef_audit.exe .\Trial\Mods --scene-probe Coat
```

Output includes `ef-vulkan.mod`, `author.efvk`, deduplicated resources under `data` and `import-report.json`. The report lists source-to-variable and target-to-draw mappings, control numbers, included capabilities, omitted targets and outstanding issues. The namespace follows the package ID. Keep only one active conversion per ID. Upgrade by converting to a new directory. The importer does not edit an active library or merge user settings. The audit probes use simulated draw layouts. Verify actual materials, selectors and motion in the game before relying on a conversion.

## Which source features transfer

| Source | Supported operations | Limitations |
|---|---|---|
| EFF Format 3 | INI assembly, EFFMESH v6 editable geometry, DDS, skinned and static parts, visible conditions, shape weights, parameter defaults, derived values, material values of bindings, tracks and lasting rules, simple press/cycle/hold keys, numeric actions, parameter-change rules, sampled channels, dances with camera, expressions and music | Requires an editable snapshot. Event processing uses changes at frame boundaries in source order. Value tracks use native playback and bone tracks become [performances](#dances-of-eff-packages). Physics, game animation graphs, shader changes, transitions, normal deltas and lower LOD substitutions need separate adaptation. |
| BEM v1 | Fixed appearances, option groups and constraints, component keep/hide/replace, conditional draws, texture slots, static resource targets, body parameters, sparse shape frames, looping and one-shot waveforms, morph and material drivers, sounds of drivers, material values, keywords, passes and queues, prop and root offsets, changed and added bones | Atypical material donors retain the current shader. Unsupported target declarations fail conversion. Executable code is outside the importer. Sounds of drivers longer than ten seconds are left out. A web page and a cover are [copied](#web-pages-of-bem-packages) for the manager. |

EFF material values arrive as [`NativeEngineMaterial`](live-objects.md#引擎材质) sections for slot 0 of the target's mesh, unless `parameters` in the binding names a role for them. This covers `[Binding…]`, `[MaterialTrack…]` and rules without `on` and `scope` on a `Material…` or a `Part….material_slots[0]`, including `animation.sampled(…)`. Colours and vectors need all four channels, because the game's material takes them together. A single channel can still be mapped, for example `"_BaseColor.a": "opacity"`. Parts that show together share one material of the game, so their own values only apply while the others are hidden.

A BEM package that asks for a capability the importer does not know is converted without it and the report names it under `unsupported_capabilities`. The conversion fails when the name concerns meshes, bones or skinning, and for ASTC pictures, which desktop graphics cards cannot read. `game_baseline` is the game version the package was made for. An issue points out a catalog of another game version.

What a BEM package can hold beyond that has no counterpart in EFMR:

| Source | Result and reason |
|---|---|
| Pieces with the material of another component | They keep the shader of the component's own slot. A draw can only change the material that the game bound for it, and that of the other component is not at hand there. |
| Pictures for textures other than the base colour, normal map and lightmap | Named in an issue unless `textures` in the binding gives them a role. Which slot such a texture has differs between the variants of a shader, and the package does not say how the game identifies the original. |
| Weapons and skill models in `inspect --catalog` | Listed in `review`. The catalog describes the scene and menu model of a character only. Their bindings can be filled in by hand. |
| `normal_encoding` | Not needed. The picture goes into the game's own slot as it is, as BEM does on Windows. Only phones convert it. |
| ASTC pictures, BC6H, other vertex layouts | Refused, see below. |

The native menu follows `selection_constraints` and `available_when`. A group with up to six choices under such rules has one button per choice, and the choices that would leave the package's combinations are greyed out. Longer lists keep a single button that skips them.

Supported BEM texture payloads are RGBA32, BC1, BC3, BC4, BC5, BC7 and R8 with data length checked across every mip. The installer and external BEM runtime remain available for features that require the original engine integration.

Run `tests/test_author_import.py`, `tests/test_author_bem.py`, `tests/test_author_skeleton.py`, `tests/test_author_eff.py` and `tests/test_author_motion.py` with `python -B` for generated fixtures. Set the environment variable `EFMR_AUDIT` to the local audit executable to also check the generated native entries and replacement plans through EFMR.
