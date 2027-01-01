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
    model.pmx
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
model=model.pmx
music=music.wav
audio_offset=0
```

`motion2` to `motion4` belong to further dancers. `audio_offset` is in seconds: the music's time is the motion's time plus this offset, so a negative value starts the music later. `volume` from 0 to 2 multiplies the volume of the settings for this music, and `loop=on` repeats the performance. Only files in the same folder are read. Folders whose name starts with `DISABLED` are left out. F10 reads the folders again.

### Who dances

The character in control is always the first dancer. `character2` to `character8` in `set.ini` name the others, by the name that the game's files use for the character.

```ini
[set]
motion=lead.vmd
motion2=partner.vmd
character2=chr_0003_example
character3=chr_0004_example
```

- Dancer 2 plays `motion2`, and so on. Numbers beyond the motions start over with the first motion and stand in a row beside the leader, so a solo can have a whole group.
- A named character who is in the squad dances in person. Anyone else is brought in as a stand-in: a copy of the game's model, for the time of the dance. Parts that nobody is named for go to the squad as before.
- At most four stand-ins come. The performance starts when their models are loaded, or after half a minute without those that are not.
- `cast=chr_0003_example,chr_0004_example` in `efmr-motion.ini` names dancers 2 and up for all performances that name none themselves. `stand_ins=off` leaves out everyone who is not in the squad.
- To find a name, start any performance with that character in the squad and look at `cast` in the reply of [`motion`](control.md#motion). The ending `_postmodel` can be left out.

Stand-ins exist on your screen only. They are no characters to the game: nothing is sent, they cannot be hit or block the way, and the account does not know about them. Mods for the character apply to them as well. They have no weapon and no facial expressions. When the dance ends they vanish at once. Changing the scene, F10 and a switch of Mod folders end a performance that has stand-ins, and every copy is destroyed.

The same character can stand beside itself. Mods with a [merged skeleton](skeleton.md#spatial-identity) tell the two apart by where their models stand, so EFMR keeps the models at least 1.75 m apart, even if they dance closer. If you move one with the keys below, keep it that far from its double, or a Mod may show the game's own model while they are close.

### The model a motion was made for

A motion file holds no skeleton. Without one EFMR takes the usual proportions, which fit most motions but can lean the chest by a few degrees. If the folder holds the `.pmx` model the motion was made for, its skeleton is used instead: rest positions, parents, inherited rotations and movements, layers and IK chains. A single `.pmx` in the folder is found without a `set.ini`. Among several, `model` names the one to use, and an empty `model=` uses none.

Only the bones are read, and of those only the body with everything it depends on. The mesh, textures and materials are never shown. The one model serves every dancer of the set. The older `.pmd` format is not read.

When a performance starts, the log says which skeleton it uses. A model that is damaged, or lacks a bone of the body, is named with the reason, and the usual skeleton takes its place:

```text
Motion set My dance: skeleton of model.pmx with 96 bones, 14 bone tracks without a counterpart
Motion set My dance: model.pmx left out: model without 左足首
```

### Performances converted from EFF

Dance packages for EFF do not hold `.vmd` motions but poses that were fitted to the builds of the game beforehand. The importer turns them into folders with `.efmotion` files, see [author-import.md](author-import.md#dances-of-eff-packages). Copy those folders into `Motions`. They play like every other set, with the same keys, camera, music, expressions and members of the squad. [Contacts](#hands-that-touch), [stand-ins](#who-dances), [places](#placing-the-dancers) and the [mouse](#pulling-with-the-mouse) work with them as well.

- A file holds the dance for one or more builds. The runtime measures the legs of the character from hip to ankle and takes the one that covers this length, by default below 0.752 m, from there on, and from 0.830 m.
- The poses go straight to the bones of the same name. No skeleton is solved and nothing is retargeted, so `model` and `.pmx` files have no effect. Limbs keep the length they have on the character, and steps grow with its legs.
- Bones that the file leaves out stay with the game. Skirts swing as described [below](#skirts) unless the file moves them itself.
- Expressions name the controls of the game's faces, so the table below is not used. A control that the character lacks is skipped and listed as `unmatched`.

When such a performance starts the log says which build it took, for how long a leg that was made, and how many bones it found:

```text
Motion converted body=2/3 leg=0.791 madeFor=0.790 bones=64 unused=0
```

An `.efmotion` file is checked completely before anything plays. A damaged one is named in `problem` of the [control channel](control.md#motion) with the reason.

### Hands that touch

A motion is made for other bodies, so two people who hold hands in the original can miss each other here. A contact leads one hand to a point while the rest of the body dances. Write one section per contact into `set.ini`. The part after `contact` is a name for the log.

```ini
[contact palms]
dancer=2
hand=right
to=1:Bip001_L_Hand
offset=0.03,0,0
from=12.5
until=20
fade_in=0.4
fade_out=0.4

