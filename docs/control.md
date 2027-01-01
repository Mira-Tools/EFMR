# Manager control pipe

From version 1.1.0.248, QAQR and other tools on the same computer can operate the loaded mods through a named pipe instead of sending keys to the game window. The pipe works while the game is in the background. Every request gets a reply that says whether it took effect. A tool can reload the scripts, hide and show all mods, list the controls that mods declare, and use those controls. The pipe cannot read or write files, run code or read memory.

## Connecting

The pipe is `\\.\pipe\EFMR.Control.<pid>`, where `<pid>` is the process id of `Endfield.exe` as reported in `loader-status.json`. The runtime creates the pipe when it starts. The log records `Control pipe EFMR.Control.<pid>`, or `Control pipe unavailable error=<code>` with a Win32 error.

1. Open the pipe with `CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr)`.
2. Call `SetNamedPipeHandleState` with `PIPE_READMODE_MESSAGE`.
3. Check that `GetNamedPipeServerProcessId` returns the game's process id.

The pipe serves one client at a time. Opening it while another client is connected fails with `ERROR_PIPE_BUSY` (231). Wait with `WaitNamedPipeW` and try again. The runtime closes a connection that sends no request for 30 seconds, and one that does not read its reply within 5 seconds. Connect for a batch of requests rather than keeping the pipe open.

### Who can connect

* The pipe accepts only local clients.
* Its access list admits SYSTEM and the user account that runs the game. When the game runs elevated, it also admits elevated administrators.
* Its integrity label equals the game's own level and forbids reading and writing from below it. A process that is not elevated cannot connect to an elevated game. QAQR must run elevated, as the loader already requires.
* The runtime creates the pipe as the first instance of its name. If another process already holds the name, the runtime does not serve and logs error 5, or 231 when that process allows only one instance. A client that checks the server's process id cannot be deceived by such a process.

## Messages

Each request is one pipe message of at most 1024 bytes. Each reply is one pipe message of UTF-8 JSON, at most 1 MiB. Send the next request only after reading the reply.

```
efmr/1 <id> <command> [<argument> ...]
```

* A request consists of printable ASCII words separated by single spaces. One final LF or CRLF is allowed.
* `efmr/1` is the protocol version. A different number returns the `version` error.
* `<id>` is chosen by the client and returned in the reply. It has 1 to 64 characters from `A-Z`, `a-z`, `0-9`, `.`, `_` and `-`.
* A number is a decimal integer from 0 to 4294967295 without a sign or leading zeros.
* A slider value is a finite decimal number of at most 32 characters, for example `0.5`, `-2` or `1.5e-1`.

Every reply has these fields.

