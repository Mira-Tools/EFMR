"""Sampled animations of EFF packages, and the performances that EFMR plays from them (docs/motion.md)."""

import math
import re
import shutil
import struct

from .common import check, fmt, number, switch
from .eff_mesh import Reader

MOST_BYTES = 512 << 20
MOST_VALUES = 32 << 20
MOST_TRACKS = 1024
DANCERS = 4
# Metres of leg that separate the builds of the game, as EFF's shared rules have them.
BUILDS = ("loli", 0), ("girl", .752), ("lady", .83), ("male", .9)
MUSIC = ".wav", ".mp3", ".m4a", ".aac", ".flac", ".wma"
# One MikuMikuDance unit in metres, and the height of the head that camera work is made for.
UNIT, HEAD = .08, 15.255 * .08
RATE = 30


def bound_bones(path):
    """The bones a file names itself, without reading the samples."""
    with path.open("rb") as file:
        head = file.read(12)
        if head[:8] != b"EFFANM2\0":
            return {}
        check(len(head) == 12, "truncated EFF data")
        size = struct.unpack_from("<I", head, 8)[0]
        check(size <= 4 << 20, "invalid EFF animation header")
        return Clip.bindings(Reader(file.read(size)))


class Clip:
    """One .effanim file: scalar tracks, bone tracks as [sample, 10], the bones they name, or a camera."""

    def __init__(self, path):
        import numpy as np
        check(path.stat().st_size <= MOST_BYTES, "EFF animation exceeds 512 MiB")
        data = path.read_bytes()
        self.scalars, self.bones, self.names, self.curve = [], [], {}, None
        if data[:8] == b"EFFANM2\0":
            check(len(data) >= 12, "truncated EFF data")
            size = struct.unpack_from("<I", data, 8)[0]
            check(size <= 4 << 20 and 12 + size < len(data), "invalid EFF animation header")
            self.names = self.bindings(Reader(data[12:12 + size]))
            data = memoryview(data)[12 + size:]
        reader = Reader(data)
        kind = reader.string()
        if kind == "EFF_ANIMATION_ACL/1":
            check(len(data) <= 64 << 20, "EFF animation exceeds 64 MiB")
            self.packed(reader)
        elif kind == "EFF_CAMERA_VMD_CURVES/1":
            self.curve = self.camera(reader)
        else:
            check(kind == "EFF_ANIMATION_SAMPLES/1", "unknown EFF animation encoding")
            left = MOST_VALUES
            for width, tracks in ((1, self.scalars), (10, self.bones)):
                for _ in range(reader.integer(limit=65535 if width == 1 else 16384)):
                    count = reader.integer(limit=min(left, reader.left() // 8) // width)
                    check(count >= 2, "short EFF animation track")
                    left -= count * width
                    values = np.frombuffer(reader.take(8 * count * width), "<f8")
                    check(np.isfinite(values).all() and np.abs(values).max() <= 3.4e38, "non-finite EFF animation sample")
                    tracks.append(values.astype("<f4") if width == 1 else values.astype("<f4").reshape(count, width))
        reader.finish()
        check(all(channel < len(self.bones) for channel in self.names), "EFF bone binding without a track")

    @staticmethod
    def bindings(reader):
        result, targets = {}, set()
        for _ in range(reader.integer(limit=16384)):
            channel, _, skeleton, path = reader.integer(), reader.integer(limit=16383), reader.string(), reader.string()
            check(channel not in result and skeleton and path and (skeleton, path) not in targets,
                  "invalid EFF bone binding")
            result[channel] = path
            targets.add((skeleton, path))
        reader.finish()
        return result

    def packed(self, reader):
        from .acl import scalars, transforms
        import numpy as np
        frames, values, bones = reader.integer(limit=MOST_VALUES), reader.integer(limit=65535), reader.integer(limit=16384)
        check(frames >= 2 and values + bones and frames * (values + 10 * bones) <= MOST_VALUES,
              "EFF animation extent out of range")
        limits = np.frombuffer(reader.take(16 * values), "<f8").reshape(-1, 2)
        check(np.isfinite(limits).all() and (limits[:, 0] <= limits[:, 1]).all(), "invalid EFF scalar range")
        for count, decode in ((values, scalars), (bones, transforms)):
            size = reader.integer(limit=64 << 20)
            block = bytes(reader.take(size))
            check(bool(size) == bool(count), "missing EFF animation data")
            if not count:
                continue
            result = decode(block, count, frames)
            if decode is scalars:
                self.scalars = [np.clip(result[:, i], *limits[i].astype("<f4")) for i in range(count)]
            else:
                self.bones = [result[:, i] for i in range(count)]

    @staticmethod
    def camera(reader):
        import numpy as np
        rate, scale, start, end = struct.unpack("<4d", reader.take(32))
        check(all(map(math.isfinite, (rate, scale, start, end))) and 0 < rate <= 1000 and 0 < scale <= 100
              and end >= start and max(abs(start), abs(end)) <= 1 << 24, "invalid EFF camera timing")
        kind = np.dtype([("frame", "<f4"), ("target", "<3f"), ("angles", "<3f"), ("distance", "<f4"), ("fov", "<f4"),
                         ("curves", "u1", 24), ("flags", "u1")])
        keys = np.frombuffer(reader.take(reader.integer(limit=min(1000000, reader.left() // kind.itemsize)) * kind.itemsize), kind)
        check(len(keys) and all(np.isfinite(keys[n]).all() for n in kind.names[:5])
              and np.abs(keys["frame"]).max() <= 1 << 24, "invalid EFF camera key")
        return rate, scale, start, keys


def split(text):
    return [x.strip() for x in text.split(",") if x.strip()]


class Section:
    """An [Animation…] section. Everything it does not name has the value EFF assumes."""

    def __init__(self, package, name):
        self.name, self.values = name, package.sections[name]
        self.label = self.values.get("label", name.removeprefix("Animation"))

    def indexed(self, prefix):
        """Settings such as bone.3.path, by their number."""
        result = {}
        for key, value in self.values.items():
            part = re.fullmatch(re.escape(prefix) + r"\.([0-9]{1,6})(?:\.(\w+))?", key)
            if part:
                result.setdefault(int(part[1]), {})[part[2]] = value
        return result

    def load(self, package):
        clip = package.clip(self.values["samples"])
        bones = dict(clip.names)
        for channel, fields in self.indexed("bone").items():
            check(channel not in bones and channel < len(clip.bones) and fields.get("path"), "invalid bone track")
            bones[channel] = fields["path"]
        faces = {channel: fields["control"] for channel, fields in self.indexed("face").items()}
        check(len(set(faces.values())) == len(faces), "two tracks for one facial control")
        check(all(channel < len(clip.scalars) for channel in faces), "face track outside the samples")
        return clip, bones, faces

    def films(self):
        return "camera.curve" in self.values or "camera.transform" in self.values

    def loops(self):
        return switch(self.values.get("loop", "true"))

    def length(self):
        return number(self.values["duration"], 1e-3, 86400) / number(self.values.get("speed", 1), .01, 100)


def performs(package, section):
    """Whether a section poses a character or moves the camera, as opposed to variables of its own package."""
    values = section.values
    if "samples" not in values or values.get("clock", "eff") == "game" or section.indexed("parent_bone"):
        return False
    return section.films() or bool(section.indexed("bone")) or bool(bound_bones(package.file(values["samples"])))


def plan(package):
    """The performances of a package: its timelines, and animations that play without one."""
    sections, broken = {}, {}
    for name in package.sections:
        if name.startswith("Animation"):
            section = Section(package, name)
            try:
                if performs(package, section):
                    sections[name] = section
            except (OSError, ValueError, KeyError, struct.error) as error:
                broken[name] = str(error)
    result, used = {}, set()
    package.unreadable = {}
    for name, timeline in package.items("Timeline"):
        try:
            item = performance(package, name, timeline, sections, broken, used)
        except (ValueError, KeyError) as error:
            package.unreadable[name] = str(error)
            continue
        if item:
            result[name] = item
    for name, section in sections.items():
        if name not in used and not section.films():
            result[name] = {"name": section.label, "dancers": [{"slot": None, "bodies": {"default": name}}], "camera": None,
                            "music": None, "loop": section.loops(), "issues": []}
    return result


def performance(package, name, timeline, sections, broken, used):
    """One timeline with everything it joins. None if it neither poses a character nor moves the camera."""
    issues, dancers, camera, music = [], [], None, None
    stage = package.sections.get(timeline.get("stage", ""), {})
    slots = {k[5:]: v for k, v in timeline.items() if k.startswith("slot.")}
    order = [s for s in split(stage.get("slots", "")) if s in slots]
    members = [(slot, slots[slot]) for slot in order + [s for s in slots if s not in order]]
    members += [(None, clip) for clip in split(timeline.get("clips", "")) if clip not in slots.values()]
    for slot, member in members:
        bodies, kind = bodies_of(package, member, issues)
        if kind == "Audio":
            music = music or next(iter(bodies.values()))
            continue
        known = {build: clip for build, clip in bodies.items() if clip in sections}
        for clip in bodies.values():
            if clip not in sections:
                issues.append(f"{clip}: {broken.get(clip, 'moves neither a body nor a camera')}")
        if not known:
            continue
        used.update(known.values())
        if any(sections[clip].films() for clip in known.values()):
            camera = camera or next(iter(known.values()))
            continue
        values = package.sections.get(slot, {}) if slot else {}
        if values.get("role") in ("prop", "attach") or "parent_slot" in values or values.get("default", "").startswith("author:"):
            issues.append(f"{slot} holds a prop, which has no character to replace")
            continue
        dancer = {"slot": slot, "bodies": known}
        for key in ("offset", "yaw"):
            if key in values:
                dancer[key] = values[key]
        dancers.append(dancer)
    if len(dancers) > DANCERS:
        issues.append(f"{len(dancers)} dancers, of which the squad has room for {DANCERS}")
        dancers = dancers[:DANCERS]
    if not dancers and not camera:
        return None
    return {"name": timeline.get("label", name.removeprefix("Timeline")), "dancers": dancers, "camera": camera,
            "music": music, "loop": switch(timeline.get("loop", "false")), "issues": issues}


def bodies_of(package, member, issues):
    """Resolve a clip or a group of variants to section names by build."""
    sections = package.sections
    if member in sections and member.startswith("Variant"):
        found = {}
        for key, value in sections[member].items():
            if key == "default" or key.startswith("profile."):
                found[key.removeprefix("profile.").lower()] = value
    else:
        found = {"default": member}
    result, kinds = {}, set()
    for build, name in found.items():
        for candidate in (name, "Animation" + name):
            if candidate in sections and candidate.startswith(("Animation", "Audio")):
                result[build] = candidate
                kinds.add("Audio" if candidate.startswith("Audio") else "Animation")
                break
        else:
            issues.append(f"{name} is not in the package")
    check(len(kinds) < 2, f"{member} mixes sounds and animations")
    return result, next(iter(kinds), None)


def quantize(q):
    """48 bits per rotation: the three smaller parts, and which one is left out."""
    import numpy as np
    q = q.astype("<f8")
    size = np.sqrt((q * q).sum(axis=1, keepdims=True))
    check(np.isfinite(size).all() and size.min() > .5, "invalid rotation in an EFF animation")
    q = q / size
    largest = np.abs(q).argmax(axis=1)
    rows = np.arange(len(q))
    q = q * np.where(q[rows, largest] < 0, -1, 1)[:, None]
    rest = q[np.arange(4) != largest[:, None]].reshape(-1, 3)
    packed = np.rint((rest / math.sqrt(.5) + 1) / 2 * 32767).clip(0, 32767).astype("<u2")
    packed[:, 0] |= (largest >> 1 << 15).astype("<u2")
    packed[:, 1] |= (largest & 1).astype("<u2") << 15
    return packed


def string(text):
    data = text.encode("utf-8")
    check(0 < len(data) <= 255, "bone or control name out of range")
    return bytes([len(data)]) + data


def sparse(values, tolerance=5e-4):
    """The places of a list between which straight lines stay close to what is left out."""
    keys, start = [0], 0
    low, high = -math.inf, math.inf
    for i in range(1, len(values)):
        slope = (values[i] - values[start]) / (i - start)
        if not low <= slope <= high:
            start = i - 1
            keys.append(start)
            low, high, slope = -math.inf, math.inf, values[i] - values[start]
        # Lines to later places must still pass this one closely.
        low, high = max(low, slope - tolerance / (i - start)), min(high, slope + tolerance / (i - start))
    if start != len(values) - 1 and len(values) > 1:
        keys.append(len(values) - 1)
    return keys


def resample(values, length):
    """A scalar track at whole frames of 30 per second."""
    import numpy as np
    frames = max(1, round(length * RATE))
    at = np.minimum(np.arange(frames + 1) / RATE / length, 1) * (len(values) - 1)
    return np.interp(at, np.arange(len(values)), values)


def body(package, section, start, issues):
    """One build's part of a file, and the leg length its poses were made for."""
    import numpy as np
    clip, bones, faces = section.load(package)
    length = section.length()
    tracks, seen, joints = [], {}, {}
    samples = max([len(clip.bones[c]) for c in bones], default=1)
    for channel, path in sorted(bones.items()):
        name = path.replace("\\", "/").rpartition("/")[2]
        key = re.sub("[ _]", "", name).lower()
        values = clip.bones[channel]
        check(len(values) == samples, "EFF bone tracks of different length")
        if key in seen:
            issues.append(f"{section.name}: {path} left out, its name repeats {seen[key]}")
            continue
        seen[key] = path
        place, turn, scale = values[:, :3], values[:, 3:7], values[:, 7:]
        if np.abs(scale - 1).max() > .01:
            issues.append(f"{section.name}: the size of {name} stays as it is, a performance only moves and turns bones")
        joints[key] = float(np.linalg.norm(place.astype("<f8").mean(axis=0)))
        packed = quantize(turn)
        moves = np.ptp(place, axis=0).max() > 1e-5
        turns = (packed != packed[0]).any()
        tracks.append(string(name) + bytes([int(turns) | int(moves) << 1]) + (packed if turns else packed[:1]).tobytes()
                      + (place if moves else place[:1]).astype("<f4").tobytes())
    check(len(tracks) <= MOST_TRACKS and len(faces) <= MOST_TRACKS, "too many EFF tracks")
    sides = [joints.get(f"bip001{s}calf", 0) + joints.get(f"bip001{s}foot", 0) for s in "lr"]
    leg = sum(sides) / 2 if all(f"bip001{s}{b}" in joints for s in "lr" for b in ("calf", "foot")) else 0
    shapes = []
    for channel, control in sorted(faces.items()):
        values = resample(clip.scalars[channel], length)
        keys = sparse(values.tolist())
        shapes.append(string(control) + struct.pack("<I", len(keys)) + b"".join(
            struct.pack("<If", key, values[key]) for key in keys))
    extra = sorted({value[None] for value in section.indexed("track").values() if None in value})
    if extra:
        issues.append(f"{section.name}: values of {', '.join(extra)} belong to the package's own models and are left out")
    if section.indexed("transform"):
        issues.append(f"{section.name}: tracks of the package's own objects are left out")
    head = struct.pack("<ffdIIII", start, leg, length, int(section.loops()), samples, len(tracks), len(shapes))
    return head + b"".join(tracks) + b"".join(shapes), leg


def write(path, bodies, keys=b""):
    with path.open("xb") as file:
        file.write(b"EFMOTION" + struct.pack("<III", 1, len(bodies), len(keys) // 61) + b"".join(bodies) + keys)


def builds(bodies, legs, issues):
    """Which section applies from which leg length on. `legs` measures one."""
    known = dict(BUILDS)
    strange = sorted(bodies.keys() - known.keys() - {"default"})
    if len(strange) < len(bodies) - ("default" in bodies) or not strange:
        for name in strange:
            issues.append(f"the build {name!r} has no measure and is left out")
        fallback = bodies.get("default")
        found = [(start, bodies.get(name, fallback)) for name, start in BUILDS]
        if fallback is None:
            # Without a default the nearest named build serves the others.
            named = [(i, clip) for i, (_, clip) in enumerate(found) if clip]
            found = [(start, clip or min(named, key=lambda n: abs(n[0] - i))[1]) for i, (start, clip) in enumerate(found)]
    else:
        # Names of the author's own: go by the legs they were made for.
        measured = sorted({clip: legs(clip) for clip in bodies.values()}.items(), key=lambda x: x[1])
        found = [(0, measured[0][0])] + [((a[1] + b[1]) / 2, b[0]) for a, b in zip(measured, measured[1:])]
    result = []
    for start, clip in found:
        if not result or (result[-1][1] != clip and start > result[-1][0]):
            result.append((start, clip))
    return result


def turn_angles(q):
    """The stored angles of a MikuMikuDance camera that looks as a Unity camera with this rotation."""
    import numpy as np
    x, y, z, w = (q[:, i].astype("<f8") for i in range(4))
    forward = np.stack((2 * (x * z + w * y), 2 * (y * z - w * x), 1 - 2 * (x * x + y * y)), axis=1)
    right_y, up_y = 2 * (x * y + w * z), 1 - 2 * (x * x + z * z)
    pitch = np.arcsin(np.clip(-forward[:, 1], -1, 1))
    yaw = np.arctan2(forward[:, 0], forward[:, 2])
    roll = np.arctan2(right_y, up_y)
    return np.stack((-pitch, math.pi - yaw, -roll), axis=1)


def camera(package, section, issues):
    """Camera keys as the runtime reads them, in the units of MikuMikuDance."""
    import numpy as np
    clip, _, _ = section.load(package)
    values = section.values
    mode, space = values.get("camera.height_scale_mode", "uniform"), values.get("camera.space", "stage")
    if space != "stage":
        issues.append(f"{section.name}: the camera stays on the stage instead of following {space}")
    if mode == "uniform" and "camera.height_ref" in values:
        issues.append(f"{section.name}: the camera's path across the stage keeps its size for every height")
    reference = number(values.get("camera.height_ref", 0), 0, 10) or HEAD
    speed = number(values.get("speed", 1), .01, 100)
    rows = []
    linear = bytes([20, 107, 20, 107] * 6)
    if clip.curve:
        rate, scale, start, keys = clip.curve
        across, up = scale / UNIT, scale / UNIT * HEAD / reference
        frames = (keys["frame"].astype("<f8") - start) / rate / speed * RATE
        if np.abs(frames - np.rint(frames)).max() > .01:
            issues.append(f"{section.name}: camera keys were moved to whole frames")
        # Curves belong to the key they lead to, cuts are marked on the key before.
        cut = np.append(False, keys["flags"][:-1] & 2)
        for i, key in enumerate(keys):
            target = key["target"] * np.array([across, up, across])
            rows.append((int(np.rint(frames[i])), key["distance"] * up, target, key["angles"], key["fov"],
                         key["curves"].tobytes(), (key["flags"] & 1) | (2 if cut[i] else 0)))
    else:
        places = clip.bones[int(values["camera.transform"])]
        views = clip.scalars[int(values["camera.fov"])]
        check(len(places) == len(views), "EFF camera tracks of different length")
        length = section.length()
        up = HEAD / reference
        # The target lies in the eye, so that a distance of zero leaves the path as it was sampled.
        target = places[:, :3].astype("<f8") / UNIT * np.array([-1, up, -1])
        angles = np.unwrap(turn_angles(places[:, 3:7]), axis=0)
        at = np.arange(len(places)) / (len(places) - 1) * length * RATE
        cuts = {int(x) for x in split(values.get("camera.cuts", ""))}
        frames = np.arange(max(1, round(length * RATE)) + 1)
        nearest = np.interp(frames, at, np.arange(len(at)))
        jumps = {int(np.argmax(nearest >= c - 1e-6)) for c in cuts if 0 < c < len(at)}

        def sampled(column):
            # Nothing is drawn across a cut: the frame before it keeps the last sample of its side.
            value = np.interp(frames, at, column)
            for c in cuts:
                side = (nearest > c - 1) & (nearest < c)
                value[side] = column[c - 1]
            return value

        columns = [sampled(c) for c in (*target.T, *angles.T, views.astype("<f8"))]
        for i, frame in enumerate(frames.tolist()):
            rows.append((frame, 0, [c[i] for c in columns[:3]], [c[i] for c in columns[3:6]], columns[6][i], linear,
                         2 if i in jumps else 0))
    packed, last = [], -1
    for frame, distance, target, angles, view, curves, flags in rows:
        if frame < 0:
            continue
        if frame <= last:
            packed.pop()
        last = max(frame, last)
        check(0 < view < 180, "invalid field of view in an EFF camera")
        packed.append(struct.pack("<If3f3ff24sB", last, distance, *target, *angles, view, curves, flags))
    check(packed, "empty EFF camera")
    return b"".join(packed)


def folder(name, taken):
    """A folder name that Windows accepts and that is not in use yet."""
    clean = re.sub(r'[\x00-\x1f<>:"/\\|?*]', " ", name).strip(" .")[:80].rstrip(" .") or "Motion"
    if clean.upper().startswith("DISABLED") or re.fullmatch(r"(?i)(con|prn|aux|nul|com\d|lpt\d)(\..*)?", clean):
        clean = "_" + clean
    result, n = clean, 2
    while result.casefold() in taken:
        result, n = f"{clean} {n}", n + 1
    taken.add(result.casefold())
    return result


def line(text):
    return re.sub(r"[\x00-\x1f]+", " ", text).strip()


def build(package, chosen, root):
    """Write one folder per performance and report what it holds."""
    known = plan(package)
    report, taken = {}, set()
    for key, item in chosen.items():
        fixed = "dancers", "camera", "music", "loop"
        check(key in known and all(item.get(k) == known[key][k] for k in fixed), f"performance differs: {key}")
        name = line(str(item.get("name") or key))
        issues = list(known[key]["issues"])
        home = root / folder(name, taken)
        home.mkdir(parents=True)
        lines = ["[set]", f"name={name}"]
        people = []
        for i, dancer in enumerate(item["dancers"]):
            made = {}

            def measured(clip):
                made.setdefault(clip, body(package, Section(package, clip), 0, []))
                return made[clip][1]

            picked = builds(dancer["bodies"], measured, issues)
            parts = [body(package, Section(package, clip), start, issues) for start, clip in picked]
            file = f"dance{i + 1 if i else ''}.efmotion"
            write(home / file, [data for data, _ in parts])
            lines.append(f"motion{i + 1 if i else ''}={file}")
            people.append({"slot": dancer["slot"], "file": file, "bodies": [
                {"from": start, "leg": round(leg, 4), "animation": clip} for (start, clip), (_, leg) in zip(picked, parts)]})
            if any(k in dancer for k in ("offset", "yaw")):
                issues.append(f"{dancer['slot']} starts at the place of its motion, without the slot's own offset")
        if item["camera"]:
            write(home / "camera.efmotion", [], camera(package, Section(package, item["camera"]), issues))
            lines.append("camera=camera.efmotion")
        if item["music"]:
            audio = package.sections[item["music"]]
            source = package.file(audio["resource"])
            kind = source.suffix.lower()
            if kind in MUSIC:
                shutil.copyfile(source, home / ("music" + kind))
                lines += ["music=music" + kind, "audio_offset=" + fmt(number(audio.get("offset", 0), -3600, 3600)),
                          "volume=" + fmt(number(audio.get("volume", 1), 0, 2))]
            else:
                issues.append(f"{item['music']}: {kind or 'a file without an extension'} is not a kind of music Windows decodes")
        if item["loop"]:
            lines.append("loop=on")
        (home / "set.ini").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
        report[key] = {"folder": home.name, "name": name, "dancers": people, "camera": item["camera"],
                       "music": item["music"], "issues": sorted(set(issues), key=issues.index)}
    return report


def leftovers(package):
    """What EFF's stage does beyond playing a performance."""
    kinds = {"StageRule": "rules that change a performance while it plays", "Contact": "hands held to another character",
             "ActorPrefab": "props with models of their own"}
    return ([f"{name} cannot be read: {error}" for name, error in package.unreadable.items()]
            + [f"{name}: {text} are not converted" for kind, text in kinds.items() for name, _ in package.items(kind)])