[contact hip]
hand=left
to=Bip001_Pelvis
offset=0.02,-0.12,0.08
```

| Key | Meaning |
| --- | --- |
| `dancer` | Whose hand, counted from 1, the default |
| `hand` | `left` or `right` |
| `to` | A bone of the same dancer, such as `Bip001_Pelvis`, or of another one, such as `1:Bip001_L_Hand`. Any node below the model works, also the one that carries a prop or a weapon. `stage` is the point where the performance stands |
| `offset` | Metres in the axes of that bone, or to the right, up and forward on the stage |
| `turn` | Optional rotation of the hand in the same axes as `x,y,z,w`. Without it the hand keeps its bend against the forearm |
| `from`, `until` | Seconds of the motion. Without them the contact lasts all the time |
| `fade_in`, `fade_out` | Seconds to get there and back, 0.3 by default. They lie within `from` and `until` |
| `weight` | How far the hand goes, from 0 to 1. With 0.5 on both sides two hands meet in the middle |

- The elbow bends in the plane that the motion gives it. The arm is never stretched: out of reach it points at the goal. The log line `Motion` then shows the distance as `outOfReach`.
- All bodies are posed before the first hand moves, so hands can reach for each other. Contacts of the same hand that overlap share it by weight, which leads it smoothly from one to the next.
- A prop of a [`NativeProp`](skeleton.md#props-that-change-hands) section exists only in the picture. Reach for the hand that holds it, with the offset of the grip.
- A contact with a wrong setting is left out and named when the performance starts, as is one whose bone or dancer is missing. `Motion contacts=2 of 3` counts those that work.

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
face=on
volume=0.6
squad=off
stop_on_move=on
stop_in_fight=on
fade=0.4
camera_distance=1
camera_height=0
camera_fov=0
skirt=on
skirt_bones=auto
skirt_gravity=0.2
skirt_follow=1.12
skirt_smoothing=0.2
skirt_radius=0.95
```

- `play` starts the current performance and stops it when pressed again. `next` and `previous` start the neighbouring one. Key names are those of the [free camera](camera.md). A key already used by a script, the camera or the runtime is refused and named in the log.
- With `squad=on` a motion for one dancer is danced by the whole squad, each on their own spot. A performance with several motions always gives the second and later parts to the other members, in one formation around the main character.
- `camera_distance` multiplies the distance of the camera, `camera_height` raises its target in metres and `camera_fov` widens the view in degrees. Height and distance already follow the height of the character.

- `face=off` leaves the face to the game. Without expressions in the files the face is never touched, whatever this says.

## Placing the dancers

While a performance plays, the whole stage and each dancer can be put elsewhere and turned. The keys are unbound until you name them in `efmr-motion.ini`. The values can also be written by hand.

```ini
[motion]
place_next=f8
place_left=numpad4
place_right=numpad6
place_forward=numpad8
place_back=numpad5
place_up=numpad9
place_down=numpad3
place_turn_left=numpad7
place_turn_right=numpad1
place_reset=numpad0
place_ground=on
place=0.000,0.000,1.500,180.0
place2=-0.400,0.000,0.000,0.0
```