| Field | Meaning |
|---|---|
| `protocol` | Always `1`. |
| `id` | The request's identifier, or an empty string if it could not be read. |
| `ok` | `true` if the request took effect. |
| `error` | Only when `ok` is `false`. See [Errors](#errors). |

Clients should ignore unknown fields, which future versions may add.

## Commands

| Request | Effect |
|---|---|
| `status` | Reports the runtime version and state. |
| `reload` | Reloads the scripts as F10 does and replies when the reload has settled. |
| `mods hide`, `mods show` | Hides or shows every mod, as `mods_key` does. |
| `pack` | Lists the Mod folders and whether they are switched on. |
| `pack enable <generation> <packs> [disable <packs>]` | Switches Mod folders on, and others off, for this session. `pack disable` takes the same in reverse. |
| `pack keys on <generation> <packs>`, `pack keys off …` | Lets the script keys of Mod folders respond or not. |
| `perf` | Reports frame times, graphics memory and what each Mod folder costs. |
| `perf show`, `perf hide` | Shows or hides the [performance panel](visibility.md#performance-panel). |
| `perf compare`, `perf cancel` | Measures the scene with and without the Mods, or ends that early. |
| `layers` | Lists the canvases of the game's interface and the groups in them. |
| `layers hide <ids>`, `layers show <ids>`, `layers show all` | Hides or shows some of them. |
| `voices` | Reports the [voice languages and packages](voices.md). |
| `dash` | Tells whose [special dash](dash.md) goes on, and how often it did. |
| `hotkeys` | Lists the loaded key bindings, their source files and shortcut conflicts. |
| `files <generation> <offset>` | Lists the current script sources one page at a time. |
| `list` | Lists script keys, native menu controls and available animation tracks. |
| `play <generation> <track>` | Resumes the track and selects it in its group. |
| `pause <generation> <track>` | Holds the active track in place. |
| `motion` | Lists the [performances](motion.md) and reports what plays. |
| `motion play <library> <index>` | Starts a performance. |
| `motion stop`, `motion pause`, `motion resume` | Controls it. |
| `motion seek <seconds>`, `motion loop on`, `motion loop off` | Moves within it or repeats it. |
| `motion reload` | Reads `efmr-motion.ini` and the `Motions` folder again, without the scripts. |
| `motion place <dancer> <x> <y> <z> <turn>`, `motion place <dancer> reset` | Puts a dancer, or the stage with 0, somewhere else. |
| `speed <generation> <track> <value>` | Sets a finite playback multiplier from 0.1 through 4. |
| `stop <generation> <track>` | Releases a native animation driver to its manual value and resets its phase. Ordinary time tracks return `unsupported`. |
| `key <generation> <key> [back]` | Uses a script key once. |
| `button <generation> <menu> <control> [secondary]` | Uses a native menu button. |
| `slider <generation> <menu> <control> <value>` | Sets a native menu slider. |
| `values <generation> <pack>` | Lists the variables that the menus and keys of a Mod folder write. |
| `set <generation> <pack> <index>=<value>[,<index>=<value>…]` | Changes several of them at once, or none. |
| `login` | Reports who stands on the [title screen](login.md), and who and which motions there are to choose from. |

### Animation tracks

When the scripts provide [animation tracks](animation.md), `list` includes an `animations` array. Each entry has an `index`, a relative `source` path, a display `name`, a `group` (empty for an independent track), `active`, `paused` and `speed`. From 1.1.0.367, a track that a `[NativeAnimation…]` section declares has the `section` name in lower case. Duration and frequency tracks additionally publish `driven`, `stopped` and `finished`. A stopped or finished driver reports `paused` for older clients, and `play` restarts it from zero. Send the entry's index with the generation from the same reply. After switching groups, read the list again to see which tracks are active. An old generation returns `stale`, hidden Mods return `mods_hidden` and an inactive track cannot be paused.

### motion

`motion` lists the folders of `Motions` and the state of the current performance. Added in 1.1.0.370; older runtimes return `unknown_command`.

```json
{"protocol":1,"id":"m","ok":true,"library":2,"phase":"playing","current":0,"time":12.40,"length":184.33,"loop":false,"problem":null,
 "sets":[{"index":0,"id":"My dance","name":"My dance","dancers":1,"camera":true,"music":true}],
 "cast":[{"dancer":1,"name":"chr_0003_example_postmodel","standIn":false}],"places":[{"dancer":0,"x":0.500,"y":0.000,"z":-1.000,"turn":90.0}]}
```

`phase` is `idle`, `loading`, `playing` or `paused`. Send `library` from the same reply with `play`. After F10 and `motion reload` the folders are read again. If there are others then, or in another order, the number changes, and an old one returns `stale`. An index that does not exist returns `not_found`. `play` answers as soon as the files are being read. Ask again to see whether it plays. `problem` tells why the last request did not, for example a damaged file or no character in the world.

`cast` lists who dances now, and is empty while nobody does. `standIn` marks a [copy](motion.md#who-dances) of somebody who is not in the squad. `places` lists what was [moved](motion.md#placing-the-dancers): `dancer` 0 is the stage, `x`, `y` and `z` are metres to the right, up and forward, and `turn` is in degrees. `motion place` sets one of them, also while nothing plays, and the runtime saves it after a second. Numbers beyond 5 m, 2 m in height or 360 degrees, and a dancer above 8, return `range`. Runtimes without this command return `malformed` and leave both fields out.

`motion reload` answers at once and reads the folders in the background. A performance goes on with the new settings, also one with stand-ins, which a reload of the scripts would end. Runtimes before 1.1.0.435 return `malformed`.

### voices

`voices` reports what `efmr-voices.ini` does. It changes nothing. Older runtimes return `unknown_command`.

```json
{"protocol":1,"id":"v","ok":true,"state":"active","language":"chinese","shortLines":"following","languages":[{"name":"japanese","state":"loaded"}],"heard":["chr_0000_example"],
 "packs":[{"file":"example.bevoice","name":"Example","version":"1.0.0","author":"Example","enabled":true,"entries":12,"recognised":11,"used":10,"error":null,"problems":["entry 3 chr_0000_example_line: the file is not in the package"]}],
 "translated":30,"supplied":5,"failures":0,"missing":null}
```

| Field | Meaning |
|---|---|
| `state` | `off` without the file or with `enabled = off`, `waiting` and `starting` until the game runs, then `active`, or `unavailable` if this version of the game lacks something. |
| `language` | The voice language of the game, `null` while unknown. |
| `shortLines` | `off`, `idle` while nobody needs another version, `following`, or `unavailable`. |
| `languages` | The other languages that are needed, and whether their recordings are `loaded`, `not downloaded` or `failed`. |
| `heard` | Speakers so far, at most 256, by the names that the settings take. |
| `packs` | The enabled packages that can be read, in their order, then the others in the `Voices` folder. They are empty while the feature is off. |
| `entries`, `recognised`, `used` | Lines in the package, those that the game knows, and those that no package above it has. The last two are 0 until the game was asked. |
| `error` | Why none of the package can be used, otherwise `null`. |
| `problems` | The first lines that were left out, and why. |
| `translated`, `supplied` | Short lines read in another language, and recordings of packages given to the sound engine. |
| `missing` | What this version of the game lacks, otherwise `null`. |

### login

`login` only reads. The choice is made in [`efmr-login.ini`](login.md) (in Chinese). Older runtimes return `unknown_command`.

```json
{"protocol":1,"id":"t1","ok":true,"state":"shown","character":"chr_0000_example","motion":"",
 "current":{"character":"chr_0000_example","motion":"A_actor_example_idle","automatic":true},"problem":null,
 "characters":["chr_0000_example"],"motionsOf":"chr_0000_example","motions":["A_actor_example_idle","A_actor_example_idle_sp_01"]}
```

| Field | Meaning |
|---|---|
| `state` | `off`, `connecting`, `unavailable` if this version of the game lacks something, `away` from the title screen, `waiting` for the game to read its tables, `loading`, `shown`, or `kept` if the administrator stays. |
| `character`, `motion` | The settings. Both can be empty. |
| `current` | Who stands there now, or `null`. `motion` is `null` when the controller of the character moves it by itself. `automatic` is `false` for the motion of the settings. |
| `problem` | Why the administrator stays, or `null`. |
| `characters` | Everyone in the game's table whose model is on this computer. Empty until the feature was on while the game had its table. |
| `motionsOf`, `motions` | The motions of one character, usually the one of the settings. |

The lists come from the running game and stay known until it ends. Away from the title screen nothing is loaded for them, so the first request for a character returns the motions of somebody else or none. It also has them looked up: ask again after a second, until `motionsOf` names the character. `motions` stays empty for a character without any.

### dash

`dash` reports the [sustained special dash](dash.md). Older runtimes return `unknown_command`.

```json
{"protocol":1,"id":"d1","ok":true,"state":"active","enabled":true,"holding":null,"holds":3,"seconds":21.4,"laps":9,"refused":0,"released":{"key released":2,"jump":1},"characters":[{"name":"chr_0013_aglina","support":"verified","enabled":true,"present":true,"reason":null}],"missing":null}
```

`state` is `off`, `waiting for Unity`, `starting`, `active` or `unavailable`, in which case `missing` names what this version of the game lacks. `enabled` is the switch of the settings file, `holding` the character whose motion goes on right now. `holds`, `seconds` and `laps` count since the game started, and so does `released`, by [reason](dash.md#停下的条件). `refused` counts dashes that could not go on.

`characters` lists the squad and everybody who was seen with a special dash. `support` is `verified`, `untested`, `unseen`, `no`, `looping` or `none`, see [which characters](dash.md#哪些角色可以用), and `reason` tells why not. Only `verified` ones are `enabled` without a line in `efmr-dash.ini`, and an `untested` one can be switched on there. `present` is `false` for somebody who has left the squad.

### status

The pipe answers `status` itself, even before the game's first frame or while the game presents no frames.

```json
{"protocol":1,"id":"s1","ok":true,"version":"1.1.0.250 1a2b3c4d5e6f","ready":true,"generation":4,"hidden":false,"menuOnly":false,"reloading":false,"scripts":31,"nativeEntries":26,"fallbackPacks":0,"failures":0}
```

| Field | Meaning |
|---|---|
| `version` | Runtime version and build, as in the log's first line. |
| `ready` | Frames are running. Every other command returns `not_ready` while this is `false`. |
| `generation` | Identifies the loaded script set. See [Generations](#generations). |
| `hidden` | All mods are hidden. |
| `menuOnly` | The `menu_only` setting is on. |
| `reloading` | A reload is in progress. |
| `scripts`, `nativeEntries`, `fallbackPacks` | Loaded script files, native entries and native packs that fell back to their legacy scripts. |
| `failures` | Loading faults of the current script set. |

`status` is published after each frame. A field can lag a change by one frame.

### reload

`reload` starts the same background reload as F10. The reply arrives when the reload has settled, which can take several seconds. A reload requested while another is in progress replaces it, and both requests receive the result of the last one.

```json
{"protocol":1,"id":"r1","ok":true,"generation":5,"scripts":31,"nativeEntries":26,"fallbackPacks":0,"shaderConflicts":0,"failures":0,"unprovided":0,"ms":42.7}
```

`unprovided` counts variables that some expression reads but no declaration, assignment or runtime output provides. They always read as zero. The log names each one; see [Unprovided variables](draw-analysis.md#unprovided-variables). `ms` is the time the render thread spent switching to the new scripts. If the runtime keeps the current scripts, the reply has `"error":"reload_failed"` and a `reason`.

| `reason` | Cause |
|---|---|
| `loading` | The new scripts could not be read or compiled. |
| `save` | Pending menu values could not be saved before the switch. |
| `initialize` | The new scripts failed to start. |

### mods

`mods hide` shows the game's original draws, and `mods show` restores the mods. It works even when `mods_key` is `off`.

```json
{"protocol":1,"id":"m1","ok":true,"hidden":true,"changed":true}
```

`changed` is `false` if the mods were already in the requested state. A reload shows the mods again.

### pack

`pack` lists the Mod folders of the current scripts. A tool can switch a folder off and another one on without renaming files or leaving the game. Older runtimes return `unknown_command`.

```json
{"protocol":1,"id":"p1","ok":true,"generation":5,"packs":[
 {"index":0,"path":"Mods\\Role\\Coat","enabled":true,"keys":true,"native":true,"scripts":1,"bindings":4,"requiredBy":[2]}]}
```

| Field | Meaning |
|---|---|
| `index` | The number for `pack` requests with the generation of the same reply. |
| `path` | The folder, relative to the runtime folder. A folder with an `ef-vulkan.mod` is a pack. Other scripts belong to the outermost folder below `Mods` that holds a script itself, and a script directly in `Mods` stands alone. One Mod can therefore have several packs; its packs are those whose path starts with its folder. |
| `enabled` | `false` while the folder is switched off. It stays in the list. |
| `keys` | `false` while its script keys do not respond, either by `pack keys off` or by [`efmr-menu-only.txt`](#menu-only-setting). |
| `native` | The folder has a manifest. |
| `scripts`, `bindings` | Number of script files and of `[Key…]` sections. `bindings` is 0 for a folder that is switched off. |
| `requiredBy` | Packs that would lose something if this one alone were switched off. |

`<packs>` is one index or several joined by commas, without spaces. To replace one outfit by another, put both in one request, so that no frame shows both or neither:

```
> efmr/1 p2 pack enable 5 3 disable 0
< {"protocol":1,"id":"p2","ok":true,"generation":6,"scripts":31,"nativeEntries":26,"fallbackPacks":0,"shaderConflicts":0,"failures":0,"unprovided":0,"ms":41.3}
```

* A folder that is switched off behaves as if it were not installed: no selector matches, and its keys, menus, animations and shader rules are gone. The scripts load again in the background for this, as after `reload`, and the reply has the same fields and arrives when the new scripts are in place. If the folders already are as requested, the reply comes at once.
* The choices last until the game exits and survive F10. The runtime writes nothing to disk. Like every reload, a switch shows hidden Mods again. A manager that wants to keep them sends them again after the next start, all in one request.
* A folder whose shared variables, command lists or filled resources, such as a buffer of bones, another enabled pack uses is not switched off alone. The reply is the error `required` and nothing changes. `requiredBy` names each pack with the `needs` it would lose and the first shared name. Switch those packs off in the same request or leave the folder on. Names that the other pack defines itself do not count, and neither do writes to another pack's variables.

```json
{"protocol":1,"id":"p3","ok":false,"error":"required","requiredBy":[{"index":2,"path":"Mods\\Role\\Shoes","needs":[0],"name":"$\\coat\\height"}]}
```

`pack keys off` has the effect of an `efmr-menu-only.txt` in the folder, and `pack keys on` restores the keys even if that file is there. The `menu_only` setting still silences every script key.

### perf

`perf` returns the numbers of the [performance panel](visibility.md#performance-panel), whether it is on screen or not. The other `perf` requests reply with the same object. Older runtimes return `unknown_command`.

```json
{"protocol":1,"id":"f1","ok":true,"panel":false,"hidden":false,"seconds":9.99,
 "frames":1190,"average":8.395,"median":8.310,"p99":12.020,"fps":119.1,"low1":83.2,
 "hitch":{"ms":45.1,"ago":12.3},"memory":{"usage":10035.2,"budget":15257.6,"peak":10240.0},
 "mods":{"ms":1.236,"draws":312.0},"packs":[{"path":"Mods\\Role\\Coat","ms":0.410,"draws":42.0}],
 "compare":{"state":"done","part":null,"remaining":0.0,"reason":null,
  "shown":{"frames":358,"average":8.400,"median":8.300,"p99":12.000,"fps":119.0,"low1":88.0},
  "hidden":{"frames":395,"average":7.600,"median":7.500,"p99":10.900,"fps":131.6,"low1":96.1}}}
```

| Field | Meaning |
|---|---|
| `seconds`, `frames` | The game time that the frame numbers cover, up to ten seconds, and its game frames without generated ones. |
| `average`, `median`, `p99` | Milliseconds per game frame. |
| `low1` | Frame rate of the slowest 1% of the frames, as `gameLow1Fps` in the log. |
| `hitch` | The last frame of at least 20 ms that also took twice as long as usual, and how many seconds ago it ended, or `null`. |
| `memory` | MiB of graphics memory. `budget` is what Windows currently grants the game. |
| `mods` | Milliseconds per frame that the runtime spends on the render thread to match draws, run scripts and replace draws, and the number of draws issued by scripts. |
| `packs` | Up to 32 [Mod folders](#pack) by their part of it. `ms` covers their scripts and the recording of their draws, averaged over two seconds. The time the graphics card needs is in none of these numbers, only in the frame times. |

The runtime measures only while the panel is on, a comparison runs or a tool asks. The first reply after a pause therefore has `"frames":0`. Ask again after a second or more, and at least every ten seconds to keep it going.

`perf compare` shows all Mods for three seconds and hides them for three, each after half a second to settle, and then restores what was there before. Stand still in the scene to compare. While it runs, `state` is `running`, `part` is `shown` or `hidden` and `remaining` counts the seconds. Afterwards `state` is `done` and both halves have their numbers. It ends as `stopped`, and also restores the Mods, when the game loses the focus (`reason` `unfocused`) or on `perf cancel` (`cancelled`). When the player or another request shows or hides the Mods meanwhile (`switched`), or the scripts reload (`reload`), that state stays. Without the focus the request returns `unavailable`, because the game draws at another rate in the background. The log keeps the result in a `Performance comparison done` line.

### layers

`layers` lists the parts of the game's interface, so that a tool can hide the map or the quest list and leave the health bars. Older runtimes return `unknown_command`.

```json
{"protocol":1,"id":"y1","ok":true,"state":"ready","complete":true,"layers":[
 {"id":3,"parent":null,"name":"HudPanel(Clone)","order":100,"canvas":true,"world":false,"hidden":false},
 {"id":4,"parent":3,"name":"MiniMap","order":100,"canvas":false,"world":false,"hidden":true}]}
```

| Field | Meaning |
|---|---|
| `state` | `connecting` until the game has answered for the first time, then `ready`. `unavailable` if this version of the game lacks something; the log names it. Only `ready` has layers. |
| `complete` | `false` if the game has more layers than the runtime lists: 256 canvases with 64 groups each and 1024 in total. |
| `id` | Belongs to this one object. A page that the game builds anew has other ids. |
| `parent` | The root canvas that contains it, or `null` for a root canvas. |
| `name` | The name in the game, without a translation. |
| `order` | The sorting value of its canvas. Canvases in front come first, and groups follow their canvas in the order of the game. |
| `canvas`, `world` | It is a canvas of its own, and its canvas hangs in the scene instead of on the screen. |
| `hidden` | Hidden by this command. What the game itself hides is listed as `false`, and inactive groups are missing. |

The first request connects the runtime to the interface. That takes a few seconds with the game in front, so ask again while `state` is `connecting`. Later lists come from the next frame of the game, or `unavailable` after two seconds without one.

`layers hide 4,7` hides the layers and `layers show 4,7` restores them. Use ids of the last list; an id that is not in it returns `not_found` and nothing changes. Hiding a canvas hides everything in it. Listing takes the game a moment, so ask when the user opens the list and not in a loop.

The runtime sets the opacity of the layer and leaves its objects active, so its buttons still respond to the mouse, and the game's own changes of the opacity take effect when the layer returns. Hidden layers stay hidden when scripts reload through the pipe. F10 shows all layers again, and so does the next start of the game. To hide the whole interface use [`hud_key`](visibility.md#hud-and-mod-visibility). The log has one `Interface layers` line with the number of listed and hidden layers whenever they change.

### hotkeys

Send `efmr/1 h hotkeys` to inspect the current bindings. Older runtimes return `unknown_command`. A client can still use their `list` for script keys, subject to its size limit.

The reply carries `generation`, `hidden`, `menuOnly`, `menu` and `outline` from the running game. From 1.1.0.278, `outline` follows `outline_key` at once. `phoneLayout` describes the [phone layout](phone-layout.md): `enabled` is the option as `phone_layout_key` last left it, `state` is `off`, `waiting for Unity`, `starting`, `active` or `unavailable`, `shown` is the layout on screen (`touch`, `keyboard`, `controller` or `unknown`), `changedBy` is who changed that last (`settings`, `key`, `game` or `none`), `keysLost` counts keys that no control on screen takes any more, and `missing` names what this version of the game lacks. `camera` contains the switches `present`, `enabled`, `padToggle`, `dof` and `path`. From 1.1.0.261, `camera.pad` contains the eleven [gamepad bindings](camera.md#gamepad-bindings) as strings under their original `pad_` names, including defaults for omitted fields. The chord stays in the reply when `padToggle` is false. Changes to files on disk enter this snapshot only when the runtime loads them. This request never builds the menu control list, reads script variables or executes expressions.

| Field | Meaning |
|---|---|
| `files` | Deduplicated UTF-8 paths relative to the runtime folder, with backslashes. Only files declaring a loaded key or menu appear. The path identifies the actual source of the section header, including a selected `.vkini`, `.efvk` or joined `.efpart`. |
| `keys` | Script keys in the same order and format as the full `list`, with `file` in place of `variables`. |
| `menus` | Each menu's `index`, `file`, `scope`, `section`, `active`, `open`, current `page` and `bindings` in runtime order. |
| `shortcuts` | Framework shortcuts and, when the camera settings are present, its keyboard bindings. |

`file` is a zero-based index into `files`, or `null` if the source cannot be reported safely. Group by file even when several packages use the same namespace. An absolute or parent-relative scope becomes an empty string.

Each binding has `event`, `chords` and `enabled`. Chords use one name for each key, such as `prior` for `pgup` and `;` for `oem_1`. Only Ctrl and Alt keep the spelling of the script. The events are `toggle`, `open_at`, `primary`, `secondary`, `hold`, `accept`, `alternate`, `close`, `move`, `shortcut` and `active_shortcut`. The last two have a numeric target `page`, including zero. Movement has `dx` and `dy` in design pixels. The runtime includes default bindings and expands controller alternatives for both menus and script keys.

`active` reports the menu input state at its last update, including focus and viewport checks. `enabled` applies the binding's active, character or open condition and the global hide switch. A press can still require a fresh edge, menu focus or a hit on a particular control. A closed or inactive menu can reserve a key for the entire generation.

Each shortcut gives its `id`, selected `key` (`"off"` when unbound) and `disabledBy`. The original framework ids are `framework:hud_key`, `framework:mods_key` and `framework:outline_key`. Newer runtimes add `framework:perf_key` and `framework:phone_layout_key`. From 1.1.0.260, `framework:reload`, `framework:capture` and `framework:skip` report the [selected keyboard shortcuts](visibility.md#keyboard-shortcuts). The top-level boolean `hunting` reports whether capture is enabled, even for temporary captures. Both hunting rows remain present while disabled. Skip also requires a specific draw filter.

From 1.1.0.367, ids `bind:0`, `bind:1` and so on are the [user shortcuts](#user-shortcuts) in the order of their file. `key` is then a chord such as `ctrl 1`, and the row also has the `source`, `section` and `action` of the line and `found`, which is `false` while the loaded scripts have no such target. A user shortcut works when `found` is `true` and `disabledBy` is `null`.

Camera ids use `camera:` followed by the action name from `efmr-camera.ini`. A non-null `disabledBy` means configuration cleared that binding after a conflict. For example, these rows show a script, a menu and a framework shortcut taking priority.

```json
[
  {"id":"framework:hud_key","key":"f6","disabledBy":{"key":0}},
  {"id":"framework:mods_key","key":"f7","disabledBy":{"menu":0,"binding":1}},
  {"id":"framework:outline_key","key":"f9","disabledBy":null},
  {"id":"camera:toggle","key":"f9","disabledBy":{"row":"framework:outline_key"}}
]
```

Indices refer to this reply's `keys`, `menus` and the selected menu's `bindings`, starting at zero. Where several script or menu bindings claim the same single key, the first match in runtime order identifies the winner. A null result means no conflict disabled the shortcut. Feature switches still apply.

### files

Take `generation` from `status` or `hotkeys` and start at offset `0`. For example, `efmr/1 f files 5 0` can return a single page.

```json
{"protocol":1,"id":"f","ok":true,"generation":5,"files":["Mods\\Pack\\main.efvk","Mods\\Pack\\menu.efpart"],"next":null}
```

Use each non-null `next` as the next request's offset with the same generation. Treat it as an opaque, strictly increasing integer. Pages contain up to 512 paths and may end earlier to fit the 1 MiB reply limit. `null` ends the listing, including an empty first page. A nonzero offset at or beyond the end returns `range`. On `stale`, discard the pages and restart with the new generation. Older runtimes return `unknown_command`.

The runtime indexes the active compiler's source records on the first request of a generation. Queries work while mods are hidden and never scan the disk. Each path is relative to the runtime folder. The list includes selected scripts without key bindings, explicit includes, and each joined `.efpart` after its entry. On native package fallback it lists only the scripts actually selected. The bootstrap `d3dx.ini`, manifests, assets and skipped files are outside this list. Joined parts can make the path count exceed the `scripts` count from `status`. Indices from `hotkeys` refer only to that reply's own file table.

### list

`list` returns the controls of the current generation.

```json
{"protocol":1,"id":"l1","ok":true,"generation":5,
 "keys":[
  {"index":0,"scope":"mods\\outfits\\coat.ini","section":"keycoat","type":"cycle","keys":["f8"],"back":["f6"],"steps":3,"current":1,"on":true,
   "variables":[{"name":"$\\mods\\outfits\\coat.ini\\coat","value":1}]}],
 "menus":[
  {"index":0,"scope":"panel","section":"nativemenuwardrobe","active":true,"open":false,"page":1,
   "controls":[
    {"id":1,"kind":"button","page":1,"image":"resource\\panel\\outfit","enabled":true,
     "primary":{"writes":[{"variable":"$\\panel\\outfit","kind":"cycle","operand":3,"value":0}],"page":null,"close":false,"run":false},
     "secondary":null},
    {"id":2,"kind":"slider","page":1,"image":null,"enabled":true,"variable":"$\\panel\\tint","value":0.5,"min":0,"max":1}]}]}
```

The reply is a single line. It is wrapped here for reading.

When the full reply would exceed 1 MiB, the runtime returns a subset with `"truncated":true`, `totalKeys`, `totalMenus` and `totalControls`. The totals count entries before filtering. The subset keeps keys with forward chords that can be pressed remotely, enabled sliders and enabled buttons that write values or run commands in active menus. Whole entries can be omitted to stay within the limit. A partial list can be empty. Always address actions by the returned `index` and `id` fields, which keep their original values even when there are gaps. A complete reply omits the four extra fields.

`keys` lists every `[Key…]` section of the loaded scripts in load order. Presets are not listed.

| Field | Meaning |
|---|---|
| `index` | The `<key>` argument of `key`. |
| `scope` | The file's `namespace`, or else its path below the runtime folder, in lower case. Files of one mod share a folder prefix. |
| `section` | The section name in lower case. |
| `type` | `activate`, `hold`, `toggle` or `cycle`. |
| `keys`, `back` | The compiled chords that use the key and step a cycle back, including controller alternatives. |
| `steps` | Number of steps. A cycle has one step for each column. |
| `current` | The step last used, or `null`. |
| `on` | A toggle or held key is in effect. |
| `variables` | Every variable that the key's steps assign, with its current value. |

`menus` lists every native menu in load order.

| Field | Meaning |
|---|---|
| `index` | The `<menu>` argument of `button` and `slider`. |
| `scope`, `section` | As for keys. |
| `active` | The menu's `active` expression is nonzero and the `menu` setting is on. Controls of an inactive menu cannot be used. |
| `open` | The menu is open on screen. |
| `page` | The menu's current page. A button can change it. |
| `controls` | Buttons and sliders. Panels and drag pads are omitted. |

Each control has these fields.

| Field | Meaning |
|---|---|
| `id` | The `<control>` argument. It is the control's position among all controls of the section, from 1, so the ids of a menu can have gaps. |
| `kind` | `button` or `slider`. |
| `page` | The page that shows the control, or `null` for every page. |
| `image` | The image resource, or `null` for the built-in background. Use it to recognise a control. |
| `enabled` | The control is visible and enabled now. Only enabled controls can be used. |

A button has `primary` and `secondary`, each `null` or an action.

| Field | Meaning |
|---|---|
| `writes` | Assignments in order. `variable` and its current `value`. `kind` is `set` with `operand` as the assigned value, `cycle` with `operand` as the count, `copy`, or `other`. |
| `page` | The page that the action opens, or `null`. |
| `close` | The action closes the menu. |
| `run` | The action calls a command list. |

A button whose action sets a variable to a fixed value, together with the current value of that variable, tells whether the corresponding choice is selected.

A slider has `variable`, its current `value`, and `min` and `max`, the range of values the slider can produce.

### key

`key <generation> <key>` acts as a short press of the key. `back` steps a cycle backwards. The key runs its conditions, transitions and command lists exactly as for a real press, without its `delay`. An `activate` or `cycle` key is released on the next frame, which runs its release commands, unless the player is holding it. A `toggle` key changes state. A `hold` key cannot be used and returns `unsupported`.

```json
{"protocol":1,"id":"k1","ok":true}
```

The result `unavailable` means that the step's condition is false, or that a cycle without wrapping is already at its end. Nothing changes in that case.

### button and slider

`button <generation> <menu> <control>` runs the button's primary action, and `secondary` runs its secondary action. `slider <generation> <menu> <control> <value>` sets the slider's variable to the value. The value must lie between `min` and `max`, inclusive.

The menu does not need to be open, the control does not need to be on the current page, and the game window does not need focus. The control must be enabled and its menu active. The action applies as a click would. It assigns its variables, runs its command list, changes the page or closes the menu, and the runtime saves persistent values to `efmr-user.ini` as for a click.

```json
{"protocol":1,"id":"b1","ok":true}
```

### values and set

`button` and `slider` change one control at a time. A page with its own controls, such as the web page of a converted package, needs to change several options together, because a step on the way may be a combination that the package does not allow. Older runtimes return `unknown_command` for both requests.

`values 5 0` lists what the menus and script keys of pack 0 can change. The pack's index comes from [`pack`](#pack) with the generation of the same reply.

```json
{"protocol":1,"id":"v1","ok":true,"generation":5,"pack":0,"values":[
 {"index":0,"name":"$\\panel\\outfit","value":0,"choices":[0,1,2],"min":null,"max":null,"any":false},
 {"index":1,"name":"$\\panel\\tint","value":0.5,"choices":[0.5],"min":0,"max":1,"any":false}]}
```

| Field | Meaning |
|---|---|
| `index` | The number for `set`. It stays the same until the generation changes. |
| `name`, `value` | The variable, as in the `writes` of a button, and what it holds now. |
| `choices` | Single values that a button or key can give it, in ascending order, and the starting value of a persistent one. |
| `min`, `max` | The range of its sliders, or `null` without one. |
| `any` | A drag pad or a computed assignment writes it, so every finite number counts as allowed. |

```
> efmr/1 s1 set 5 0 0=2,1=0.25
< {"protocol":1,"id":"s1","ok":true}
```

* All values change before the scripts of the same frame run, so no frame shows a part of them. Persistent ones are saved to `efmr-user.ini` as after a click.
* Each value has to be one of the `choices` or within the range. If one of them is not, the reply is `range`, and for an unknown index `not_found`. Nothing changes in either case.
* Other variables of the pack cannot be read or written. Those of a pack that is switched off are not listed.
* The menu need not be open or active, so options can be set before the character appears. The runtime does not check `enabled_if` and does not run the command list of a button. A tool that offers combinations has to know which ones the package allows; for converted packages [`import-report.json`](author-import.md#web-pages-of-bem-packages) holds the rules.

## User shortcuts

From version 1.1.0.367, players can give their own keys to the animations, buttons and sliders of any loaded Mod without changing the Mod. The runtime reads the optional `efmr-binds.ini` beside the runtime DLL at startup and on F10. Without the file nothing is sampled.

```ini
[binds]
ctrl 1 = Mods\Role\Coat\main.efvk, NativeAnimationWave, toggle
f6 = Mods\Role\Coat\menu.efpart, NativeMenuMain, button 3
shift f6 = Mods\Role\Coat\menu.efpart, NativeMenuMain, button 3 secondary
ctrl right = Mods\Role\Coat\menu.efpart, NativeMenuMain, slider 5 +0.05
ctrl left = Mods\Role\Coat\menu.efpart, NativeMenuMain, slider 5 -0.05
```

Each line is `keys = source file, section, action`.

* The keys are any of `ctrl`, `shift` and `alt` and then one key, separated by spaces. The key names are those of the [keyboard shortcuts](visibility.md#keyboard-shortcuts), without F10. Modifiers that the line does not name must be up, and the named ones have to be down before the key. Each combination can appear once.
* The source file is the path relative to the runtime folder, as in the `source` of an animation in [`list`](#list) or the `file` of a menu in [`hotkeys`](#hotkeys). For a joined entry both the entry and the part work. Case and the kind of slash do not matter, and the path may contain commas.
* The section is the `[NativeAnimation…]` or `[NativeMenu…]` section of that file.
* For an animation the action is `play`, `stop` or `toggle`. `toggle` stops a running track that has a duration or frequency and pauses any other running track; the next press plays it again. `stop` works only on tracks with a duration or frequency.
* For a menu the action is `button <id>`, optionally with `secondary`, or `slider <id> <step>` with a step such as `+0.05` or `-0.1`. The ids are those of the controls in `list`. A slider key moves the value by one step within the slider's range. Held, it repeats after 0.4 seconds, 20 times a second.

The actions are those of the pipe and follow the same rules: the menu need not be open, but it must be active and the control enabled, and hidden Mods do not change. Use UTF-8, at most 65536 bytes and 128 shortcuts. If any line is wrong the runtime logs its number and keeps the previous shortcuts. A target that is not loaded, such as a disabled Mod, only leaves its own line without effect.

User shortcuts come last. A line loses its keys when the same press already works the reload key, a script key, an enabled menu, `hud_key`, `mods_key`, `outline_key`, the capture keys while capture is on, or a key of the free camera. Script keys and menus count with their exact chords: a script that listens for `1` alone also answers to Ctrl+1, one that listens for `no_modifiers 1` does not. The game keeps receiving the keys as well.

## Generations

`generation` changes whenever another script set takes over, after a reload or when the game recreates its device. Indices of keys and menus are valid only within the generation that `list` reported. A `key`, `button`, `slider`, `values` or `set` request with any other generation returns `stale`. List again before retrying.

## Errors

| `error` | Meaning |
|---|---|
| `malformed` | The request does not follow the format. |
| `version` | The protocol version is not `1`. |
| `too_long` | The request exceeds 1024 bytes. |
| `unknown_command` | The command is not known. |
| `not_ready` | No frames are running, or the game's device closed while the request waited. |
| `stale` | The generation does not match. |
| `not_found` | No key, menu, control, pack, variable or layer has that index. |
| `unsupported` | A `hold` key, `back` on a key that is not a cycle, a slider used as a button or the reverse, or a button without that action. |
| `inactive` | The menu's `active` expression is zero. |
| `unavailable` | The control is hidden or disabled, or the key did nothing. |
| `range` | The slider value is outside `min` and `max`, a value of `set` is not allowed, a place is out of reach, or the file cursor is out of bounds. |
| `menu_disabled` | `menu=off` in `efmr-options.ini`. |
| `mods_hidden` | All mods are hidden. Keys and controls do not change while hidden. |
| `failed` | A script fault stopped the action. A menu action is rolled back. The log's fault summary counts the fault. |
| `reload_failed` | The reload kept the current scripts. See `reason`. |
| `required` | Other packs use something of a pack that the request would switch off. See [pack](#pack). |
| `too_large` | The complete `hotkeys` snapshot or a single file entry cannot fit in a reply. Older runtimes also return this error for an oversized `list`. |
| `timeout` | The game did not handle the request in time. |
| `closing` | The runtime is shutting down. |

## Timing

* The pipe has its own thread. `status` never waits for the game.
* Every other request runs on the render thread at the next presented frame, where the scripts run. `reload`, `mods`, `pack`, `hotkeys`, `files`, `list`, `values` and `set` run before the scripts. Keys apply where pressed script keys apply, and buttons and sliders where native menus handle input, both after the `[Present]` commands and before the `post` commands of that frame. The next frame draws with the result.
* A reply to `key`, `button` or `slider` is sent after that frame's scripts. The next `list` shows the new values.
* A menu takes at most one button or slider request per frame. Further requests for the same menu run on the following frames in order.
* If the game presents no frames, for example while minimised, a request waits up to 10 seconds and a reload, also by `pack`, up to 120 seconds, then returns `timeout`. A request that had not started by then never runs. A reload that had started still completes. Its result appears in the log and in `status`.
* While no request is waiting, each frame only reads one flag and compares the published status.

## Diagnostics

From 1.1.0.296, `efmr/1 <id> diagnostics` reads the log settings at the next frame boundary.
Append `hunting` to also reload the capture file and its shortcuts, or `probe` to check the UI marker
and start another series if enabled. A change to the master switch always refreshes both.
The reply is the usual success acknowledgement or an error. No scripts reload and the generation stays the same.

`efmr-diagnostics.ini` beside the runtime contains a single `[diagnostics]` section.
Each of these optional entries accepts `on` (default) or `off`. Startup and F10 also read this file.
Invalid files leave the current choices in effect.

| Entry | Records |
| --- | --- |
| `enabled` | Local log and all captures. Off preserves the files and their settings. Resuming within a session appends to its log. |
| `statistics` | Ten-second frame, script, graphics and memory totals |
| `slow` | Driver timings and slow frame breakdowns |
| `features` | Periodic UID, LOD, camera, squad, upload block and HDR reports |
| `samples` | Automatic draw samples and frame transitions |
| `menu` | Menu shortcut and following frames |
| `controls` | Individual control requests and outcomes |

The master switch also pauses [manual captures](draw-analysis.md) and sampling requested by
`efmr-ui-probe.flag`. It does not change the game's crash upload policy. Turning off Streamline
observation stops its log output. Shared hooks remain installed until the game exits.

## Log lines

Each settled reload, from F10 or the pipe, writes one line.

```
Reload settled request=<ids> ok=1 generation=<n> scripts=<n> nativeEntries=<n> fallbackPacks=<n> shaderConflicts=<n> failures=<n> unprovided=<n> ms=<ms>
Reload settled request=<ids> ok=0 reason=<reason> generation=<n>
```

`<ids>` joins the identifiers of the `reload` requests that this reload answers with commas. It is empty after F10 alone. A tool that only reads `efmr.log` can wait for the line that contains its own identifier.

Each load writes one line for each [user shortcut](#user-shortcuts), for example `User shortcut ready key=ctrl 1 action=toggle section=nativeanimationwave source=mods\role\coat\main.efvk`. `conflict` in place of `ready` ends with `with=` and the winner: `script key <index>`, `menu <index>` or the id of a runtime shortcut. `target not found` means that the loaded scripts do not have the section or the control. With the `controls` log category on, each use writes `User shortcut key=ctrl 1 stop result=<ok or error>`.

After a load with choices from `pack`, the log records `Packs switched for this session disabled=<n> keys=<n>` and one `Pack off <path>` line for each folder that is switched off. `Pack kept for <path> name=<name>` explains a refused request.

The log also records `Control reload request=<id>` when a reload request arrives, and `Control <command> request=<id> result=<ok or error>` for `mods`, `key`, `button`, `slider` and `set`.

## Menu-only setting

With `menu_only=on` in `efmr-options.ini`, the keys of script `[Key…]` sections no longer respond. See [Native feature settings](visibility.md#native-feature-settings). The pipe can still use those keys.

To silence just one Mod for this session, use [`pack keys off`](#pack). To keep it silent, leave the global switch off, put an empty `efmr-menu-only.txt` in the Mod's folder and press F10. Remove the file and press F10 to restore its bindings. This covers scripts in that folder and its subfolders. Joined parts follow the location of their entry. A shared script outside that tree keeps its keys.

The `keys` and `back` lists for those sections become empty. The runtime releases the shortcuts for other Mods or the camera. A native menu keeps its own shortcuts. A legacy menu implemented with `[Key…]` stops taking input. Control clients can still trigger supported actions by index after reading the new generation.

## Example

The client connects to `\\.\pipe\EFMR.Control.12345` and sends these messages in turn. Each line after `>` is a request and each line after `<` is the reply.

```
> efmr/1 s1 status
< {"protocol":1,"id":"s1","ok":true,"version":"1.1.0.250 1a2b3c4d5e6f","ready":true,"generation":4,"hidden":false,"menuOnly":false,"reloading":false,"scripts":31,"nativeEntries":26,"fallbackPacks":0,"failures":0}
> efmr/1 r1 reload
< {"protocol":1,"id":"r1","ok":true,"generation":5,"scripts":31,"nativeEntries":26,"fallbackPacks":0,"shaderConflicts":0,"failures":0,"unprovided":0,"ms":42.7}
> efmr/1 l1 list
< {"protocol":1,"id":"l1","ok":true,"generation":5,"keys":[],"menus":[{"index":0,"scope":"panel","section":"nativemenuwardrobe","active":true,"open":false,"page":1,"controls":[{"id":1,"kind":"button","page":1,"image":null,"enabled":true,"primary":{"writes":[{"variable":"$\\panel\\outfit","kind":"cycle","operand":3,"value":0}],"page":null,"close":false,"run":false},"secondary":null},{"id":2,"kind":"slider","page":1,"image":null,"enabled":true,"variable":"$\\panel\\tint","value":0.5,"min":0,"max":1}]}]}
> efmr/1 b1 button 5 0 1
< {"protocol":1,"id":"b1","ok":true}
> efmr/1 t1 slider 5 0 2 0.75
< {"protocol":1,"id":"t1","ok":true}
> efmr/1 t2 slider 5 0 2 1.5
< {"protocol":1,"id":"t2","ok":false,"error":"range"}
> efmr/1 b2 button 4 0 1
< {"protocol":1,"id":"b2","ok":false,"error":"stale"}
```

The log of the game then contains these lines among others.

```
Control reload request=r1
Control reload preparing scripts in background
Reload settled request=r1 ok=1 generation=5 scripts=31 nativeEntries=26 fallbackPacks=0 shaderConflicts=0 failures=0 unprovided=0 ms=42.7
Control button request=b1 result=ok
Control slider request=t1 result=ok
Control slider request=t2 result=range
Control button request=b2 result=stale
```
