"""Dances of EFF packages as EFMR performances, on generated samples only."""

import base64
import json
import math
import random
import re
import struct
import unittest
import zlib
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path

import numpy as np

from test_author_import import EFF, AuthorFixture, author, eff_mesh, encoded, main
from tools.migration.author import acl, eff_motion
from tools.migration.author.eff import EffPackage

# Six bones and four values over 45 samples, packed by the original library (ACL 2.1, default settings).
# The formulas are in bones_of and values_of.
BONES = zlib.decompress(base64.b85decode(
    "c-mc*e@t6d6vw~sz5b$<wMCYJsZz}lbS&w7ZivD5$>MBubGTpz(La!wx=dWkMBRkJgTY(`BQa*-F#|P0;}SASwiv-=0x?75tCDDDw#?aOYBa"
    "&50~9tDJm>Xx>TY`Ox%ZxXZ_nqPb6=YSm~edG<RA5qx&aSOu@T(T4@G2vesChAStKC}GHsQbM!JEdiR2xzzE0SFBmFSRYa|79@C(wVB;6$Qn"
    "M-b^(?x)8O<vi3D9k!(nhz$;?cqVgI3wm^arOVk|7~x5aQ4j2Yub*P@UPdmMR>exW|i!^H9m2r!_p@oxh(DqO_MF0H2VlARGnGly;<SC&sf@"
    "%3*;5&-uMrDcCZTkN$NhpB%BWDotaxQ*0wQ@<?oZ3nTvz?%Z)p16HuxVc@-ER`Z*T+fp!&hTrt62c^OnlOFrZdTvOEwUb@a*Za=5vO-<eb??"
    "Irq^cz*Jqnn+xZ0+SP?<1_!aL@z$mtoUPPLeZWcF1nB^`!xv4=STNDz7dB4kD2jdA%~l?p@HFtq9aXF5h`J78?rz-UQb{Id3U`ACVx=`%n;V"
    "kHwzrB##gAdO?)?m9(@v>1ft5{^Fu(Ui4*Q#~I3b3En}3UWcQn_>`)qjtW=@R|Tr((2|z+YN%XXp<^~(z*eRi_A4k`b$1J-73WpM`1mdXE3H"
    "_t4OpAT_FDKGBZe_Jr3qL+mnRwqa3mp@q;TxS->MpR>jL(e1@)dTe+q9E?D^g~(@fV1SbIKi@y{bCioL*wmpkZKS4zNch;!eP!lRlz3u*tAz"
    "X-Naz)Jf$*YdZzybJkV@YD>?naPIF1gxiqkNR4W-;b6A_SCEz#;`*ZuzRfJ@7D0PE`JCmKC=>w9Z&_V5@#r>AGQ&!aUpPxH%}!5Y+%_c%KK3"
    "gM1_upMi6YCCSVt=i=|2FZUTgJX;x9yc$0v2E>R5Gw_^9dPpBmGMn!>B>#0X;570`*%F0?RSfoFQ%H(84w)||FGZcEyX~{4~1KAo-t@Y?g4L"
    "ptXNpP&m`nJh>Df`~=AZIfu8qRDq)?1He-?LA{5zy<6<A=vY{0ptbJ|#U4<!en<)v1&Sf;Ys5>hvyMjs^o1_C*o)oFE%E9?jFGS|62Vs4bgl"
    "D<8LQp>Dd&Wtz*8Y_wfg1^kE_ys+Lz`3+|CdzuaI-mW0324%w-@&yIRJa-PIYZ-SuA;n_PyMh9whh0#fY)m2l9(@v0ccB1@vI|o3-g@Mm)95"
    ")(`vgd-<<`QxpTPcDVoNM`*)2fUma(DTze$(R`2tk2M+8W2EgK?#eBK}(F7wg{VXK}2ad@nE`(67ak|PA=xl@2B3=MBzau!V&Y(>V9Uw}xb*"
    "x+nFIf}|=xyTrHB?QP%?3>bdJdWER=)6VU++8O?4sfcZft?rOy`=S-$?1>)iNtUIVE+S?Yh4@"))