- `place_next` chooses what the other keys move: first the stage, then one dancer after another. The log names the choice. Held keys move by 1 m and turn by 90 degrees per second, and up or down by 0.3 m. `place_reset` takes the choice back to where it was.
- `place` belongs to the stage and `place1` to `place8` to the dancers by number, the character in control first. The numbers are metres to the right, up and forward, then degrees to the right, as the leading character faces when the performance starts. A dancer's own place is counted on the moved stage. The reach is 5 m, 2 m up or down.
- With `place_ground=on` a dancer who was moved stands on the ground at the new spot, or on whatever is there up to 1.5 m higher. The height of `place` is added to that. Where no ground is found, the old height stays.
- The camera of the performance follows the stage, not a single dancer.
- A second after the last change the places are written to `efmr-motion.ini`, which is created if needed. The rest of the file keeps its text. They hold for every performance until they are reset.
- Only the picture moves. The game still has your character where it stood, so it is back there when the dance ends, and a dancer of the squad is never further than 5 m from it. Stand-ins can go anywhere within the reach.

Tools use [`motion place`](control.md#motion).

### Pulling with the mouse

Bind `drag` in `efmr-motion.ini`, for example `drag=xbutton1`. While the game shows its cursor, press the key over a dancer and move the mouse. The part under the cursor comes along: a hand, a foot, the head, the chest or the hips. The dance goes on meanwhile. When you let go, the part swings back.

An elbow leads the hand and a knee the foot. The hips leave the feet where they stand. A part moves in the plane of the picture and only so far: 0.8 m for a hand, 0.6 m for a foot, about 0.3 m for the rest. Stand-ins can be pulled as well.

## Expressions

The lips, eyelids and brows follow the expressions of `face.vmd`, or of the motion itself when there is no such file. The eyes follow the `両目`, `左目` and `右目` bones.

MikuMikuDance names expressions of the model. The game poses a face with controls such as `eye_happy_m_L_ctrl`, and a character often lists controls it has no data for. Each expression therefore has a list of controls, and the first one with bones on this character is used.

| Expression | Controls, best first |
| --- | --- |
| まばたき, はぅ | `eye_thinkcloseeyes_a`, any `eye_*close*` |
| 笑い | `eye_happy_l`, `eye_happy_m`, `eye_relax_a` |
| ウィンク, ウィンク右 | `eye_happy_l`, `eye_happy_m`, `eye_thinkcloseeyes_a`, on one side |
| ウィンク２, ウィンク２右 | `eye_thinkcloseeyes_a`, `eye_happy_l`, `eye_happy_m`, on one side |
| なごみ, びっくり, 悲しい | `eye_relax_a` |
| じーっ, じと目 | `eye_attack_a` |
| あ, ワ | `mouth_a_normal`, `mouth_surprised_l_a`, `mouth_surprised_s_a`, `A` |
| い, う, え, お | `mouth_i_normal` and so on, `I`, `U`, `E`, `O`, else `mouth_a_normal` opened by 0.35, 0.3, 0.5 or 0.7 |
| にやり, にっこり, にやり２ | `mouth_happy_s`, `mouth_happy_m`, `mouth_happy_l` |
| 真面目, 怒り | `brow_angry*`, `brow_attack_a` |
| 困る | `brow_sad*`, `brow_relax_a` |
| にこり | `brow_relax_a` |
| 上, 下, 前 | `brow_offset_u`, `brow_offset_d` |

Vowels share one mouth and closing shapes one pair of eyelids: together they never exceed the full weight. Expressions with their own blinking pause the game's. A control takes its bones over from the game's expression by its weight, so the game's own face shows wherever the motion says nothing.

The table is in `src/motion/expression.cpp`. When a performance starts, the log names what it found, once per dancer:

```text
Motion face controls=74/132 matched=あ,い,まばたき unmatched=照れ available=mouth_a_normal_ctrl,...
```

`controls` counts those with bones among all the character lists. `available` appears only next to unmatched names and helps to extend the table. Expressions shown by materials or blend shapes, such as blushing, are not supported.

## While it plays

- The clock follows the music when there is any, and real time otherwise. The game's own music is muted meanwhile. Pausing the game holds the dance.
- The free camera takes precedence over the performance's camera. Turning it off returns to the performance.
- The dance ends when the character moves, a fight starts, a story scene or loading begins, or another character is selected. The pose fades back into the game's animation.
- Foot placement on slopes, hand targets and looking at things are switched off for the dancer, because they would bend the pose.
- A motion made for a model with other proportions keeps its directions. Hands that touch each other or the face in the original can miss by a few centimetres. [Contacts](#hands-that-touch) bring them together.
- Every frame goes in this order: the body, the [bone rules](live-objects.md) of Mods (in Chinese), contacts, what the [mouse pulls](#pulling-with-the-mouse), skirts, then the game's cloth.

## Skirts

The game's cloth goes on during a dance and moves the skirts, sleeves and hair it always moves. Some skirts have bones but no cloth. A motion says nothing about them either, so they would stay stiff while a leg goes through them. With `skirt=on` EFMR swings these bones itself for as long as a performance plays.

- A strand of bones counts as part of a skirt when it hangs from the hips, reaches below them and is one of at least four around the body. Tails, hair, wings, weapons and props are left out by name. A strand with one bone that the game's cloth moves stays with the cloth.
- `skirt_bones` replaces this rule with parts of bone names, separated by commas, such as `skirt_bones=ribbon,coat`. Blanks, underscores and case do not matter. Strands of cloth are still left alone.
- `skirt_follow` is how far a strand swings out when the thigh below it rises, in degrees per degree. `skirt_gravity` from 0 to 1 is how far the strands of a leaning body turn to the vertical. Upside down they keep their shape. `skirt_smoothing` is the part of the last pose that is left after 1/60 second.
- `skirt_radius` scales the thickness of the legs that the strands keep out of. Raise it when skin still shows, lower it when the skirt looks inflated. What the clothes already overlap when the character stands straight is allowed.
- Cloth that the game moves itself can be calmed or stiffened with [`efmr-cloth.ini`](cloth.md) (in Chinese), also during performances only.
- `skirt` and `skirt_bones` count from the next performance on. The other values take effect with F10.

Only bones of the game's own skeleton can move. A Mod that brings a skeleton of its own keeps its strands as they are.

## Scripts

A native package can follow the performance, for props, shapes or materials that belong to it. Declare `motion-clock`.

```ini
[NativeMotionClockFan]
set=My dance
active=$dancing
time=$dance
phase=$progress
```

`active` is 1 while a performance plays or is paused, `time` its seconds and `phase` its progress from 0 to 1. All three are 0 otherwise. `set` limits the clock to one folder. Each output needs a nonpersistent variable of its own. The values are those of the last pose, before `[Present]` runs. See [props that change hands](skeleton.md#props-that-change-hands).

## Diagnostics

With stand-ins the `Motion` line also has `standIns`, the copies there are now, and since the start `loaded`, `copied`, `destroyed` and `released`. After a performance `standIns` is 0 and `loaded` equals `released`. `Motion … left out: …` tells why somebody did not come, and `stand-ins unavailable: missing` what this version of the game lacks.

`Motion places saved` or `places not saved` is written for each save, and `ground unavailable: missing` names what this version of the game lacks for `place_ground`.

The interval log has one `Motion` line when something changed: the state, the number of sets, how often performances started and stopped, why the last one stopped, and the counters of the places where the pose is written. `solversSkipped` counts foot placement left out for a dancer and `clothWrites` counts poses renewed right before cloth and `faceWrites` faces written after the game's own. `contactWrites` and `outOfReach` appear once a hand was led to something. A folder that cannot be used is named once with the reason.

`Motion skirt strands=` is written for each dancer that has any: how many strands EFMR swings, how many the game's cloth keeps (`cloth`) and the name of the first bone. `Motion skirt unavailable: missing` names what this version of the game lacks. The dance then goes on without it.
