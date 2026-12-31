# MikuMikuDance motions

EFMR plays MikuMikuDance motion files (`.vmd`) on the player's own characters, with the camera work and the music that belong to them. No conversion in Blender is needed. Any character works, because the motion is fitted to the character's own skeleton when it starts. Replaced meshes, cloth and weapons follow, since they take their pose from the game.

The files stay on this computer. A performance is visible only in the local game and does not move the character's entity.

## Files

Put each performance in a folder of its own under `Motions` beside the runtime.

```text
data\EFMR\Motions\
  My dance\
    dance.vmd
    camera.vmd
    music.mp3
```

Without a `set.ini` the names decide. A `.vmd` with `camera` in its name is the camera, one with `face`, `lip` or `morph` holds expressions, and the others are motions for up to four dancers in name order. A motion file that contains only camera keys counts as the camera. The first audio file is the music. Windows decodes WAV, MP3, M4A, AAC, FLAC and WMA.

A `set.ini` in UTF-8 names the files instead. The layout is the one other Endfield tools use, so their folders can be copied over.

```ini
[set]
name=My dance
motion=dance.vmd
motion2=second.vmd
camera=camera.vmd
face=face.vmd
music=music.wav
audio_offset=0
```

`motion2` to `motion4` belong to further dancers. `audio_offset` is in seconds: the music's time is the motion's time plus this offset, so a negative value starts the music later. Only files in the same folder are read. Folders whose name starts with `DISABLED` are left out. F10 reads the folders again.

## Settings

The optional `efmr-motion.ini` beside the runtime binds keys and changes the defaults. These are the defaults, with no key bound.

```ini
[motion]
enabled=on
folder=Motions
play=off
pause=off
next=off
previous=off
loop=off
camera=on
music=on
volume=0.6
squad=off
stop_on_move=on
stop_in_fight=on
fade=0.4
camera_distance=1
camera_height=0
camera_fov=0
```

- `play` starts the current performance and stops it when pressed again. `next` and `previous` start the neighbouring one. Key names are those of the [free camera](camera.md). A key already used by a script, the camera or the runtime is refused and named in the log.
- With `squad=on` a motion for one dancer is danced by the whole squad, each on their own spot. A performance with several motions always gives the second and later parts to the other members, in one formation around the main character.
- `camera_distance` multiplies the distance of the camera, `camera_height` raises its target in metres and `camera_fov` widens the view in degrees. Height and distance already follow the height of the character.

## While it plays

- The clock follows the music when there is any, and real time otherwise. The game's own music is muted meanwhile. Pausing the game holds the dance.
- The free camera takes precedence over the performance's camera. Turning it off returns to the performance.
- The dance ends when the character moves, a fight starts, a story scene or loading begins, or another character is selected. The pose fades back into the game's animation.
- Foot placement on slopes, hand targets and looking at things are switched off for the dancer, because they would bend the pose.
- A motion made for a model with other proportions keeps its directions. Hands that touch each other or the face in the original can miss by a few centimetres.

## Diagnostics

The interval log has one `Motion` line when something changed: the state, the number of sets, how often performances started and stopped, why the last one stopped, and the counters of the places where the pose is written. `solversSkipped` counts foot placement left out for a dancer and `clothWrites` counts poses renewed right before cloth. A folder that cannot be used is named once with the reason.