VALUES = zlib.decompress(base64.b85decode(
    "c-m!;F-yZx6otRM21%ok6a+gsba1F*Hw95?ULhbZwm1noC{F%^F47Dg9dr{^5QMrEadwKEAcB*#P#uNfA}Uo+yL#cf@7?<joOfae);cG*g>I"
    "qi1FonrsH`^VGh$p6MM;#0Z+>xjP_k@(FCMSAqE@PLdiNQ|k}t>|Rkir2t3|zc2=4k?-bCB*RF|l7@d^3Kp9JSBx`ve?)7+ED;Wv>%q?u5d7"
    ">ORR@M2}V6?*b*n*@KKlw8>^!0Vx;Ro6`j`i>=+*$sGWNIpL|k}$gJq?pJyVXvVSh1j#09i!{AJ&;E@HHev)$C=R=oAwlzLS>z3`xdWe&M}v"
    "^3-^z+{Hs54Ha~d"))


def bones_of(f):
    """Default, constant, turning and moving, at rest from sample 15 on, growing, exact."""
    def about(axis, angle):
        q = [0, 0, 0, math.cos(angle / 2)]
        q[axis] = math.sin(angle / 2)
        return q
    return [[0, 0, 0, 0, 0, 0, 1, 1, 1, 1],
            [.1, .2, -.3, *about(1, .5), 1, 1, 1],
            [.5 * math.cos(f * .1), 1, f * .01, *about(2, .8 * math.sin(f * .2)), 1, 1, 1],
            [0, .4, 0, *about(1, .8 * math.sin(min(f, 15) * .2)), 1, 1, 1],
            [0, .4, 0, 0, 0, 0, 1, 1, 1 + f * .02, 1],
            [f * .1, -f, .25, 0, 0, 0, 1, 1, 1, 1]]


def values_of(f):
    return [0, 2.5, .5 + .5 * math.sin(f * .3), f * .125]


def text(value):
    data = value.encode()
    return struct.pack("<Q", len(data)) + data


def samples(scalars=(), bones=()):
    out = text("EFF_ANIMATION_SAMPLES/1")
    for width, tracks in ((1, scalars), (10, bones)):
        out += struct.pack("<Q", len(tracks))
        for track in tracks:
            values = np.asarray(track, "<f8").reshape(-1, width)
            out += struct.pack("<Q", len(values)) + values.tobytes()
    return out


def packed(frames=45):
    return (text("EFF_ANIMATION_ACL/1") + struct.pack("<3Q", frames, 4, 6) + struct.pack("<8d", 0, 0, 2.5, 2.5, 0, 1, 0, 5.5)
            + struct.pack("<Q", len(VALUES)) + VALUES + struct.pack("<Q", len(BONES)) + BONES)


def named(data, bones, skeleton="Rig"):
    table = struct.pack("<Q", len(bones)) + b"".join(
        struct.pack("<2Q", channel, channel) + text(skeleton) + text(path) for channel, path in bones.items())
    return b"EFFANM2\0" + struct.pack("<I", len(table)) + table + data


def curve(keys, rate=30., scale=.08, start=0., end=90.):
    return (text("EFF_CAMERA_VMD_CURVES/1") + struct.pack("<4dQ", rate, scale, start, end, len(keys))
            + b"".join(struct.pack("<9f24sB", *k[:9], bytes(k[9]), k[10]) for k in keys))


def pose(place=(0, 0, 0), turn=(0, 0, 0, 1), scale=(1, 1, 1)):
    return [*place, *turn, *scale]


def about_y(angle):
    return 0, math.sin(angle / 2), 0, math.cos(angle / 2)


def read(data):
    """What the runtime reads, without its checks."""
    at = 0

    def take(form):
        nonlocal at
        values = struct.unpack_from("<" + form, data, at)
        at += struct.calcsize("<" + form)
        return values

    def name():
        nonlocal at
        size, = take("B")
        at += size
        return data[at - size:at].decode()

    def turn(raw):
        largest = (raw[0] >> 15) * 2 + (raw[1] >> 15)
        rest = iter([((x & 32767) / 32767 * 2 - 1) * math.sqrt(.5) for x in raw])
        q = [0 if i == largest else next(rest) for i in range(4)]
        q[largest] = math.sqrt(max(0, 1 - sum(x * x for x in q)))
        return q

    assert take("8s") == (b"EFMOTION",) and take("I") == (1,)
    count, keys = take("2I")
    bodies = []
    for _ in range(count):
        start, leg, length, loops, n, bones, faces = take("ffdIIII")
        body = {"from": start, "leg": leg, "length": length, "loops": loops, "samples": n, "bones": {}, "faces": {}}
        for _ in range(bones):
            bone, = (name(),)
            kinds, = take("B")
            turns = [turn(take("3H")) for _ in range(n if kinds & 1 else 1)]
            body["bones"][bone] = turns, [take("3f") for _ in range(n if kinds & 2 else 1)]
        for _ in range(faces):
            face = name()
            body["faces"][face] = [take("If") for _ in range(take("I")[0])]
        bodies.append(body)
    camera = [take("I8f24sB") for _ in range(keys)]
    assert at == len(data)
    return bodies, camera


DANCE = """[Mod]
format=3
id=Dances
type=logic
controls=ini
script_version=3
[SkeletonRig]
type=skeleton
path=rig.effres
[ResourceSamples_Loli]
type=animation-samples
path=animations/loli.effanim
[AnimationLead_Loli]
label=Lead (Loli)
duration=3
speed_variable=$speed
speed=1
loop=0
clock=clip
samples=ResourceSamples_Loli
[AnimationLead_Girl]
label=Lead (Girl)
duration=3
speed=1
loop=0
samples=animations/girl.effanim
face.0.skeleton=Rig
face.0.control=mouth_a_normal_ctrl
face.1.skeleton=Rig
face.1.control=eye_thinkcloseeyes_a_L_ctrl
[AnimationView]
duration=3
speed=1
loop=0
camera.curve=1
camera.height_ref=1.2204
camera.height_scale_mode=y_only
samples=animations/view.effanim
[AnimationFan]
duration=3
speed=1
loop=0
parent_bone.0=0:Bip001_R_Hand
samples=animations/fan.effanim
[ResourceSong]
type=audio
path=audio/song.wav
[AudioSong]
resource=ResourceSong
offset=-0.5
volume=0.9
[ActorSlotFan]
role=prop
parent_slot=ActorSlotLead
[StageSolo]
slots=ActorSlotLead,ActorSlotFan
[VariantLead]
default=Lead_Girl
profile.loli=Lead_Loli
[TimelineSong]
label=Song: one/two
stage=StageSolo
slot.ActorSlotLead=VariantLead
slot.ActorSlotFan=Fan
clips=View, AudioSong
master=AudioSong
loop=0
[StageRuleFan]
slot=ActorSlotFan
"""
RIG = {0: "Root/Bip001/Bip001_Pelvis", 1: "Root/Bip001/Bip001_Pelvis/Bip001_L_Thigh/Bip001_L_Calf",
       2: "Root/Bip001/Bip001_Pelvis/Bip001_L_Thigh/Bip001_L_Calf/Bip001_L_Foot",
       3: "Root/Bip001/Bip001_Pelvis/Bip001_R_Thigh/Bip001_R_Calf",
       4: "Root/Bip001/Bip001_Pelvis/Bip001_R_Thigh/Bip001_R_Calf/Bip001_R_Foot"}


def legs(upper, lower, frames=4):
    """A pelvis that walks and turns, and both legs."""
    walk = [pose((i * .1, 0, 0), about_y(i * .3)) for i in range(frames)]
    return [walk, *[[pose((0, -length, 0))] * frames for length in (upper, lower, upper, lower)]]


class EffDances(AuthorFixture):
    def source(self, ini=DANCE):
        self.ini.write_text(ini, encoding="utf-8")
        (self.input / "animations").mkdir()
        (self.input / "audio").mkdir()
        (self.input / "audio" / "song.wav").write_bytes(b"RIFF")
        files = self.files = self.input / "animations"
        (files / "loli.effanim").write_bytes(named(samples(bones=legs(.35, .35)), RIG))
        mouth, lids = [0, 0, 1, 1, 1, 0, 0], [0, 1, 2, 3, 4, 5, 6]
        (files / "girl.effanim").write_bytes(named(samples([mouth, lids], legs(.4, .39, 7)), RIG))
        key = [0, 1, 10, 2, .1, .2, 0, -45, 30, [20, 107, 20, 107] * 6, 2]
        (files / "view.effanim").write_bytes(curve([key, [1, *key[1:10], 0], [90, 1, 10, 2, .1, .2, 0, -20, 35, [5] * 24, 1]]))
        (files / "fan.effanim").write_bytes(named(samples(bones=[[pose()] * 2]), {0: "Fan"}))
        return author.run(self.ini)

    def test_library_clips(self):
        bones, values = acl.transforms(BONES, 6, 45), acl.scalars(VALUES, 4, 45)
        for f in range(45):
            for got, want in zip(bones[f], bones_of(f)):
                sign = math.copysign(1, np.dot(got[3:7], want[3:7]))
                np.testing.assert_allclose([*got[:3], *(got[3:7] * sign), *got[7:]], want, atol=6e-4)
            np.testing.assert_allclose(values[f], values_of(f), atol=1e-3)

    def test_damaged_library_clips(self):
        """Whatever the numbers in a clip say, reading ends in a refusal and not outside of it."""
        rng = random.Random(7)
        for data, tracks, decode in ((BONES, 6, acl.transforms), (VALUES, 4, acl.scalars)):
            with self.assertRaisesRegex(ValueError, "damaged"):
                decode(data[:-20] + b"x" + data[-19:], tracks, 45)
            for size in (0, 31, 60, len(data) - 1):
                with self.assertRaises(ValueError):
                    decode(data[:size], tracks, 45)
            for frames, count in ((44, tracks), (45, tracks + 1), (1 << 31, tracks)):
                with self.assertRaises(ValueError):
                    decode(data, count, frames)
            refused = 0
            for n in range(400):
                copy = bytearray(data)
                if n < 200:
                    # Every word of the headers in turn, with sizes and offsets far outside.
                    struct.pack_into("<I", copy, 32 + n % 21 * 4, rng.choice([1 << 31, 0xffffffff, 1 << 20, rng.randrange(5000)]))
                else:
                    copy[rng.randrange(32, len(data))] ^= 1 << rng.randrange(8)
                struct.pack_into("<I", copy, 4, acl.digest(copy[8:]))
                try:
                    decode(bytes(copy), tracks, 45)
                except (ValueError, struct.error):
                    refused += 1
            self.assertGreater(refused, 100)

    def test_dance(self):
        plan = self.source()
        self.assertEqual(plan["bindings"], {})
        item = plan["motions"]["TimelineSong"]
        self.assertEqual(item["dancers"], [{"slot": "ActorSlotLead", "bodies": {
            "default": "AnimationLead_Girl", "loli": "AnimationLead_Loli"}}])
        self.assertEqual((item["camera"], item["music"], item["loop"]), ("AnimationView", "AudioSong", False))
        self.assertEqual(list(plan["motions"]), ["TimelineSong"])
        out = self.convert(self.ini, plan)
        self.assertEqual(sorted(p.name for p in self.dst.iterdir()), ["Motions", "import-report.json"])
        self.assertIn("StageRuleFan: rules that change a performance while it plays are not converted", out["issues"])
        home = self.dst / "Motions" / "Song  one two"
        self.assertEqual((home / "set.ini").read_text(encoding="utf-8").splitlines(),
                         ["[set]", "name=Song: one/two", "motion=dance.efmotion", "camera=camera.efmotion", "music=music.wav",
                          "audio_offset=-0.5", "volume=0.9"])
        report = out["motions"]["TimelineSong"]
        self.assertTrue(any("AnimationFan" in x for x in report["issues"]), report)
        self.assertEqual([(b["from"], b["leg"]) for b in report["dancers"][0]["bodies"]], [(0, .7), (.752, .79)])

        bodies, keys = read((home / "dance.efmotion").read_bytes())
        self.assertEqual(keys, [])
        loli, girl = bodies
        self.assertEqual((loli["from"], loli["samples"], loli["length"], loli["loops"]), (0, 4, 3, 0))
        turns, places = girl["bones"]["Bip001_Pelvis"]
        self.assertEqual((len(turns), len(places)), (7, 7))
        for i, (turn, place) in enumerate(zip(turns, places)):
            np.testing.assert_allclose(turn, about_y(i * .3), atol=5e-5)
            np.testing.assert_allclose(place, (i * .1, 0, 0), atol=1e-6)
        turns, places = girl["bones"]["Bip001_L_Calf"]
        self.assertEqual((len(turns), len(places)), (1, 1))
        np.testing.assert_allclose(places[0], (0, -.4, 0), atol=1e-6)
        # Seven samples in three seconds. Only the corners of the mouth's path are kept.
        self.assertEqual(girl["faces"]["mouth_a_normal_ctrl"], [(0, 0), (15, 0), (30, 1), (60, 1), (75, 0), (90, 0)])
        self.assertEqual(girl["faces"]["eye_thinkcloseeyes_a_L_ctrl"], [(0, 0), (90, 6)])

        _, keys = read((home / "camera.efmotion").read_bytes())
        self.assertEqual([k[0] for k in keys], [0, 1, 90])
        np.testing.assert_allclose(keys[0][1:9], [-45, 1, 10, 2, .1, .2, 0, 30], rtol=1e-4)
        # The cut is marked where the view arrives.
        self.assertEqual([k[10] for k in keys], [0, 2, 1])
        self.assertEqual(keys[2][9], bytes([5] * 24))

    def test_same_bytes_as_the_runtime_reads(self):
        """tests/motion_baked.cpp reads these files. Both sides have to change together."""
        self.source()
        walk = [pose((0, .1, 0), about_y(0)), pose((.2, .1, 0), about_y(1))]
        (self.files / "loli.effanim").write_bytes(named(samples([[0, 1]], [walk, [pose((0, -.3, 0))] * 2]),
                                                       {0: "Bip001_Pelvis", 1: "Bip001_L_Calf"}))
        ini = DANCE.replace("profile.loli=Lead_Loli\n", "").replace("default=Lead_Girl", "default=Lead_Loli").replace(
            "[AnimationLead_Girl]", "face.0.skeleton=Rig\nface.0.control=eye_thinkcloseeyes_a_L_ctrl\n[AnimationLead_Girl]")
        self.ini.write_text(ini, encoding="utf-8")
        self.convert(self.ini, author.run(self.ini))
        source = (Path(__file__).parent / "motion_baked.cpp").read_text(encoding="utf-8")
        for name, file in (("dance", "dance"), ("view", "camera")):
            known = "".join(re.findall(r'"([0-9a-f]+)"', source.partition(f"std::string_view {name}=")[2].partition(";")[0]))
            self.assertEqual((self.dst / "Motions" / "Song  one two" / (file + ".efmotion")).read_bytes().hex(), known)

    def test_packed_samples(self):
        """Values and bones of the library's form reach both kinds of use."""
        self.source()
        (self.files / "girl.effanim").write_bytes(named(packed(), {1: "a/Bip001_Pelvis", 2: "a/Hair 01"}))
        ini = DANCE.replace("face.1.control=", "face.2.control=").replace("face.1.skeleton=", "face.2.skeleton=")
        self.ini.write_text(ini.replace("duration=3\nspeed=1\nloop=0\nsamples=animations/girl", "duration=1.4666666666666666\nspeed=1\nloop=0\nsamples=animations/girl"),
                            encoding="utf-8")
        self.convert(self.ini, author.run(self.ini))
        body = read((self.dst / "Motions" / "Song  one two" / "dance.efmotion").read_bytes())[0][1]
        self.assertEqual((body["samples"], body["leg"], list(body["bones"])), (45, 0, ["Bip001_Pelvis", "Hair 01"]))
        turns, places = body["bones"]["Hair 01"]
        np.testing.assert_allclose(places[20], bones_of(20)[2][:3], atol=6e-4)
        np.testing.assert_allclose(np.abs(np.dot(turns[20], bones_of(20)[2][3:7])), 1, atol=1e-6)
        lids = dict(body["faces"]["eye_thinkcloseeyes_a_L_ctrl"])
        self.assertAlmostEqual(lids[0], .5, delta=1e-3)
        self.assertLess(len(lids), 45)

    def test_sampled_camera(self):
        self.source()
        places = [pose((1, 2, 3), about_y(.5)), pose((1, 2, 4), about_y(.6)), pose((5, 1, 0), about_y(3)), pose((5, 1, 0), about_y(3.3))]
        (self.files / "view.effanim").write_bytes(samples([[30, 31, 50.5, 50.5]], [places]))
        self.ini.write_text(DANCE.replace("camera.curve=1\ncamera.height_ref=1.2204\n", "camera.transform=0\ncamera.fov=0\ncamera.cuts=2\n")
                            .replace("[AnimationView]\nduration=3", "[AnimationView]\nduration=0.1"), encoding="utf-8")
        self.convert(self.ini, author.run(self.ini))
        _, keys = read((self.dst / "Motions" / "Song  one two" / "camera.efmotion").read_bytes())
        self.assertEqual([(k[0], k[10]) for k in keys], [(0, 0), (1, 0), (2, 2), (3, 0)])
        for key, place in zip(keys, places):
            # docs/motion.md: the eye lies at the target here, and half a turn leads to the game's axes.
            np.testing.assert_allclose([key[2] * -.08, key[3] * .08, key[4] * -.08], place[:3], atol=1e-5)
            yaw = math.pi - key[6]
            np.testing.assert_allclose(np.abs(np.dot(about_y(yaw), place[3:7])), 1, atol=1e-6)
            self.assertEqual(key[1], 0)
        self.assertAlmostEqual(keys[2][8], 50.5)

    def test_builds(self):
        issues = []
        measured = {"s": .7, "g": .8, "l": .86, "a": .6}.get
        build = lambda bodies: eff_motion.builds(bodies, measured, issues)
        self.assertEqual(build({"default": "g"}), [(0, "g")])
        self.assertEqual(build({"default": "g", "loli": "s", "lady": "l", "male": "l"}), [(0, "s"), (.752, "g"), (.83, "l")])
        self.assertEqual(build({"loli": "s", "lady": "l"}), [(0, "s"), (.83, "l")])
        self.assertFalse(issues)
        self.assertEqual(build({"default": "g", "lady": "l", "panda": "a"}), [(0, "g"), (.83, "l"), (.9, "g")])
        self.assertIn("'panda'", issues[0])
        # Without a known name the legs decide.
        self.assertEqual([(round(a, 3), b) for a, b in build({"tall": "l", "tiny": "a", "mid": "s"})], [(0, "a"), (.65, "s"), (.78, "l")])

    def test_sparse_keys(self):
        rng = random.Random(3)
        for _ in range(40):
            values, x = [], 0
            for _ in range(rng.randrange(2, 300)):
                x += rng.choice([0, 0, .1, -.1, rng.uniform(-.01, .01)])
                values.append(x)
            keys = eff_motion.sparse(values)
            drawn = np.interp(range(len(values)), keys, [values[k] for k in keys])
            self.assertLess(np.abs(drawn - values).max(), 1e-3)
        self.assertEqual(eff_motion.sparse([1.] * 50), [0, 49])

    def test_refused_samples(self):
        """Counts and sizes come from the file. None may reserve memory or reach beyond the end."""
        self.source()
        path = self.files / "girl.effanim"
        good = named(samples([[0, 1]], legs(.4, .39, 2)), RIG)
        for end in range(0, len(good) - 1, 7):
            path.write_bytes(good[:end])
            with self.assertRaises((ValueError, struct.error)):
                eff_motion.Clip(path)
        huge = (1 << 40, 1 << 63, 0xffffffffffffffff, 1)
        mark = text("EFF_ANIMATION_SAMPLES/1")
        for n in huge:
            word = struct.pack("<Q", n)
            for data in (mark + word, mark + struct.pack("<Q", 1) + word + b"\0" * 64, mark + struct.pack("<2Q", 0, 1) + word + b"\0" * 80,
                         text("EFF_ANIMATION_ACL/1") + word * 3 + b"\0" * 64, b"EFFANM2\0" + struct.pack("<I", n & 0xffffffff) + b"\0" * 32,
                         text("EFF_CAMERA_VMD_CURVES/1") + struct.pack("<4d", 30, .08, 0, 1) + word + b"\0" * 30,
                         struct.pack("<Q", n) + b"EFF"):
                path.write_bytes(data)
                with self.assertRaises((ValueError, struct.error)):
                    eff_motion.Clip(path)
        broken = [named(samples(bones=[[pose()] * 2]), {1: "a"}), samples([[0, math.nan]]), samples(bones=[[pose()]]),
                  named(samples(bones=[[pose()] * 2]), {0: ""}), good + b"x", b"EFFANM2\0" * 2 + good]
        for data in broken:
            path.write_bytes(data)
            with self.assertRaises((ValueError, struct.error)):
                eff_motion.Clip(path)
        for bones in ([[pose(turn=(0, 0, 0, 0))] * 2], [[pose()] * 2, [pose()] * 3]):
            path.write_bytes(named(samples(bones=bones), {i: f"b{i}" for i in range(len(bones))}))
            package = EffPackage(self.ini)
            with self.assertRaises(ValueError):
                eff_motion.body(package, eff_motion.Section(package, "AnimationLead_Girl"), 0, [])
        # A dance that cannot be read publishes nothing.
        path.write_bytes(good)
        plan = author.run(self.ini)
        path.write_bytes(good[:-9])
        with self.assertRaises(ValueError):
            self.convert(self.ini, plan)
        self.assertFalse(self.dst.exists())

    def test_edited_plan_and_folders(self):
        plan = self.source()
        plan["motions"]["TimelineSong"]["name"] = "  ../CON\nx "
        self.convert(self.ini, plan)
        self.assertEqual([p.name for p in (self.dst / "Motions").iterdir()], ["CON x"])
        plan["motions"]["TimelineSong"]["camera"] = "AnimationFan"
        with self.assertRaisesRegex(ValueError, "performance differs"):
            self.convert(self.ini, plan, self.path / "Other")
        taken = set()
        names = [eff_motion.folder(x, taken) for x in ("a", "A", "a?", "DISABLED x", "nul", "...", "\u821e")]
        self.assertEqual(names, ["a", "A 2", "a 3", "_DISABLED x", "_nul", "Motion", "\u821e"])

    def test_what_is_left_out_is_named(self):
        self.source(DANCE + """[AnimationSmile]
duration=3
face.0.skeleton=Rig
face.0.control=mouth_happy_m_ctrl
samples=animations/smile.effanim
[AnimationSolo]
label=Solo
duration=3
samples=animations/girl.effanim
[AnimationGone]
duration=3
samples=animations/gone.effanim
[VariantMixed]
default=Lead_Girl
profile.lady=AudioSong
[TimelineMixed]
clips=VariantMixed
[TimelineFive]
label=Five
clips=Lead_Girl, Lead_Loli, Solo, Smile, Gone, Missing
loop=1
""")
        (self.files / "smile.effanim").write_bytes(samples([[0, 1]]))
        plan = author.run(self.ini)
        self.assertEqual(list(plan["motions"]), ["TimelineSong", "TimelineFive"])
        five = plan["motions"]["TimelineFive"]
        self.assertEqual(([d["bodies"]["default"] for d in five["dancers"]], five["loop"]),
                         (["AnimationLead_Girl", "AnimationLead_Loli", "AnimationSolo"], True))
        text_ = "\n".join(five["issues"])
        for part in ("AnimationSmile: moves neither", "AnimationGone: ", "Missing is not in the package"):
            self.assertIn(part, text_)
        del plan["motions"]["TimelineSong"]
        report = self.convert(self.ini, plan)
        self.assertEqual((list(report["motions"]), report["unused_motions"]), (["TimelineFive"], ["TimelineSong"]))
        self.assertTrue(any(x.startswith("TimelineMixed cannot be read: VariantMixed mixes") for x in report["issues"]))
        lines = (self.dst / "Motions" / "Five" / "set.ini").read_text(encoding="utf-8").splitlines()
        self.assertEqual(lines[2:], ["motion=dance.efmotion", "motion2=dance2.efmotion", "motion3=dance3.efmotion", "loop=on"])

    def test_outfit_with_a_dance(self):
        """A package may hold both. Numeric tracks stay with the outfit, now also in the library's form."""
        (self.input / "coat.effres").write_bytes(eff_mesh())
        values = (text("EFF_ANIMATION_ACL/1") + struct.pack("<3Q", 45, 4, 0) + struct.pack("<8d", 0, 0, 2.5, 2.5, 0, 1, 0, 5.5)
                  + struct.pack("<Q", len(VALUES)) + VALUES + struct.pack("<Q", 0))
        (self.input / "sample.bin").write_bytes(values)
        extra = "".join(f"[Parameter{x}]\nvariable=${x}\n" for x in "abc")
        ini = EFF.replace("track.0=$size", "track.0=$a\ntrack.1=$b\ntrack.2=$size\ntrack.3=$c") + extra
        self.source(ini + "[SkeletonRig]" + DANCE.partition("[SkeletonRig]")[2])
        report = self.convert(self.ini, self.mapping(self.ini))
        self.assertEqual(list(report["motions"]), ["TimelineSong"])
        self.assertTrue((self.dst / "Motions" / "Song  one two" / "set.ini").is_file())
        script = (self.dst / "author.efvk").read_text(encoding="utf-8")
        drawn = [line for line in script.splitlines() if line.startswith("samples=")]
        self.assertEqual(len(drawn), 4)
        np.testing.assert_allclose([float(x) for x in drawn[2][8:].split(",")], [values_of(f)[2] for f in range(45)], atol=1e-3)
        self.assertFalse(any("AnimationLead" in x or "Resource" in x or "AnimationA skipped" in x for x in report["issues"]), report["issues"])

    def test_command_line(self):
        self.source()
        out = StringIO()
        with redirect_stdout(out):
            main([str(self.ini), "--author", "inspect"])
        cfg = self.path / "map.json"
        cfg.write_text(out.getvalue(), encoding="utf-8")
        with redirect_stdout(StringIO()):
            main([str(self.ini), "--author", "convert", "--mapping", str(cfg), "--output", str(self.path / "Out")])
        report = json.loads((self.path / "Out" / "import-report.json").read_bytes())
        self.assertEqual(report["motions"]["TimelineSong"]["folder"], "Song  one two")
        self.assertTrue(encoded(report))


if __name__ == "__main__":
    unittest.main()
