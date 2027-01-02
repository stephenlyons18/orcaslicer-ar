#!/usr/bin/env python3
"""What a person does with the app, done to the APK on the simulated headset (tools/sim.sh test; docs in sim/runtime.cpp).

    tools/sim.sh test                    every scenario on every simulated headset
    tools/sim.sh test grab vr            only the scenarios / headsets named

Each headset starts the app once. A scenario fails on a wrong result, a crash, or anything the OpenXR specification forbids.
It says nothing about speed or feel on a real headset. The app gets its settings from here (PRINTERS), as after its wizard."""
import argparse, base64, hashlib, json, math, os, re, shutil, socket, struct, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
from sim import Sim, rotate

HEADSETS = ("quest3s", "blend", "vr")     # Meta passthrough; standard blending and core controllers; no view of the room
NEEDS = {"grab_trigger": "only a trigger", "hands": "hands", "object_hand": "hands", "lift_hand": "hands", "paint_hand": "hands", "typing": "hands", "grab_hand": "hands", "grab": "grip", "two_hands": "grip", "tracking_loss": "grip", "system_menu": "grip", "device_models": "models"}
LACKS = {"vr": {"hands", "grip", "models"}, "quest3s": {"models", "only a trigger"}, "blend": {"only a trigger"}}         # vr: its controllers have a trigger and a menu button, nothing else. models: the headset's own ones
CONTEXT = {"blend": "secondary/click"}   # the button that opens the menu of an object there
MENU = {"blend": "primary/click"}         # the button that is "menu" there
FLOOR = {"vr": 1.6}                       # without a floor level the app counts heights from the head at the start
# in the order of the app's list; the bed's model from front to back in mm (its STL file, across the middle)
PRINTERS = (("Anycubic", "Anycubic Predator", 384), ("BBL", "Bambu Lab A1", 276), ("BBL", "Bambu Lab A1 mini", 189))
ACTIVITY = Sim.PACKAGE + "/org.orcaport.mobile.ar.ArActivity"


def check(ok, what):
    if not ok: raise AssertionError(what)


def near(a, b, tol, what):
    check(all(abs(x - y) <= tol for x, y in zip(a, b)), f"{what}: {[round(x, 3) for x in a]}, expected {[round(x, 3) for x in b]} +- {tol}")


class App(Sim):
    def __init__(self, adb, headset, out):
        super().__init__(adb); self.headset, self.out, self.other = headset, out, {}

    def start(self):
        self.adb("root"); self.adb("wait-for-device"); self.adb("shell", "am", "force-stop", self.PACKAGE); self.settings(); self.adb("shell", "setprop", "debug.orcasim.device", self.headset)
        self.adb("logcat", "-c"); self.adb("shell", "am", "start", "-n", ACTIVITY); self.connect(30); self.wait(self.plate, 60, "the plate")
        self.ready()

    def settings(self):
        """What the wizard leaves behind: three printers, the A1 chosen; or what `other` holds instead."""
        c = {"header": "OrcaSlicer 2.5.0-dev", "firstguide": {"finish": True}, "app": {"region": "North America", "show_hints": False},
             "models": [{"vendor": v, "model": m, "nozzle_diameter": "0.4"} for v, m, _ in PRINTERS], "presets": {"machine": "Bambu Lab A1 0.4 nozzle", "filaments": None}, **self.other}
        d = f"/data/data/{self.PACKAGE}/files/OrcaSlicer"; who = self.adb("shell", f"stat -c %u /data/data/{self.PACKAGE}").strip()
        subprocess.run([self.adb_exe, "-s", self.SERIAL, "shell", "-T", f"rm -f /data/data/{self.PACKAGE}/shared_prefs/ar.xml /data/data/{self.PACKAGE}/shared_prefs/bambu.xml; mkdir -p {d}; cat > {d}/OrcaSlicer.conf; chown -R {who}:{who} /data/data/{self.PACKAGE}/files; restorecon -R /data/data/{self.PACKAGE}/files"],
                       input=json.dumps(c).encode(), check=True)

    def ready(self):
        """Loaded, no dialog in the way."""
        self.wait(lambda: self.green((0.0, 0.05, 0.4, 0.12)), 60, "the Prepare tab")

    def log(self, tag="orca-ar"): return self.adb("logcat", "-d", "-s", tag)

    def wait(self, f, seconds, what):
        end = time.time() + seconds
        while True:
            r = f()
            if r: return r
            check(time.time() < end, f"no sign of {what} after {seconds} s"); time.sleep(0.3)

    def plate(self):
        """Where the plate's middle is: x, y, z (m), turned (degrees), scale (1 = real size)."""
        m = re.findall(r"plate at (\S+) (\S+) (\S+), turned (\S+), scale (\S+)", self.log())
        if not m: return None
        p = [float(v) for v in m[-1]]; p[1] += FLOOR.get(self.headset, 0); return p

    def picture_of(self, box=(0, 0, 1, 1)):
        self.panel_shot(None); w, h, d = self.picture; l, t, r, b = self.crop; cw, ch = r - l, b - t
        return [d[((h - 1 - t - int(y * ch)) * w + l + int(x * cw)) * 4 + 1] for y in frange(box[1], box[3], 40) for x in frange(box[0], box[2], 60)]

    def changed(self, before, box=(0, 0, 1, 1)):
        now = self.picture_of(box); return sum(abs(a - b) > 24 for a, b in zip(before, now)) / len(now)

    def bare(self): self.mode("L", "hand"); self.mode("R", "hand"); self.frames(12)
    def controllers(self): self.mode("L", "controller"); self.mode("R", "controller"); self.at("L", (-0.2, 1.2, -0.3)); self.at("R", (0.2, 1.2, -0.3)); self.frames(12)

    def selected(self):
        """The box around the selected objects, mm on the bed: x y z x y z; zeros when nothing is."""
        m = re.findall(r"selected from (\S+) (\S+) (\S+) to (\S+) (\S+) (\S+)", self.log()); return [float(v) for v in m[-1]] if m else [0.0] * 6

    def room(self, p):
        """A place on the bed (mm; the plate not turned, at real size) in the room."""
        x, y, z = self.plate()[:3]; return [x + (p[0] - 128) / 1000, y + p[2] / 1000, z - (p[1] - 128) / 1000]

    def becomes(self, want, tol, what):
        self.wait(lambda: all(abs(a - b) <= tol for a, b in zip(self.selected(), want)), 5, f"{what}: {[round(v, 1) for v in want]}, it is {self.selected()}")

    def badge(self, b):
        """Presses a button of the bar under the panel: 0 real size, 1 passthrough, 2 volume, 3 where to edit, 4 smaller, 5 larger, 6 flat, 7 hints (Interaction::badgeButton)."""
        width, buttons = 1.10, {3: 384, 5: 96, 0: 270, 4: 96, 2: 220, 1: 316, 7: 170, 6: 130}; x = 2200 - 16
        for k, w in buttons.items():
            x -= w
            if k == b: break
            x -= 16
        w = self.windows()[0]; self.aim("R", self.window(1 - (width - (x + buttons[b] / 2) / 2000) / w["size"][0], 1 + (0.018 + 0.03) / w["size"][1])); self.frames(4); self.click("R"); self.frames(4)

    def texts(self):
        """What stands in the window, as the app lists it (ArActivity.dump): (left, top, right, bottom, text). An icon is called "#name". The latest dialog or menu comes last."""
        return [(*map(float, m[:4]), m[4]) for m in re.findall(r"^ui (\S+) (\S+) (\S+) (\S+) (.*?)\r?$", self.adb("shell", "dumpsys", "activity", ACTIVITY, "ui"), re.M)]

    def find(self, name, among=-1, seconds=5):
        """The middle of what bears this name, or a name that begins, ends or goes on so (with an * there). Of several the last one: a dialog lies over the rest."""
        def look():
            hits = [t for t in self.texts() if self.called(t, name)]
            return hits and -len(hits) <= among < len(hits) and hits[among]
        l, t, r, b, _ = self.wait(look, seconds, f'"{name}" in the window'); return (l + r) / 2, (t + b) / 2

    @staticmethod
    def called(t, name): return name[1:-1] in t[4] if name[0] + name[-1] == "**" else t[4].startswith(name[:-1]) if name.endswith("*") else t[4].endswith(name[1:]) if name.startswith("*") else t[4] == name
    def has(self, name): return any(self.called(t, name) for t in self.texts())
    def choose(self, *names):
        """Presses buttons and menu lines by their names, one after the other."""
        self.controllers(); self.face()
        for n in names: self.tap(*self.find(n)); time.sleep(0.5)

    def edge(self, x=0.1, z=0.115):
        """A place at the bed's front edge, off its middle."""
        p = self.plate(); return [p[0] + x, p[1], p[2] + z]

    def menu(self):
        """The menu button, held: everything in front of the viewer."""
        b = MENU.get(self.headset, "menu/click"); self.press("L", b); self.frames(45); self.release("L", b)

    def undo(self):
        """With the panel's button. A hand still at an object belongs to that object, so it is drawn back first."""
        self.controllers(); self.face(); self.tap(0.142, 0.027); self.head()

    def hold(self, hand, p, d=(0.0, -0.25, -1.0), what="squeeze"):
        """Takes hold at p. The ray points past everything."""
        self.move(hand, p, d); self.frames(4); self.press(hand, what); self.frames(25)        # a fist must last a moment

    def move(self, hand, p, d=(0.0, -0.25, -1.0)): self.send("palm", hand, *map(float, p), *map(float, d))

    def carry(self, hand, p, q, steps=12):
        for i in range(1, steps + 1): self.move(hand, [a + (b - a) * i / steps for a, b in zip(p, q)]); self.frames(1)
        self.frames(3)

    def settled(self): self.frames(6); time.sleep(0.15); return self.plate()


def frange(a, b, n): return [a + (b - a) * (i + 0.5) / n for i in range(n)]


# ---- scenarios

def device_models(s):
    """In a drawn room the headset's own models of its controllers are seen, their parts where it says; what it hides is not drawn. In the real room there are none,
    but before the window, which would hide the real controller."""
    s.wait(lambda: s.log().count("controller model: loaded, 2 moving parts") == 2, 10, "both models"); s.head(0, 1.6, 0.3); s.controllers()
    def seen(name, x=0.1, y=1.5):
        s.at("R", (x, y, -0.1)); s.aim("R", (x, y - 0.3, -2)); s.frames(6); s.shot(f"{s.out}/{s.headset}-{name}.png"); w, h, d = s.picture; found = {"red": [], "green": [], "magenta": []}
        for y in range(0, h, 2):
            for x in range(0, w, 2):
                r, g, b = d[(y * w + x) * 4:(y * w + x) * 4 + 3]; c = "red" if r > 90 and g < r / 3 and b < r / 3 else "green" if g > 90 and r < g / 3 and b < g / 3 else "magenta" if r > 90 and b > 90 and g < r / 3 else None
                if c: found[c].append((x, y))
        return found
    a = seen("models-room", 0.22, 1.42); check(len(a["red"]) < 30, "a model over the real controller"); a = seen("models-window"); check(len(a["red"]) > 100, "the window hides the controller before it"); s.controllers(); s.face(); s.badge(1); time.sleep(0.5); s.head(0, 1.6, 0.3)
    b = seen("models"); check(len(b["red"]) > 100 and len(b["green"]) > 30, f"the model is not there: {[(k, len(v)) for k, v in b.items()]}"); check(len(b["magenta"]) < 5, "a part that the headset hides")
    s.press("R", "trigger"); s.frames(4); c = seen("models-pressed"); s.release("R", "trigger"); top = lambda f: sum(y for _, y in f["green"]) / max(1, len(f["green"])); check(abs(top(b) - top(c)) > 4, f"the trigger did not move: {top(b)}, {top(c)}")
    s.bare(); s.frames(6); s.shot(None); w, h, d = s.picture; check(sum(d[i] > 90 and d[i + 1] < d[i] / 3 and d[i + 2] < d[i] / 3 for i in range(0, w * h * 4, 16)) < 30, "a controller's model in a bare hand")
    s.controllers(); s.face(); s.badge(1); s.face()


def placed(s):
    """The plate on a table in front of the viewer, the panel above it, both from where the viewer stood at the start."""
    x, y, z, turned, scale = s.plate(); w = s.windows()[0]["pos"]
    near((x, y, z), (0, 1.12, -0.62), 0.02, "the plate"); near((turned, scale), (0, 1), 0.1, "its turn and size")
    n = len(s.log().split("\n")); s.controllers(); time.sleep(3.5); f = frames_of(s, n); check(f and f[3] >= 30, f"only {f and f[3]} frames a second with an empty plate and two controllers")
    check(w[2] < z - 0.2 and w[1] > y + 0.3, f"the panel {w} is not behind and above the plate")


def bed_depth(s, name):
    """From front to back in mm, measured in a picture from straight above."""
    x, y, z = s.plate()[:3]; s.at("L", (-1, 1, 0.5)); s.at("R", (1, 1, 0.5)); s.aim("L", (-1, 0, 1)); s.aim("R", (1, 0, 1)); up = 0.45
    s.head(x + 0.0315, y + up, z, 0, -math.pi / 2); s.frames(5); s.shot(f"{s.out}/{s.headset}-{name}.png", step=2); w, h, d = s.picture; l, r, u, b = map(math.tan, s.FOV)
    def across(line): return sum(abs(d[k] - d[k + 2]) < 22 and d[k] > 60 for k in line)                       # the bed is grey, the floor is wood
    mid = int((l / (l + r) + 0.02) * w); mm = across([(i * w + mid) * 4 for i in range(h)]) / h * (u + b) * up * 1000
    s.controllers(); s.head(); return mm


def beds(s):
    """Each printer's own bed, at its real size, in the place of the one before."""
    a = s.plate()
    for row, (_, name, deep) in list(enumerate(PRINTERS))[::2] + [(1, PRINTERS[1])]:
        s.face(); s.tap(0.15, 0.23); time.sleep(1.2); s.tap(0.42, 0.204 + 0.048 * row); time.sleep(2.5); s.ready()
        near(s.settled(), a, 0.002, f"the place of the {name}'s bed"); mm = bed_depth(s, name.replace(" ", "-"))
        check(abs(mm - deep) < 0.03 * deep, f"the {name}'s bed is {mm:.0f} mm deep in the room, not {deep}")


def tabs(s, click="trigger"):
    """Preview and back, by ray."""
    away = lambda: s.at("R", (0.5, 0.9, 0.0))                     # a hand before the window is seen in front of it
    away(); before = s.picture_of((0, 0.12, 1, 1)); s.tap(0.21, 0.08, what=click); away()
    s.wait(lambda: s.changed(before, (0, 0.12, 1, 1)) > 0.02, 10, "the Preview screen"); s.wait(lambda: not s.has("Plate Type"), 5, "Preview without the settings of Prepare"); s.tap(0.095, 0.08, what=click); away()
    s.wait(lambda: s.has("Plate Type") and s.has("Line width"), 10, "the Prepare screen again")


def menus(s, click="trigger"):
    """A menu opens inside the panel and goes away again."""
    box = (0, 0.05, 0.4, 0.6); before = s.picture_of(box); s.tap(0.035, 0.027, what=click)
    s.wait(lambda: s.changed(before, box) > 0.05, 8, "the File menu"); s.panel_shot(f"{s.out}/{s.headset}-menu.png", step=2)
    s.tap(0.75, 0.6, what=click); s.at("R", (0.5, 0.9, 0.0)); s.wait(lambda: s.changed(before, box) < 0.02, 8, "the menu closing")


def hands(s):
    """The same with bare hands."""
    s.bare(); tabs(s, "pinch"); menus(s, "pinch"); s.controllers()


def grab(s, what="squeeze"):
    """The bed follows a hand that closes at it, and stays where it is let go. A hand that closes anywhere else, arrives closed, or only pinches moves nothing."""
    s.face(); a = s.plate(); other = "pinch" if what == "fist" else "trigger"
    for p, q in (((0.3, 1.5, -0.3), (0.45, 1.3, -0.4)), ((0.4, 1.12, -0.5), (0.1, 1.12, -0.5)), ((0.0, 1.4, -0.4), (0.1, 1.12, -0.5))):    # in the air; from beside and from above into the bed
        s.hold("R", p, what=what); s.carry("R", p, q); s.carry("R", q, [q[0] - 0.1, q[1] + 0.1, q[2]]); s.release("R", what); near(s.settled(), a, 0.0005, "the bed, not held")
    p = s.edge(); s.hold("R", p, what=other); s.carry("R", p, [p[0] + 0.1, p[1] + 0.1, p[2]]); s.release("R", other); near(s.settled(), a, 0.0005, "the bed after a pinch")
    p = s.edge(); q = [p[0] + 0.1, p[1] + 0.1, p[2] + 0.05]; s.hold("R", p, what=what); s.carry("R", p, q); s.frames(20); s.release("R", what); b = s.settled()
    near(b[:3], [u + v - w for u, v, w in zip(a, q, p)], 0.016, "the bed after the move"); near(b[3:], a[3:], 0.01, "its turn and size")
    p = s.edge(); q = [p[0] - 0.1, p[1] - 0.1, p[2] - 0.05]; s.hold("R", p, what=what); s.carry("R", p, q); s.frames(20); s.release("R", what); near(s.settled()[:3], a[:3], 0.02, "the bed moved back")

def grab_hand(s):
    """The same with a fist."""
    s.bare(); grab(s, "fist"); s.controllers()


def grab_trigger(s):
    """Controllers without a grip: the trigger holds the bed by its edge, and only there; beside an object, over the bed's middle, it does not."""
    s.controllers(); s.head(); a = s.plate()
    def drag(p, by):
        s.at("R", p); s.aim("R", (p[0], p[1] - 0.25, p[2] - 1)); s.frames(8); s.press("R", "trigger"); s.frames(6)
        for i in range(1, 13): q = [u + v * i / 12 for u, v in zip(p, by)]; s.at("R", q); s.aim("R", (q[0], q[1] - 0.25, q[2] - 1)); s.frames(1)
        s.frames(20); s.release("R", "trigger"); return s.settled()
    near(drag((a[0] + 0.05, a[1] + 0.02, a[2] + 0.06), (0.08, 0.05, 0)), a, 0.0005, "the bed after a drag over its middle"); near(drag((a[0], a[1] + 0.35, a[2] + 0.12), (0.08, 0.05, 0)), a, 0.0005, "the bed after a drag in the air")
    e = (a[0] + 0.05, a[1], a[2] + 0.13); near(drag(e, (0.1, 0.05, 0))[:3], (a[0] + 0.1, a[1] + 0.05, a[2]), 0.02, "the bed carried by its edge"); near(drag([u + v for u, v in zip(e, (0.1, 0.05, 0))], (-0.1, -0.05, 0))[:3], a[:3], 0.02, "the bed carried back")


def two_hands(s):
    """Both hands at the bed turn and resize it; the buttons under the window resize it in steps and back to real size. Far from the bed they do nothing."""
    s.face(); a = s.plate()
    def both(l, r, l2, r2):
        s.move("L", l); s.move("R", r); s.frames(4); s.press("L", "squeeze"); s.press("R", "squeeze"); s.frames(10)
        for i in range(1, 17): k = i / 16; s.move("L", [u + (v - u) * k for u, v in zip(l, l2)]); s.move("R", [u + (v - u) * k for u, v in zip(r, r2)]); s.frames(1)
        s.frames(25); s.release("L", "squeeze"); s.release("R", "squeeze"); return s.settled()
    near(both((-0.3, 1.5, -0.3), (0.3, 1.5, -0.3), (-0.1, 1.5, -0.3), (0.1, 1.5, -0.3)), a, 0.0005, "the bed, both hands in the air")
    l, r = s.edge(-0.1), s.edge(0.1); b = both(l, r, [l[0] + 0.05, l[1] + 0.05, l[2]], [r[0] + 0.05, r[1] + 0.05, r[2]]); near(b[4:], (1,), 0.0005, "the size after carrying it"); near(b[:2], (a[0] + 0.05, a[1] + 0.05), 0.013, "its place")
    l, r = s.edge(-0.1), s.edge(0.1); b = both(l, r, [l[0] - 0.05, *l[1:]], [r[0] + 0.05, *r[1:]]); near(b[4:], (1.5 / 1.08,), 0.03, "the size after pulling"); near(b[3:4], (a[3],), 0.5, "its turn")
    s.controllers(); s.face(); s.shot(f"{s.out}/{s.headset}-bed-larger.png", step=2); s.badge(0); near(s.settled()[4:], (1,), 0.0005, "real size again"); c = s.plate()
    s.badge(5); near(s.settled()[4:], (1.5,), 0.0005, "a step larger"); s.badge(4); s.badge(4); near(s.settled()[4:], (0.75,), 0.0005, "two steps smaller"); s.badge(0); near(s.settled(), c, 0.001, "the bed after all the steps")
    l, r = s.edge(-0.1), s.edge(0.1); m = [(u + v) / 2 for u, v in zip(l, r)]; t = 0.5; b = None                                                      # turned like a wheel
    s.move("L", l); s.move("R", r); s.frames(4); s.press("L", "squeeze"); s.press("R", "squeeze"); s.frames(10)
    for i in range(1, 17): t = 0.5 * i / 16; s.move("L", (m[0] - 0.1 * math.cos(t), m[1], m[2] + 0.1 * math.sin(t))); s.move("R", (m[0] + 0.1 * math.cos(t), m[1], m[2] - 0.1 * math.sin(t))); s.frames(1)
    s.frames(25); s.release("L", "squeeze"); s.release("R", "squeeze"); b = s.settled(); near(b[3:4], (a[3] + math.degrees(0.5 - 0.09),), 1.5, "the turn"); near(b[4:], (1,), 0.0005, "the size after turning")
    s.controllers(); s.head(); s.frames(5); s.menu(); near(s.settled()[:4], (0, 1.12, -0.62, 0), 0.03, "the bed in front again")


def tilted(s): m = re.findall(r"plate at .* tilted (\S+)", s.log()); return float(m[-1]) if m else 0.0


def tilt(s):
    """A hand or controller that holds the bed's edge tilts it, as an object in the hand; nearly level it is level; FLAT, under the window and at the bed, lays it flat again where it stands."""
    for bare in (True, False):
        if ("hands" if bare else "grip") in LACKS.get(s.headset, ()): continue
        s.controllers(); s.face(); s.head(); a = s.plate(); near((tilted(s),), (0,), 0.05, "the bed's tilt at the start"); who, what = ("hand", "fist") if bare else ("controller", "squeeze")
        if bare: s.bare()
        def turn(frm, to):                                                # nods the hand that holds the edge from one angle to another (degrees, up is positive), then lets go
            p = s.plate(); e = [p[0] + 0.1, p[1], p[2] + 0.115]; d = lambda g: (0.0, math.sin(math.radians(g)), -math.cos(math.radians(g)))
            put = lambda g: s.move("R", e, d(g)) if bare else (s.at("R", e), s.aim("R", [u + v for u, v in zip(e, d(g))]))
            put(frm); s.frames(6); s.press("R", what); s.frames(25)
            for i in range(1, 21): put(frm + (to - frm) * i / 20); s.frames(1)
            s.frames(25); s.release("R", what); s.frames(5); s.controllers() if not bare else s.move("R", (0.4, 1.3, -0.2)); s.frames(5); return s.settled()
        b = turn(-15, 5); near(b[:4], a[:4], 0.3, f"the bed after a {who} nodded a little"); near((tilted(s),), (0,), 0.05, f"its tilt after a {who} nodded a little")
        turn(-15, 45); t = tilted(s); check(30 < t < 50, f"a {who} that nods by 60 degrees tilts the bed by {t}"); s.head(0, 1.6, 0.2, 0, -0.35); s.shot(f"{s.out}/{s.headset}-tilted-{who}.png", step=1); s.head()
        s.controllers(); s.face(); b = s.plate(); w = s.window(0.2, 1); s.at("R", (w[0], w[1] + 0.2, w[2] + 0.3)); s.badge(6); time.sleep(0.5); s.settled();      # (from over the tilted bed, which stands between)
        near((tilted(s),), (0,), 0.05, "the tilt after FLAT"); near(s.plate()[:3], b[:3], 0.002, "the bed's middle after FLAT")
        if bare: s.bare()
        turn(-15, 45); s.head(); s.controllers(); m = re.findall(r"flat button at (\S+) (\S+) (\S+)", s.log()); check(m, "no button at the tilted bed"); q = [float(v) for v in m[-1]]; q[1] += FLOOR.get(s.headset, 0)
        s.at("R", (q[0], q[1] + 0.1, q[2] + 0.35)); s.aim("R", q); s.frames(6); s.click("R"); s.settled(); near((tilted(s),), (0,), 0.05, "the tilt after LAY FLAT at the bed"); s.menu(); s.settled()


def lit(s):
    """What a hand or controller would take is named and lit, exactly where its shape is; a near miss lights nothing. Its hints can be switched off."""
    b = s.selected(); check(any(b), "no object to point at"); s.controllers(); s.face(); c = middle(b); top = b[5]; said = lambda: re.findall(r"right hand at (\w+)", s.log())[-1:]
    def at(what, name): s.frames(6); s.wait(lambda: said() == [what], 3, f"{what} with {name}: it is {said()}")
    s.at("R", (0.3, 1.45, -0.2)); s.aim("R", s.room((c[0], c[1], top - 1))); at("object", "a ray"); s.head(0.1, 1.5, 0.0, 0, -0.5); s.frames(6); s.shot(f"{s.out}/{s.headset}-lit-ray.png", step=1)
    s.aim("R", s.room((c[0], c[1] - 40, 0))); at("nothing", "a ray beside it")
    n = s.log().count("hint right: "); s.aim("R", s.room((c[0], c[1], top - 1))); s.frames(50); s.wait(lambda: s.log().count("hint right: ") > n, 3, "the hint"); s.shot(f"{s.out}/{s.headset}-hint.png", step=1)
    if "grip" not in LACKS.get(s.headset, ()): s.at("R", s.room((c[0], c[1], top + 6))); s.aim("R", [u + v for u, v in zip(s.room((c[0], c[1], top + 6)), (0, 0.3, -1))]); at("object", "a controller at it")
    s.at("R", s.room((c[0], c[1], top + 45))); s.aim("R", [u + v for u, v in zip(s.room((c[0], c[1], top + 45)), (0, 0.3, -1))]); at("nothing", "a controller over it")
    if "hands" in LACKS.get(s.headset, ()): return
    s.bare(); s.send("tip", "R", *s.room((c[0], c[1], top + 5)), 0, -0.6, -0.8); at("object", "a fingertip at it"); s.shot(f"{s.out}/{s.headset}-lit-hand.png", step=1)
    s.send("tip", "R", *s.room((c[0], c[1], top + 30)), 0, -0.6, -0.8); at("nothing", "a fingertip 3 cm over it, its ray past it")
    # a hand before the window, at it and behind it
    s.head(); w = s.window(0.45, 0.5)
    for name, z in (("before", 0.12), ("behind", -0.12)): s.send("tip", "R", w[0], w[1], w[2] + z, 0, 0.1, -1); s.frames(6); s.shot(f"{s.out}/{s.headset}-hand-{name}.png", step=1)
    # a finger that comes from behind or wipes across presses nothing: the button that slices
    k = s.log().count("slicing ended"); q = s.window(0.805, 0.081)
    for way in ([(0, 0, -0.1), (0, 0, 0.1)], [(-0.15, 0, 0.03), (0.15, 0, -0.01)], [(0.3, 0, -0.01), (0, 0, -0.01)]):
        for i in range(13): s.send("tip", "R", *[u + a + (b - a) * i / 12 for u, a, b in zip(q, *way)], 0, 0, -1); s.frames(1)
        s.send("tip", "R", 0.4, 1.3, -0.2, 0, 0, -1); s.frames(4)
    time.sleep(1.5); check(s.log().count("slicing ended") == k, "a finger from behind, or wiping across, pressed the button that slices")
    s.controllers(); s.face(); n = len(re.findall("hints off", s.log())); s.badge(7); s.wait(lambda: len(re.findall("hints off", s.log())) > n, 3, "the hints going off")
    m = s.log().count("hint right: "); s.head(); s.at("R", (0.3, 1.45, -0.2)); s.aim("R", s.room((c[0], c[1], top - 1))); s.frames(70); check(s.log().count("hint right: ") == m, "a hint while they are off"); s.controllers(); s.face(); s.badge(7)


def bar(s, what="trigger"):
    """The window moves only by the bar at its top, and then smoothly, facing the viewer. Gripping or dragging elsewhere on it, or losing the hand, does not move it."""
    s.controllers(); s.face(); s.head(); w = s.windows()[0]; pos = lambda: s.windows()[0]["pos"]; a = pos(); bed = s.plate(); top = lambda: s.window(0.3, -0.03 / s.windows()[0]["size"][1])
    def drag(at, by, press, n=16):
        s.aim("R", at); s.frames(6); s.press("R", press); path = []
        for i in range(1, n + 1): s.aim("R", [u + v * i / n for u, v in zip(at, by)]); s.frames(1); path.append(pos())
        s.frames(25); return path
    for u, v, press in ((0.5, 0.5, "squeeze"), (0.5, 0.035, "squeeze"), (0.7, 0.6, "trigger")):
        if press == "squeeze" and "grip" in LACKS.get(s.headset, ()): continue
        drag(s.window(u, v), (0.3, 0.1, 0), press); s.release("R", press); s.frames(5); near(pos(), a, 0.0005, f"the window, held at {u}, {v}")
    path = drag(top(), (0.3, -0.25, 0), what); s.head(); s.frames(5); s.shot(f"{s.out}/{s.headset}-bar.png", step=2); b = pos()
    check(b[0] > a[0] + 0.15 and b[1] < a[1] - 0.08, f"the bar does not move the window: {a}, {b}"); jump = max(math.dist(p, q) for p, q in zip([a, *path], path)); check(jump < 0.08, f"it jumps {jump:.3f} m in a frame")
    s.send("track", "R", 0); s.frames(5); s.at("R", (0.6, 1.4, 0)); s.aim("R", (3, 1, -1)); s.send("track", "R", 1); s.frames(10); near(pos(), b, 0.005, "the window after a lost hand"); s.release("R", what)
    s.aim("R", (0, 2, -2)); s.frames(10); near(pos(), b, 0.005, "the window, let go"); near(s.settled(), bed, 0.0005, "the bed meanwhile")
    s.menu(); s.frames(5); near(pos(), a, 0.02, "the window back in its place")


def middle(b): return [(b[i] + b[i + 3]) / 2 for i in range(3)]
def shifted(b, x, y): return [b[0] + x, b[1] + y, b[2], b[3] + x, b[4] + y, b[5]]


def rest_on(s, p):
    """A press that rests at a place on the bed: the menu of what is there."""
    s.controllers(); s.head(); s.at("R", (0.2, 1.5, -0.3)); s.aim("R", s.room(p)); s.frames(4); s.press("R", "trigger"); time.sleep(1.2); s.release("R", "trigger"); time.sleep(0.6)


def cube(s):
    """A cube, selected, in the middle of an empty plate: from the menu a long press on the plate opens."""
    rest_on(s, (60, 60, 0)); s.choose("Add Primitive", "Cube"); s.head(); s.wait(lambda: s.selected()[5] > 0, 8, "the cube"); near(s.selected(), (115.2, 115.2, 0, 140.8, 140.8, 25.6), 0.1, "the cube")


def object_move(s, put=lambda s, p: (s.at("R", p), s.aim("R", [p[0], p[1] - 0.3, p[2] - 1.0])), what="trigger"):
    """Taken hold of where it is, the object follows the hand (from 8 mm on), the plate stays; one undo puts it back."""
    a, plate, p = s.selected(), s.plate(), s.room(middle(s.selected())); put(s, [p[0] + 0.06, p[1], p[2]])
    s.frames(20); s.press("R", what); s.frames(10); put(s, [p[0] + 0.12, p[1], p[2]]); s.frames(10); s.release("R", what); time.sleep(0.6)
    check(s.selected() == a or not any(s.selected()), f"a pinch beside the object changed it: {s.selected()}")
    if not any(s.selected()): put(s, p); s.frames(20); s.press("R", what); s.release("R", what); s.becomes(a, 0.01, "the object selected by a touch")
    put(s, p); s.frames(20); s.press("R", what); s.frames(10)
    for i in range(1, 13): put(s, [p[0] + 0.048 * i / 12, p[1], p[2]]); s.frames(1)
    s.frames(4); s.shot(f"{s.out}/{s.headset}-{'hand' if what == 'pinch' else 'object'}.png", step=2); s.release("R", what); s.becomes(shifted(a, 40, 0), 0.3, "the object after the move")
    near(s.settled(), plate, 0.0005, "the plate"); s.undo(); s.becomes(a, 0.01, "the object after one undo")


def object_hand(s):
    """The same with bare hands, thumb and index finger at the object."""
    s.bare(); object_move(s, lambda s, p: s.send("pinch", "R", *map(float, p), 0.0, -0.3, -1.0), "pinch"); s.controllers()


def object_ray(s):
    """From a distance: an unsteady ray only selects, a drag moves the object with the point the ray took hold of."""
    a = s.selected(); top = middle(a); top[2] = a[5]; s.controllers(); s.head(); s.at("R", (0.15, 1.6, -0.35)); s.aim("R", s.room(top)); s.frames(4)
    s.press("R", "trigger")
    for k in range(12): s.aim("R", s.room([top[0] + (2 if k % 2 else -2), top[1], top[2]])); s.frames(1)
    s.release("R", "trigger"); time.sleep(0.6); near(s.selected(), a, 0.01, "an unsteady press moved the object")
    if s.headset == "vr": s.face(); s.tap(0.8, 0.8); time.sleep(0.4); s.head(); s.at("R", (0.15, 1.6, -0.35))        # no menu button there: such a press opens the object's menu
    s.aim("R", s.room(top)); s.frames(4); s.press("R", "trigger")
    for i in range(1, 13): s.aim("R", s.room([top[0] - 60 * i / 12, top[1] + 30 * i / 12, top[2]])); s.frames(1)
    s.frames(20); s.release("R", "trigger"); time.sleep(0.8); b = s.selected(); far = math.hypot(b[0] - a[0] + 60, b[1] - a[1] - 30)
    check(far < 14 and b[0] < a[0] - 40, f"the object is {far:.1f} mm from where the ray put it: {b}"); near([b[3] - b[0], b[4] - b[1], b[5]], [25.6] * 3, 0.01, "its size")
    s.undo(); s.becomes(a, 0.01, "the object after one undo")


def object_two_hands(s):
    """The second hand joins: apart makes it larger, about each other turns it, its foot stays on the plate. Not the view's size."""
    a, plate = s.selected(), s.plate(); p = s.room(middle(a)); s.controllers(); s.head()
    def both(r, t): s.at("R", [p[0] + r * math.cos(t), p[1], p[2] - r * math.sin(t)]); s.at("L", [p[0] - 0.1 - r * math.cos(t), p[1], p[2] + r * math.sin(t)])
    both(0, 0); s.frames(8); s.press("R", "trigger"); s.press("L", "trigger"); s.frames(4)
    for i in range(1, 13): both(0.055 * i / 12, 0); s.frames(1)
    s.frames(6); s.shot(f"{s.out}/{s.headset}-scaled.png", step=2); s.release("L", "trigger"); s.release("R", "trigger"); c = middle(a)
    s.becomes([c[0] - 25.6, c[1] - 25.6, 0, c[0] + 25.6, c[1] + 25.6, 51.2], 0.4, "twice the size"); near(s.settled(), plate, 0.0005, "the plate")
    s.undo(); s.becomes(a, 0.01, "the object after one undo")
    both(0, 0); s.frames(8); s.press("R", "trigger"); s.press("L", "trigger"); s.frames(4)
    for i in range(1, 13): t = 0.5 * i / 12; s.at("R", [p[0] - 0.05 + 0.05 * math.cos(t), p[1], p[2] - 0.05 * math.sin(t)]); s.at("L", [p[0] - 0.05 - 0.05 * math.cos(t), p[1], p[2] + 0.05 * math.sin(t)]); s.frames(1)
    s.frames(6); s.release("L", "trigger"); s.release("R", "trigger"); t = 0.5 - 0.09; w = 12.8 * (math.cos(t) + math.sin(t))
    s.becomes([c[0] - w, c[1] - w, 0, c[0] + w, c[1] + w, 25.6], 0.4, "turned by 23 degrees"); s.undo(); s.becomes(a, 0.01, "the object after one undo")


def object_loss(s):
    """The controller drops out while it holds the object: it stays where it was last seen, once, also when the controller is back elsewhere."""
    a = s.selected(); p = s.room(middle(a)); s.controllers(); s.head(); s.at("R", p); s.frames(8); s.press("R", "trigger"); s.frames(4)
    for i in range(1, 13): s.at("R", [p[0] + 0.048 * i / 12, p[1], p[2]]); s.frames(1)
    s.frames(3); s.send("track", "R", 0); s.frames(40); s.at("R", (0.5, 1.7, 0.1)); s.send("track", "R", 1); s.frames(20); s.release("R", "trigger")
    s.becomes(shifted(a, 40, 0), 0.3, "the object after the loss"); s.undo(); s.becomes(a, 0.01, "the object after one undo")


def let_go(s):
    """How the last lifted object was let go: "in the air" or "on the bed", and how high (mm)."""
    m = re.findall(r"object let go: ([a-z ]+), (\S+) mm high", s.log()); return (m[-1][0], float(m[-1][1])) if m else None


def lift(s, put=lambda s, p, d: (s.at("R", p), s.aim("R", [a + b for a, b in zip(p, d)])), what="trigger"):
    """An object raised with the hand comes off the bed, stays in the air where it is let go, is taken there again, turned with the wrist, and stands on the bed when it is put down. A hand that rises only a little leaves it on the bed."""
    a, plate, p = s.selected(), s.plate(), s.room(middle(s.selected())); DOWN = [0, -0.3, -1.0]; s.head()
    def go(q, r, n=12, d=DOWN, e=None):
        for i in range(1, n + 1): put(s, [u + (v - u) * i / n for u, v in zip(q, r)], [u + (v - u) * i / n for u, v in zip(d, e or d)]); s.frames(1)
        s.frames(16)
    def take(q): put(s, q, DOWN); s.frames(20); s.press("R", what); s.frames(8)
    def drop(): s.release("R", what); time.sleep(0.8)
    name = "hand-" if what == "pinch" else ""
    n = s.log().count("object let go"); take(p); go(p, [p[0], p[1] + 0.02, p[2]]); check(s.selected() == a, "it left the bed with a hand that rose 2 cm"); drop(); near(s.selected(), a, 0.01, "after a hand that rose 2 cm"); check(s.log().count("object let go") == n, "it was let go off the bed")
    up = [p[0], p[1] + 0.12, p[2]]; over = [up[0] + 0.06, up[1], up[2]]; take(p); go(p, up, 24); go(up, over); s.shot(f"{s.out}/{s.headset}-{name}lifted.png", step=1); drop(); b = s.selected(); far = let_go(s)
    check(far and far[0] == "in the air" and 75 < far[1] < 95 and abs(b[2] - far[1]) < 0.1, f"it does not hang in the air: {far}, {b}"); near([b[0] - a[0], b[1] - a[1], *[b[i + 3] - b[i] for i in range(3)]], [60, 0, 25.6, 25.6, 25.6], 1.5, "its place and size in the air"); s.shot(f"{s.out}/{s.headset}-{name}hanging.png", step=1)
    q = s.room(middle(b)); take(q); drop(); near(s.selected(), b, 0.01, "a touch in the air")
    take(q); go(q, q, 24, DOWN, [0, -1.0, -0.54]); drop(); c = s.selected(); check(let_go(s)[0] == "in the air" and 34 < c[4] - c[1] < 36.3 and 34 < c[5] - c[2] < 36.3 and abs(c[3] - c[0] - 25.6) < 0.5, f"it did not turn with the wrist by about 45 degrees: {c}")
    q = s.room(middle(c)); take(q); low = [q[0] - 0.03, q[1] - 0.2, q[2]]; go(q, low, 24); drop(); d = s.selected(); check(let_go(s) == ("on the bed", 0.0) and abs(d[2]) < 0.01 and abs(d[0] - c[0] + 30) < 4, f"it does not stand on the bed: {let_go(s)}, {d}")
    near(s.settled(), plate, 0.0005, "the plate"); [s.undo() for _ in range(3)]; s.becomes(a, 0.01, "the object after three undos: one for each grab")


def lift_hand(s):
    """The same with a bare hand, thumb and index finger at the object."""
    s.bare(); lift(s, lambda s, p, d: s.send("pinch", "R", *map(float, p), *map(float, d)), "pinch"); s.controllers()


def lift_two_hands(s):
    """Both hands raise it, make it larger and turn it on its side in the air. Opening a tool puts it back on the bed, below where it hung."""
    a, plate = s.selected(), s.plate(); p = s.room(middle(a)); s.controllers(); s.head()
    def both(y, r, t): s.at("R", [p[0] + r * math.cos(t), p[1] + y + r * math.sin(t), p[2]]); s.at("L", [p[0] - r * math.cos(t), p[1] + y - r * math.sin(t), p[2]])
    def go(q, r, n=24):
        for i in range(1, n + 1): both(*[u + (v - u) * i / n for u, v in zip(q, r)]); s.frames(1)
        s.frames(16)
    r = 0.022; R = r * 2.1; both(0, r, 0); s.frames(20); s.press("R", "trigger"); s.press("L", "trigger"); s.frames(4); go((0, r, 0), (0.15, r, 0)); go((0.15, r, 0), (0.15, R, 0)); go((0.15, R, 0), (0.15, R, math.pi / 4))
    s.shot(f"{s.out}/{s.headset}-lifted-two.png", step=1); s.release("L", "trigger"); s.release("R", "trigger"); time.sleep(0.8); b = s.selected(); w = 25.6 * 2 * math.sqrt(2)
    check(let_go(s)[0] == "in the air" and b[2] > 60, f"it does not hang in the air: {b}"); near([b[3] - b[0], b[4] - b[1], b[5] - b[2]], [w, 51.2, w], 1.5, "twice the size, turned by 45 degrees")
    tool(s, "Cut"); s.wait(lambda: abs(s.selected()[2]) < 0.01, 5, "the object back on the bed for the tool"); c = s.selected(); near([c[0], c[1], c[5]], [b[0], b[1], b[5] - b[2]], 0.05, "below where it hung"); tool(s, "Cut")
    near(s.settled(), plate, 0.0005, "the plate"); s.undo(); s.becomes(a, 0.01, "the object after one undo")


def lift_ray(s):
    """From afar: a hand that rises lifts what its ray holds, the thumbstick brings it near. Beside the bed it keeps its place there, and that is where it goes back to."""
    a, plate = s.selected(), s.plate(); top = s.room([128, 128, 25.6]); s.controllers(); s.head(); h = [0.15, 1.55, -0.25]; way = [v - u for u, v in zip(h, top)]; stick = s.headset != "vr"
    def hold(at): s.at("R", at); s.aim("R", [u + v for u, v in zip(at, way)])
    hold(h); s.frames(8); s.press("R", "trigger"); s.frames(4)
    for i in range(1, 31): hold([h[0], h[1] + 0.2 * i / 30, h[2]]); s.frames(1)
    s.frames(16); s.release("R", "trigger"); time.sleep(0.8); b = s.selected(); check(let_go(s) and let_go(s)[0] == "in the air" and 60 < b[2] < 130, f"the hand that rose did not lift it: {let_go(s)}, {b}")
    if stick:
        t = s.room([(b[0] + b[3]) / 2, (b[1] + b[4]) / 2, b[5]]); s.at("R", h); s.aim("R", t); s.frames(8); s.press("R", "trigger"); s.frames(4); s.set("R", "sticky", -1); s.frames(60); s.set("R", "sticky", 0); s.frames(12); s.shot(f"{s.out}/{s.headset}-pole.png", step=1)
        s.aim("R", [h[0] + 1, h[1], h[2] + 0.2]); s.frames(30); s.shot(f"{s.out}/{s.headset}-beside.png", step=1); s.release("R", "trigger"); time.sleep(0.8); c = s.selected(); check(c[0] > 256, f"it is not beside the bed: {c}")
        s.controllers(); tool(s, "Cut"); s.wait(lambda: abs(s.selected()[2]) < 0.01, 5, "the object back on the bed"); d = s.selected(); near([(d[0] + d[3]) / 2, (d[1] + d[4]) / 2], [(b[0] + b[3]) / 2, (b[1] + b[4]) / 2], 1.0, "the place it had on the bed"); tool(s, "Cut"); s.undo()
    near(s.settled(), plate, 0.0005, "the plate"); s.undo(); s.becomes(a, 0.01, "the object after undoing it")


TOOL = {"Variable layer height": 0.5824, **{n: round(0.6123 + 0.02452 * i, 4) for i, n in enumerate(("Move", "Rotate", "Scale", "Lay on face", "Cut", "Mesh boolean", "Support painting", "Seam painting",
        "Fuzzy skin painting", "Color painting", "Texture displacement", "Text", "Measure", "Assemble", "Brim ears"))}, "Assembly view": 0.9855}


def tool(s, name):
    """A button of the toolbar; again closes the tool."""
    s.controllers(); s.face(); s.tap(TOOL[name], 0.138); s.head(); time.sleep(0.8)


def cut(s):
    """The plane is held where it is: it follows the hand, straightens, tilts, stays in the object, and cuts there. A hand beside it leaves it."""
    a = s.selected(); p = s.room(middle(a)); tool(s, "Cut")
    def plane(): m = re.findall(r"cut plane at (\S+) (\S+) (\S+), facing (\S+) (\S+) (\S+)", s.log()); return [float(v) for v in m[-1]] if m else None
    def lift(mm, tilt=0.0, x=0.0):
        s.at("R", [p[0] + x, p[1], p[2]]); s.aim("R", [p[0] + x, p[1], p[2] - 1]); s.frames(20); s.press("R", "trigger"); s.frames(6)
        for i in range(1, 13):
            k = i / 12; y = p[1] + mm * k / 1000; s.at("R", [p[0] + x, y, p[2]]); s.aim("R", [p[0] + x, y + math.tan(tilt) * k, p[2] - 1]); s.frames(1)
        s.frames(4); s.release("R", "trigger"); time.sleep(0.4)
    lift(20, x=0.09); check(plane() is None, f"a hand beside the plane moved it: {plane()}")
    lift(12, 0.035); q = plane(); check(q is not None, "the plane was not taken"); near(q, (128, 128, 12.8 + 8, 0, 0, 1), 1.0, "the plane 8 mm up, straight")
    check(q[3:] == [0, 0, 1], f"it is not straight: {q}"); s.shot(f"{s.out}/{s.headset}-cut.png", step=2); s.face(); s.panel_shot(f"{s.out}/{s.headset}-cut-panel.png", step=2)
    s.controllers(); s.tap(0.56, 0.69); s.head(); s.wait(lambda: s.selected() != a, 8, "the cut"); b = s.selected(); s.shot(f"{s.out}/{s.headset}-cut-done.png", step=2)
    s.undo(); s.becomes(a, 0.01, "the object after one undo")


def painted(s): m = re.findall(r"painted (\S+) mm2", s.log()); return [float(v) for v in m]


def tools_at(s):
    """The toolbar's buttons at the bed: name -> place in the room."""
    m = re.findall(r": tools (\d+)(.*)", s.log()); up = FLOOR.get(s.headset, 0); ends = [i for i, (n, _) in enumerate(m) if n == "0"]
    if not ends: return {}
    last = m[ends[-2] + 1 if len(ends) > 1 else 0:ends[-1] + 1]                      # a list ends with its line 0
    return {n: (float(x), float(y) + up, float(z)) for n, x, y, z in re.findall(r"; ([^;]+?) at (\S+) (\S+) (\S+?)(?=;|\s|$)", "".join(l.strip() for _, l in last))}


def toolbar(s):
    """The whole 3D toolbar stands at the bed's front edge, with undo and the open tool's options: each tool opens and closes there, by ray and by fingertip, and works on the object."""
    s.controllers(); s.face(); s.wait(lambda: len(tools_at(s)) >= 28, 5, "the toolbar at the bed"); at = tools_at(s); a = s.selected(); p = s.plate()
    want = ["Add", "Add plate", "Auto orient", "Arrange all objects", "Add instance", "Remove instance", "Split to objects", "Split to parts", "Variable layer height", "Undo", "Redo", "Assembly View", "Text shape", *[t for t in TOOL if t not in ("Text", "Variable layer height", "Assembly view")]]
    check(not (gone := [n for n in want if n not in at]), f"not at the bed: {gone}"); check(all(p[2] + 0.128 < q[2] < p[2] + 0.30 and p[1] - 0.15 < q[1] < p[1] - 0.02 for n, q in at.items() if n != "options"), f"not at its front edge: {at}")
    check(min(math.dist(at[m], at[n]) for m in at for n in at if m < n) > 0.018, "the buttons are too close to each other for a fingertip")
    def ray(name): q = tools_at(s)[name]; s.at("R", (q[0] + 0.03, q[1] + 0.2, q[2] + 0.2)); s.aim("R", q); s.frames(6); s.click("R"); s.frames(4)
    def touch(name):
        q = tools_at(s)[name]; d = (0.0, -0.77, -0.64)
        for k in (0.05, 0.03, 0.015, 0.004, -0.004, -0.006, 0.01, 0.03, 0.06): s.send("tip", "R", *[u - v * k for u, v in zip(q, d)], *d); s.frames(3)
        s.at("L", (-0.4, 1.0, 0.1))
    opened = lambda: "options" in tools_at(s)
    s.head(0, 1.6, 0, 0, -0.6); s.at("R", (0.2, 1.4, -0.1)); s.aim("R", at["Cut"]); s.frames(40); s.shot(f"{s.out}/{s.headset}-toolbar.png", step=1)
    for name in ("Move", "Rotate", "Scale", "Cut", "Mesh boolean", "Support painting", "Seam painting", "Fuzzy skin painting", "Color painting", "Measure", "Assemble", "Brim ears", "Variable layer height"):
        ray(name); s.wait(opened, 5, f"the options of {name} at the bed")
        if name == "Cut": s.frames(10); s.shot(f"{s.out}/{s.headset}-toolbar-cut.png", step=1)
        ray(name); s.wait(lambda: not opened(), 5, f"{name} closing")
    check(s.selected() == a, "opening tools changed the object"); near(s.settled(), p, 0.0005, "the bed meanwhile")
    ray("Add instance"); s.wait(lambda: s.selected() != a, 8, "one more copy"); ray("Undo"); s.becomes(a, 0.01, "the object after undo at the bed")
    if "hands" not in LACKS.get(s.headset, ()):
        s.bare(); touch("Cut"); s.wait(opened, 5, "the options after a touch"); s.shot(f"{s.out}/{s.headset}-toolbar-touch.png", step=1); touch("Cut"); s.wait(lambda: not opened(), 5, "Cut closing by a touch"); s.controllers()
    s.head(); near(s.settled(), p, 0.0005, "the bed after touching its toolbar")


def toolbar_work(s):
    """The buttons that work on objects, pressed at the bed: copies, arrange, split. What cannot be split says so there, and is answered there."""
    s.controllers(); s.head(0, 1.6, 0, 0, -0.6); s.frames(10); a = s.selected(); size = lambda i: s.selected()[i + 3] - s.selected()[i]
    def ray(name): q = tools_at(s)[name]; s.at("R", (q[0] + 0.03, q[1] + 0.2, q[2] + 0.2)); s.aim("R", q); s.frames(6); s.click("R"); s.frames(4); time.sleep(1)
    def press(name):
        """A button of the dialog that stands at the bed: the last window, a cut-out from the middle of the panel."""
        s.wait(lambda: "dialog" in tools_at(s), 5, "a dialog at the bed"); x, y = s.find(name); w = s.windows()[-1]["px"]; q = s.window(0.5 + (x - 0.5) * 2560 / w[0], 0.5 + (y - 0.5) * 1600 / w[1], -1)
        s.at("R", (q[0] + 0.03, q[1] + 0.2, q[2] + 0.2)); s.aim("R", q); s.frames(6); s.click("R"); s.frames(4)
    ray("Add instance"); s.wait(lambda: abs(size(0) - 52.2) < 0.1, 5, "two copies"); two = s.selected(); ray("Arrange all objects"); press("Arrange"); s.wait(lambda: s.selected() != two and abs(size(1) - 53.2) < 1, 8, "both copies arranged")
    ray("Remove instance"); s.wait(lambda: abs(size(0) - 25.6) < 0.1 and size(1) < 26, 5, "one copy less")
    for _ in range(3): ray("Undo")
    s.becomes(a, 0.01, "the object after three undos")
    ray("Split to objects"); s.wait(lambda: "dialog" in tools_at(s), 5, "the message that a cube has only one part"); s.frames(10); s.shot(f"{s.out}/{s.headset}-toolbar-message.png", step=1)
    press("OK"); s.wait(lambda: "dialog" not in tools_at(s), 5, "the message closing with its OK at the bed")
    check(s.selected() == a, "the message changed the object")


def paint(s, put=lambda s, p: s.at("R", p), what="trigger"):
    """The brush at the hand: a quick stroke over the top is one band without gaps, one undo takes it away. Nothing is painted from 40 mm above."""
    a = s.selected(); top = middle(a); top[2] = a[5]; tool(s, "Support painting"); n = len(painted(s))
    if what == "pinch": s.bare()
    def stroke(x0, x1, y, up, steps):
        put(s, s.room([x0, y, top[2] + up])); s.frames(20); s.press("R", what); s.frames(3)
        for i in range(1, steps + 1): put(s, s.room([x0 + (x1 - x0) * i / steps, y, top[2] + up])); s.frames(1)
        s.frames(3); s.release("R", what); s.frames(4)
    stroke(top[0] - 9, top[0] + 9, top[1], 2, 3); s.wait(lambda: len(painted(s)) > n, 8, "a stroke"); band = painted(s)[-1]
    check(abs(band - (18 * 2 + math.pi)) < 5, f"the band is {band} mm2, not {18 * 2 + math.pi:.0f}"); check(s.selected() == a, "painting moved the object")
    s.shot(f"{s.out}/{s.headset}-paint{'-hand' if what == 'pinch' else ''}.png", step=1)
    s.undo(); time.sleep(0.5); tool(s, "Support painting"); s.becomes(a, 0.01, "the object")


def paint_ray(s):
    """By ray, over an edge: one line 2 mm wide from the top down the front, whatever the angle it is seen from."""
    a = s.selected(); tool(s, "Support painting"); n = len(painted(s)); s.head(0, 1.38, -0.42, 0, -0.75); s.at("R", (0.25, 1.4, -0.4))
    way = [s.room([128 + x, 128 + y, z]) for x, y, z in ((-9, 5, 25.6), (9, 5, 25.6), (9, -12.8, 25.6), (9, -12.8, 8), (-9, -12.8, 8))]
    s.aim("R", way[0]); s.frames(6); s.press("R", "trigger"); s.frames(3)
    for p, q in zip(way, way[1:]):
        for i in range(1, 5): s.aim("R", [u + (v - u) * i / 4 for u, v in zip(p, q)]); s.frames(1)
    s.frames(3); s.release("R", "trigger"); s.wait(lambda: len(painted(s)) > n, 8, "a stroke"); s.shot(f"{s.out}/{s.headset}-paint-ray.png", step=1)
    near(painted(s)[-1:], (2 * (18 + 17.8 + 17.6 + 18),), 8, "the painted line, mm2"); s.undo(); time.sleep(0.5); tool(s, "Support painting"); s.becomes(a, 0.01, "the object")


def paint_hand(s):
    """The same with bare hands, thumb and index finger as the brush."""
    s.bare(); paint(s, lambda s, p: s.send("pinch", "R", *map(float, p), 0.0, -0.3, -1.0), "pinch"); s.controllers()


def look(s): s.head(0, 1.38, -0.42, 0, -0.75); s.at("R", (0.25, 1.4, -0.4)); s.frames(3)       # close to the object, the hand beside the plate
def tap_at(s, p): s.aim("R", s.room(p)); s.frames(6); s.click("R"); time.sleep(0.5)


def ray_drag(s, *way, rest=0):
    s.aim("R", s.room(way[0])); s.frames(6); s.press("R", "trigger"); s.frames(3); time.sleep(rest)
    for p, q in zip(way, way[1:]):
        for i in range(1, 9): s.aim("R", s.room([u + (v - u) * i / 8 for u, v in zip(p, q)])); s.frames(1)
    s.frames(4); s.release("R", "trigger"); time.sleep(0.5)


def handles(s):
    """The desktop's handles by ray: an arrow moves along its own axis only, the ring turns in steps, the top handle makes it lower, a face goes onto the plate."""
    a = s.selected(); c = middle(a)
    tool(s, "Move"); look(s); ray_drag(s, (150, 128, 12.8), (170, 128, 12.8)); b = s.selected(); near(b, shifted(a, b[0] - a[0], 0), 0.011, "moved off its axis")
    check(17 < b[0] - a[0] < 23, f"the arrow was dragged 20 mm, the object went {b[0] - a[0]:.1f}")
    ray_drag(s, (150 + b[0] - a[0], 128, 12.8), rest=1); check(s.selected() == b, f"a rest on the arrow moved the object or opened the menu: {s.selected()}")          # and it is no step to undo
    s.undo(); s.becomes(a, 0.01, "the object after one undo"); tool(s, "Rotate"); look(s)
    k = 31.2 * math.sqrt(0.5); ray_drag(s, (159.2, 128, 12.8), (128 + 28.8, 128 + 11.9, 12.8), (128 + k, 128 + k, 12.8), rest=1); w = 12.8 * math.sqrt(2)          # a rest before it turns is no long press
    s.becomes([c[0] - w, c[1] - w, 0, c[0] + w, c[1] + w, 25.6], 0.05, "turned by 45 degrees"); s.undo(); s.becomes(a, 0.01, "the object after one undo")
    tool(s, "Scale"); look(s); ray_drag(s, (128, 128, 25.6), (128, 128, 15.6), rest=1); b = s.selected(); check(b[:5] == a[:5] and 12 < b[5] < 19, f"the top handle: {b}"); tool(s, "Lay on face"); look(s)
    tap_at(s, (128, 115.2, b[5] / 2)); w = b[5] / 2; s.becomes([c[0] - 12.8, c[1] - w, 0, c[0] + 12.8, c[1] + w, 25.6], 0.05, "its front on the plate"); s.undo(); s.becomes(b, 0.05, "not laid down")
    s.undo(); s.becomes(a, 0.01, "the object at the start")


def connectors(s):
    """Connectors are put where the ray meets the cut, also close together; then the cut makes the two halves."""
    a = s.selected(); tool(s, "Cut"); s.controllers(); s.face(); s.tap(0.348, 0.69); time.sleep(0.4); s.tap(0.37, 0.443); time.sleep(0.8); look(s)       # Reset: the plane in the middle
    for p in ((122, 122, 12.8), (134, 134, 12.8)): tap_at(s, p)
    s.wait(lambda: re.findall(r"connectors: (\d+)", s.log())[-1:] == ["2"], 5, "two connectors"); s.shot(f"{s.out}/{s.headset}-connectors.png", step=1)
    s.controllers(); s.face(); s.tap(0.48, 0.672); time.sleep(0.6); s.tap(0.56, 0.69); s.head(); s.wait(lambda: s.selected() != a, 8, "the cut")
    for i in range(6):                                                                       # each connector and the cut are steps of their own
        s.undo(); time.sleep(0.4)
        if s.selected() == a and i > 1: break
    s.becomes(a, 0.01, "the object after undoing")


def layers(s):
    """Layer heights are changed on the object, at the height the ray or the hand is at."""
    a = s.selected(); tool(s, "Variable layer height"); look(s)
    def done(): return re.findall(r"layer heights changed at (\S+) mm", s.log())
    s.aim("R", s.room((128, 115.2, 10))); s.frames(6); s.press("R", "trigger"); time.sleep(0.8); s.release("R", "trigger"); s.wait(lambda: len(done()) == 1, 5, "a change by ray")
    s.shot(f"{s.out}/{s.headset}-layers.png", step=1); check(abs(float(done()[0]) - 10) < 1, f"it was held at 10 mm, not {done()[0]}")
    s.at("R", s.room((128, 128, 18))); s.frames(20); s.press("R", "trigger"); time.sleep(0.4); s.release("R", "trigger"); s.wait(lambda: len(done()) == 2, 5, "a change by hand")
    check(abs(float(done()[1]) - 18) < 0.5, f"it was held at 18 mm, not {done()[1]}"); check(s.selected() == a, "the object moved"); s.undo(); s.undo(); tool(s, "Variable layer height")


def measure(s):
    """Two edges are picked, their distance stands in the room."""
    tool(s, "Measure"); look(s); tap_at(s, (128, 115.4, 25.6)); tap_at(s, (128, 140.5, 25.6))
    s.wait(lambda: "labels: 25.600 mm" in s.log(), 5, "the distance in the room"); s.shot(f"{s.out}/{s.headset}-measure.png", step=1); tool(s, "Measure")


def text(s):
    """Text on the object, slid over its top by ray."""
    a = s.selected(); s.controllers(); s.face(); s.tap(TOOL["Text"], 0.138); s.wait(lambda: s.selected() not in (a, [0.0] * 6), 10, "the text"); time.sleep(1); b = s.selected(); look(s); c = middle(b)
    ray_drag(s, (c[0] - 1.5, c[1], b[5]), (c[0] - 1.5, c[1] + 6, b[5])); d = s.selected(); s.shot(f"{s.out}/{s.headset}-text.png", step=1)
    check(abs(d[1] - b[1] - 6) < 1.5 and abs(d[0] - b[0]) < 1.5 and abs(d[5] - b[5]) < 0.05, f"the text did not follow the ray: {b} -> {d}"); s.undo(); s.undo(); s.head()
    if not any(s.selected()): tap_at(s, (128, 128, 25.6))
    s.becomes(a, 0.01, "the object without text")
    tabs(s); time.sleep(1.5); s.becomes(a, 0.01, "no new text after a look at the Preview")            # with the tool still open


def brushes(s):
    """The other painting tools with the same brush: each marks the object where the ray goes, one undo takes it away."""
    a = s.selected(); s.head(0, 1.38, -0.42, 0, -0.75)
    for name in ("Seam painting", "Fuzzy skin painting", "Color painting", "Texture displacement"):
        tool(s, name); time.sleep(0.7); look(s); n = len(painted(s)); ray_drag(s, (120, 128, 25.6), (136, 128, 25.6)); s.wait(lambda: len(painted(s)) > n, 8, f"a {name} stroke")
        time.sleep(0.8); s.shot(f"{s.out}/{s.headset}-{name.split()[0].lower()}.png", step=1); print(f"     {name}: {painted(s)[-1]} mm2"); check(5 < painted(s)[-1] < 90, f"{name}: a 16 mm stroke painted {painted(s)[-1]} mm2")
        s.undo(); time.sleep(0.4); tool(s, name); s.becomes(a, 0.01, "the object")


def drag_panel(s, p, q):
    """The finger along the window, and still before it lifts: a list then stays where it was brought to."""
    s.aim("R", s.window(*p)); s.frames(4); s.press("R", "trigger")
    for i in range(1, 16): s.aim("R", s.window(p[0] + (q[0] - p[0]) * i / 15, p[1] + (q[1] - p[1]) * i / 15)); s.frames(1)
    s.frames(20); s.release("R", "trigger"); time.sleep(0.5)


def boolean(s):
    """Two parts, picked in the room, one taken from the other; three undos and the object is as before."""
    a = s.selected(); s.controllers(); look(s); s.aim("R", s.room((128, 128, 25.6))); s.frames(6); button = {"quest3s": "b/click", "blend": "secondary/click"}.get(s.headset)
    box = (0.2, 0.05, 0.38, 0.95); s.face(); s.at("R", (0.25, 1.4, -0.4)); s.aim("R", s.room((128, 128, 25.6))); before = s.picture_of(box); s.press("R", "trigger"); time.sleep(1.2); s.release("R", "trigger"); time.sleep(0.6)
    opened = s.changed(before, box) > 0.1; check(opened == (not button), f"a press resting on the object {'opens' if opened else 'does not open'} its menu")      # only where no button does it
    if button: s.click("R", button); time.sleep(0.8)
    s.face()
    drag_panel(s, (0.29, 0.93), (0.29, 0.33)); s.panel_shot(f"{s.out}/{s.headset}-object-menu.png", step=2); time.sleep(0.5); s.choose("Add Part", "Sphere"); s.wait(lambda: s.selected()[0] == a[3], 8, "a ball beside the cube"); ball = s.selected(); time.sleep(0.6); s.tap(0.8, 0.8); time.sleep(0.4);      # (Orca may tell that it now shows the object's settings)
    s.controllers(); look(s)
    tap_at(s, (118, 118, 25.6)); s.becomes(a[:3] + ball[3:], 0.05, "the whole object"); tool(s, "Mesh boolean"); s.controllers(); s.face(); s.tap(0.47, 0.22); time.sleep(0.4)
    look(s); tap_at(s, (120, 120, 25.6)); tap_at(s, (middle(ball)[0], 128, ball[5] - 0.1)); s.shot(f"{s.out}/{s.headset}-boolean.png", step=1)
    s.controllers(); s.face(); s.tap(0.334, 0.373); time.sleep(0.4); s.tap(0.358, 0.425); s.becomes(a, 0.05, "the cube without the ball"); tool(s, "Mesh boolean")
    s.undo(); s.becomes(a[:3] + ball[3:], 0.05, "both parts after one undo"); s.undo(); time.sleep(0.5); s.head(); look(s)
    if not any(s.selected()): tap_at(s, (120, 120, 25.6))
    s.becomes(a, 0.05, "the cube alone")


def assembly(s):
    """The assembly view stands in the room without its bed. What is moved there stays where it was on the plate."""
    a = s.selected(); s.controllers(); s.face(); s.tap(TOOL["Assembly view"], 0.138); time.sleep(1); look(s); ray_drag(s, (128, 128, 25.6), (160, 128, 25.6)); b = s.selected(); s.shot(f"{s.out}/{s.headset}-assembly.png", step=1)
    check(b[0] - a[0] > 15 and b[2] == a[2], f"dragging in the assembly view did not move it: {b}"); s.controllers(); s.face(); s.tap(0.375, 0.138); time.sleep(0.8); look(s)
    if not any(s.selected()): tap_at(s, (128, 128, 25.6))
    s.becomes(a, 0.01, "the object's place on the plate"); s.undo(); time.sleep(0.4)
    if not any(s.selected()): look(s); tap_at(s, (128, 128, 25.6))
    s.becomes(a, 0.01, "the object after undo"); s.controllers(); s.face()


def section(s):
    """The section view opens the object in the room too, along the line of sight, and changes nothing."""
    a = s.selected(); s.controllers(); look(s); pic = lambda: s.shot(f"{s.out}/{s.headset}-section.png", step=1); pic()
    before = open(f"{s.out}/{s.headset}-section.png", "rb").read(); s.controllers(); s.face(); s.tap(0.44, 0.835); time.sleep(0.6); s.tap(0.59, 0.753); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-section-panel.png", step=2)
    look(s); pic(); check(open(f"{s.out}/{s.headset}-section.png", "rb").read() != before, "nothing changed"); s.controllers(); s.face()
    def menu(): p = s.picture_of((0.44, 0.73, 0.9, 0.78)); return sum(v > 225 for v in p) > len(p) / 2
    check(menu(), "the section's menu closed by itself"); s.tap(0.889, 0.753); time.sleep(0.4); s.tap(0.44, 0.835); time.sleep(0.5); s.becomes(a, 0.01, "the object")
    check(not menu() and not s.green((0.42, 0.81, 0.46, 0.86), least=20), "the section view is still on")


NUMBERS = (0.33, 5.5, 4, {**{c: (i + 0.5, 0) for i, c in enumerate("789")}, **{c: (i + 0.5, 1) for i, c in enumerate("456-")}, **{c: (i + 0.5, 2) for i, c in enumerate("123%")}, "0": (0.5, 3), ".": (1.5, 3), "CLEAR": (4.9, 0), "BACK": (3.6, 0), "OK": (4.5, 3), "HIDE": (4.7, 2)})
LETTERS = (0.62, 11.5, 5, {**{c: (i + 0.5, 0) for i, c in enumerate("1234567890")}, **{c: (i + 0.5, 1) for i, c in enumerate("qwertyuiop")}, **{c: (i + 1, 2) for i, c in enumerate("asdfghjkl")}, **{c: (i + 2, 3) for i, c in enumerate("zxcvbnm,.-")}, "SHIFT": (0.7, 3), "OK": (10.5, 2), "CLEAR": (10.7, 1), "BACK": (10.7, 0), "HIDE": (10.5, 4)})


def key_place(s, keys, name):
    """Where a key of the app's keyboard is in the room (native/ar/keyboard.h; the pose is drawKeyboard's)."""
    w, columns, rows, at = keys; h = w * rows / columns; x, y = at[name]; a = -0.7; panel = s.windows()[0]
    u, v = (x / columns - 0.5) * w, (0.5 - (y + 0.5) / rows) * h
    p = [u, -panel["size"][1] / 2 - 0.05 - h * 0.35 + v * math.cos(a), 0.18 + v * math.sin(a)]; return [i + j for i, j in zip(panel["pos"], rotate(panel["rot"], p))]


def type_keys(s, keys, names, what="trigger"):
    for n in names: s.aim("R", key_place(s, keys, n)); s.frames(3); s.click("R", what)


def keyboard(s):
    """A field of the window takes typing: numbers with the number pad, by ray and with a fingertip. It goes when the field is done with."""
    a = s.selected(); tool(s, "Move"); s.controllers(); s.face(); s.tap(0.43, 0.272); s.wait(lambda: "keyboard for numbers" in s.log(), 5, "the keyboard"); s.at("R", (0.2, 1.5, -0.4)); s.head(0, 1.6, -0.2)
    s.frames(4); s.shot(f"{s.out}/{s.headset}-keyboard.png", step=1); type_keys(s, NUMBERS, ["CLEAR", "1", "4", "8", "8", "BACK", ".", "5"]); type_keys(s, NUMBERS, ["OK"])
    s.wait(lambda: "keyboard away" in s.log(), 5, "the keyboard going away"); s.becomes(shifted(a, 20.5, 0), 0.01, "the object at the typed place"); s.undo(); s.becomes(a, 0.01, "the object after one undo")
    tool(s, "Move")


def typing(s):
    """Words, with bare fingertips: the text on the object is written anew. A finger over a key does not press it."""
    a = s.selected(); s.controllers(); s.face(); s.tap(TOOL["Text"], 0.138); s.wait(lambda: s.selected() not in (a, [0.0] * 6), 10, "the text"); time.sleep(1); b = s.selected()
    s.tap(0.45, 0.235); s.wait(lambda: "keyboard for text" in s.log(), 5, "the keyboard"); s.head(0, 1.6, -0.35); s.bare(); n = s.windows()[0]["rot"]
    def poke(name, deep=True):
        w, columns, rows, at = LETTERS; p = key_place(s, LETTERS, name); out = rotate(n, (0, math.sin(0.7), math.cos(0.7)))
        for d in (0.045, 0.02, 0.012) + ((-0.004,) if deep else ()) + (0.02, 0.045): s.send("tip", "R", *[i + j * d for i, j in zip(p, out)], *[-j for j in out]); s.frames(2)
    typed = lambda: len(re.findall("typed ", s.log())); k = typed(); poke("a", False); check(typed() == k, "a finger over a key typed"); s.shot(f"{s.out}/{s.headset}-typing.png", step=1)
    poke("CLEAR"); poke("SHIFT"); [poke(c) for c in "hi"]; s.wait(lambda: typed() == k + 3, 5, f"three keys, there were {typed() - k}")
    s.wait(lambda: 3 < s.selected()[3] - s.selected()[0] < 15, 8, f"a short text, it is {s.selected()}"); poke("HIDE"); s.wait(lambda: "keyboard away" in s.log()[s.log().rfind("keyboard for text"):], 5, "the keyboard going away")
    s.controllers(); s.face(); s.tap(0.607, 0.811); time.sleep(0.4)          # Done
    for i in range(8):
        s.undo(); time.sleep(0.3)
        if s.selected() == a or not any(s.selected()): break
    look(s)
    if not any(s.selected()): tap_at(s, (128, 128, 25.6))
    s.becomes(a, 0.01, "the object without text")


VIEW = (0.33, 0.2, 0.98, 0.72)            # the 3D view in the panel, clear of its buttons


def edit(s, what):
    """The window's Edit menu."""
    y = {"undo": 0.041, "copy": 0.222, "paste": 0.283, "delete": 0.343, "delete all": 0.402, "clone": 0.463, "select all": 0.585}[what]
    s.controllers(); s.face(); s.tap(0.075, 0.027); time.sleep(0.7); s.tap(0.03, 0.042); time.sleep(0.7); s.tap(0.19, y); time.sleep(0.8)


def everything(s): edit(s, "select all"); return s.selected()


def size(b): return [round(b[k + 3] - b[k], 2) for k in range(3)]


def shortcuts(s):
    """A real keyboard: Delete removes the selected object, Ctrl+Z brings it back, Esc deselects; in a field the keys type."""
    s.controllers(); s.face(); a = s.selected(); key = lambda *k: (s.adb("shell", "input", "keycombination" if len(k) > 1 else "keyevent", *k), time.sleep(0.5))
    key("KEYCODE_FORWARD_DEL"); s.wait(lambda: not any(s.selected()), 5, "the deleted object"); key("KEYCODE_CTRL_LEFT", "KEYCODE_Z"); s.wait(lambda: any(s.selected()) or s.log().count("selected from") > 1, 5, "the object back")
    if not any(s.selected()): look(s); tap_at(s, (128, 128, 25.6)); s.controllers(); s.face()
    s.becomes(a, 0.01, "the object after Ctrl+Z"); key("KEYCODE_ESCAPE"); s.wait(lambda: not any(s.selected()), 5, "nothing selected after Esc"); look(s); tap_at(s, (128, 128, 25.6)); s.becomes(a, 0.01, "the object selected again"); s.controllers(); s.face()


def objects(s):
    """Clone, copy, paste and delete from the window show on the plate in the room, and are undone."""
    a = everything(s); edit(s, "clone"); s.panel_shot(f"{s.out}/{s.headset}-clone.png", step=2); s.tap(0.68, 0.613); time.sleep(1.5)
    b = size(everything(s)); check(abs(min(b[:2]) - 25.6) < 0.01 and 51 < max(b[:2]) < 70, f"two cubes side by side: {b}"); look(s); s.shot(f"{s.out}/{s.headset}-clone-room.png", step=2)
    s.undo(); s.undo(); near(everything(s), a, 0.01, "after undoing the clone and its arranging")          # two steps on the desktop too
    edit(s, "copy"); edit(s, "paste"); time.sleep(0.5); b = size(everything(s)); check(max(b[:2]) > 26, f"a pasted cube beside the first: {b}")
    s.undo(); near(everything(s), a, 0.01, "after undoing the paste")
    edit(s, "delete"); check(everything(s)[5] == 0, f"the cube is still there: {s.selected()}"); s.undo(); near(everything(s), a, 0.01, "after undoing the deletion")


def plate_button(s, k, plate=0):
    """The small buttons beside a plate, by ray: 0 remove, 1 orient, 2 arrange, 3 lock, 4 settings, 5 to the front (Viewport.cpp, for a bed of 256 mm)."""
    look(s); tap_at(s, (270 + 307.2 * plate, 241.9 - 26.88 * k, 0)); time.sleep(0.8)


def plates(s):
    """A second plate stands in front of the wearer, the first beside it. The buttons beside them work by ray. A removed plate leaves its objects, as on the desktop."""
    a = everything(s); s.controllers(); s.face(); s.tap(0.383, 0.138); time.sleep(1.5); look(s); s.shot(f"{s.out}/{s.headset}-plates.png", step=2); check(everything(s)[5] == 0, "the new plate is not empty")
    plate_button(s, 0, -1); look(s); s.shot(f"{s.out}/{s.headset}-plates-removed.png", step=2); check(everything(s)[5] == 0, "the cube is on the plate that is left")
    look(s); tap_at(s, (128 + 307.2, 128, 25.6)); s.becomes(shifted(a, 307.2, 0), 0.01, "the cube beside the plate that is left")
    s.undo(); s.undo(); near(everything(s), a, 0.01, "the cube after undoing both")


def object_menu(s, p):
    """The menu of what the ray meets there: the second button, or a press that rests where the controller has none."""
    if s.headset == "vr": return rest_on(s, p)
    s.controllers(); s.head(); s.at("R", (0.2, 1.5, -0.3)); s.aim("R", s.room(p)); s.frames(6); s.click("R", CONTEXT.get(s.headset, "b/click")); time.sleep(0.8)


def plate_menu(s):
    """A press that rests on the empty plate opens the plate's own menu: everything on it at once. Arranging has the desktop's options."""
    a = everything(s); menu = lambda *what: (tap_away(s), rest_on(s, (40, 40, 0)), s.choose(*what), time.sleep(0.8)); shot = lambda n: s.panel_shot(f"{s.out}/{s.headset}-{n}.png", step=2)
    menu(); shot("plate-menu"); s.choose("Select All"); s.becomes(a, 0.01, "all of the plate selected")
    s.choose("#instance_add"); s.wait(lambda: max(size(everything(s))[:2]) > 26, 5, "two copies"); two = size(everything(s))
    def gap(b): return round(max(size(b)[:2]) - 51.2, 1)
    s.choose("#toolbar_arrange"); shot("arrange"); s.choose("Reset", "Arrange"); time.sleep(1.5); b = everything(s); near([gap(b)], [2], 0.7, f"the desktop's own distance between two objects: {b}")
    menu("Arrange"); time.sleep(0.8); near(size(everything(s)), size(b), 0.01, "arranged once more, with the same options"); menu("Delete All"); check(everything(s)[5] == 0, "something is left on the plate"); s.undo(); near(size(everything(s)), size(b), 0.01, "both back after one undo")
    [s.undo() for _ in range(3)]; near(everything(s), a, 0.01, "one cube after three more"); check(two[2] == 25.6, "the copies' height")


def tap_away(s):
    """Nothing selected."""
    look(s); tap_at(s, (20, 236, 0)); s.controllers()


def names(s):
    """An object gets another name; the list finds it by a part of the name, and shows only that."""
    object_menu(s, middle(s.selected())[:2] + [25.6]); s.choose("Rename"); s.panel_shot(f"{s.out}/{s.headset}-rename.png", step=2); typed(s, s.find("Cube"), LETTERS, "tower"); s.choose("OK"); time.sleep(0.5)
    tower = lambda: [t[4] for t in s.texts() if "tower" in t[4].lower()]; check(tower(), "it is not called tower")
    s.choose("Objects"); s.wait(lambda: s.has("Plate 1"), 5, "the list"); typed(s, s.find("Search*"), LETTERS, "ow"); check(not s.has("Plate 1") and tower(), "the search does not show just the object"); s.panel_shot(f"{s.out}/{s.headset}-search.png", step=2)
    typed(s, s.find("ow"), LETTERS, "xx"); check(s.has("No results"), "found something that is not there"); typed(s, s.find("owxx"), LETTERS, ["BACK"] * 4); s.choose("Global"); s.undo(); check(not tower(), f"the name after undo: {tower()}")


ON_PLATE = "Statistics of All Plates"


def all_plates(s):
    """Two plates, both sliced: their statistics together."""
    a = everything(s); s.choose("#toolbar_add_plate"); time.sleep(1.2); rest_on(s, (60, 60, 0)); s.choose("Add Primitive", "Cube"); s.wait(lambda: s.selected()[5] > 0, 8, "the second cube"); n = s.log().count("a print of")
    s.controllers(); s.face(); s.tap(*s.find("#sidebutton_dropdown", 0)); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-slice-menu.png", step=2); k = s.log().count("slicing ended"); s.choose("Slice all"); time.sleep(3); check(s.has("Slice all") and s.has("Prepare") and s.log().count("slicing ended") == k and not s.has(ON_PLATE), "choosing it sliced already"); s.choose("Slice all"); s.wait(lambda: s.has(ON_PLATE), 90, "the button for all plates"); check(s.log().count("a print of") > n, "nothing was sliced")
    s.choose(ON_PLATE); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-all-plates.png", step=2); check(s.has("Total cost:") and s.has("*13.17g"), "two cubes of 6.58 g together"); s.choose("OK", "Prepare"); s.tap(*s.find("#sidebutton_dropdown", 0)); time.sleep(0.5); s.choose("Slice plate"); time.sleep(0.5); check(s.has("Slice plate") and not s.has("Slice all"), "back to one plate")
    s.undo(); s.undo(); near(everything(s), a, 0.01, "one plate again")


def compare(s):
    """Two process presets side by side: only what differs."""
    s.choose("#compare"); time.sleep(1); s.panel_shot(f"{s.out}/{s.headset}-compare.png", step=2); left = [t[0] for t in s.texts() if t[4] in ("0.2", "0.08")]
    check(s.has("Quality: Layer height") and s.has("0.08") and not s.has("Quality: Seam position") and left, "the two layer heights"); s.choose("OK"); check(not s.has("Compare presets"), "it stays open")


def transfer(s):
    """A setting ticked in the comparison goes into the preset on the right, which is then the chosen one, changed and not saved."""
    s.choose("#compare"); time.sleep(1); y = s.find("Quality: Layer height")[1]; s.tap(*min(((((t[0] + t[2]) / 2, (t[1] + t[3]) / 2)) for t in s.texts() if t[4] == "#check_off" and t[0] > 0.3), key=lambda q: abs(q[1] - y))); time.sleep(0.5)
    s.panel_shot(f"{s.out}/{s.headset}-transfer.png", step=2); check(s.has("Transfer") and s.has("Cancel") and not s.has("OK"), "nothing to transfer with"); s.choose("Transfer"); time.sleep(1.2)
    check(any(t[4] == "* 0.08mm Extra Fine" for t in s.texts()) and s.has("0.2") and not s.has("0.08"), f"not transferred: {[t[4] for t in s.texts() if 'mm' in t[4]]}"); s.panel_shot(f"{s.out}/{s.headset}-transferred.png", step=2)
    s.choose("#undo"); time.sleep(0.6); check(s.has("0.08") and s.has("0.08mm Extra Fine"), "the preset itself was changed"); s.choose("0.08mm Extra Fine", "0.20mm Standard"); time.sleep(1); check(s.has("0.20mm Standard") and not s.has("0.08"), "back to the first one")


def frame(s):
    """With "Select multiple objects" on, a pull over the empty bed draws a frame: what it touches is added to the selection. Without it nothing happens."""
    a = everything(s); rest_on(s, (60, 60, 0)); s.choose("Add Primitive", "Cylinder"); s.wait(lambda: s.selected()[5] > 0 and s.selected() != a, 8, "the cylinder"); s.controllers(); s.face(); s.choose("#toolbar_arrange", "Arrange"); time.sleep(2); b = everything(s)
    clear = lambda: (look(s), tap_at(s, (40, 40, 0))); ends = [(b[0] - 12, b[1] - 12, 0), (b[3] + 12, b[4] + 12, 0)]; clear(); check(s.selected()[5] == 0, f"still selected: {s.selected()}")
    p = s.plate(); ray_drag(s, *ends); check(s.selected()[5] == 0 and 'a frame {"min"' not in s.log(), "a frame without the switch"); s.controllers(); s.face(); s.choose("#check_off"); look(s)
    s.aim("R", s.room(ends[0])); s.frames(6); s.press("R", "trigger"); s.frames(3)
    for i in range(1, 9): s.aim("R", s.room([u + (v - u) * i / 8 for u, v in zip(*ends)])); s.frames(1)
    s.shot(f"{s.out}/{s.headset}-frame.png", step=1); s.release("R", "trigger"); s.wait(lambda: s.selected()[5] > 0, 5, "the frame's selection"); near(s.selected(), b, 0.01, "both objects")
    wide = 0 if b[3] - b[0] > b[4] - b[1] else 1; far = [b[3] + 12, b[4] + 12, 0]; far[wide] = b[wide] + 8; s.controllers(); s.face(); s.choose("#check_on"); clear(); s.controllers(); s.face(); s.choose("#check_off"); look(s)
    ray_drag(s, ends[0], tuple(far)); s.wait(lambda: s.selected()[5] > 0, 5, "the smaller frame's selection"); c = s.selected(); check(c[3 + wide] - c[wide] < 27, f"it only touched one of them: {c}"); near(s.settled(), p, 0.0005, "the bed meanwhile")
    if "hands" not in LACKS.get(s.headset, ()):                      # the same with a bare hand; its place follows from the head, so from a step back: close up it would be at the bed
        s.controllers(); s.face(); s.choose("#check_on"); clear(); s.controllers(); s.face(); s.choose("#check_off"); s.bare(); s.head(); s.at("L", (-0.5, 1.0, 0.1))
        point = lambda q: s.aim("R", s.room(q)); point(ends[0]); s.frames(20); s.press("R", "pinch")                                        # (a press that rests 0.7 s would open the menu)
        for i in range(3, 13): point([u + (v - u) * i / 12 for u, v in zip(*ends)]); s.frames(2)
        s.frames(20); s.release("R", "pinch"); s.wait(lambda: s.selected()[5] > 0, 5, "the frame of a bare hand"); near(s.selected(), b, 0.01, "both objects, by hand"); near(s.settled(), p, 0.0005, "the bed, by hand")
    s.controllers(); s.face(); s.choose("#check_on"); s.start(); cube(s)


def unframe(s):
    """"Deselect" beside "Select multiple objects": the frame, drawn in red, takes objects out of the selection. In the window's own view a drag beside the objects frames too."""
    a = everything(s); rest_on(s, (60, 60, 0)); s.choose("Add Primitive", "Cylinder"); s.wait(lambda: s.selected()[5] > 0 and s.selected() != a, 8, "the cylinder"); s.controllers(); s.face(); s.choose("#toolbar_arrange", "Arrange"); time.sleep(2); b = everything(s)
    s.choose("#check_off", "Deselect"); wide = 0 if b[3] - b[0] > b[4] - b[1] else 1; far = [b[3] + 12, b[4] + 12, 0]; far[wide] = b[wide] + 8; look(s)
    ray_drag(s, (b[0] - 12, b[1] - 12, 0), tuple(far)); s.wait(lambda: s.selected() != b, 5, "one object taken out"); c = s.selected(); check(c[5] > 0 and c[wide] > b[wide] + 20, f"not the other one is left: {c} of {b}")
    s.controllers(); s.face(); s.badge(3); s.wait(lambda: "editing in the window" in s.log(), 5, "the window editing"); time.sleep(1.5)
    def drag(p, q, picture=None):
        s.aim("R", s.window(*p)); s.frames(4); s.press("R", "trigger")
        for i in range(1, 15): s.aim("R", s.window(p[0] + (q[0] - p[0]) * i / 14, p[1] + (q[1] - p[1]) * i / 14)); s.frames(1)
        s.frames(3)
        if picture: s.panel_shot(f"{s.out}/{s.headset}-{picture}.png", step=2)
        s.release("R", "trigger"); time.sleep(0.8)
    s.choose("Select"); drag((0.45, 0.30), (0.90, 0.85), "window-frame"); s.wait(lambda: s.selected() == b, 5, "both objects, framed in the window")
    s.choose("Deselect"); drag((0.90, 0.85), (0.45, 0.30), "window-unframe"); s.wait(lambda: not any(s.selected()), 5, "nothing left selected")
    s.choose("#check_on"); check(not s.has("Deselect"), "the choice stays"); s.badge(3); s.wait(lambda: s.log().rfind("editing in the room") > s.log().rfind("editing in the window"), 5, "the room editing"); s.start(); cube(s)


def solid(x, y, z):
    """A block as an STL, and as an OBJ."""
    v = [(a, b, c) for a in (0, x) for b in (0, y) for c in (0, z)]
    t = [f for a, b, c, d in ((0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)) for f in ((a, b, c), (a, c, d))]
    return (bytes(80) + struct.pack("<I", len(t)) + b"".join(struct.pack("<12fH", 0, 0, 0, *v[a], *v[b], *v[c], 0) for a, b, c in t),
            ("".join("v %g %g %g\n" % p for p in v) + "".join("f %d %d %d\n" % (a + 1, b + 1, c + 1) for a, b, c in t)).encode())


def put(s, name, data):
    """A file alone in the app's Models folder, copied as a computer does it: not by the app's own user."""
    m = f"/sdcard/Android/media/{s.PACKAGE}/Models"; s.adb("shell", f"rm -f {m}/*")
    # as text: the Windows adb ends its input at a byte 0x1A
    subprocess.run([s.adb_exe, "-s", s.SERIAL, "shell", "-T", f"su 2000 sh -c 'base64 -d > {m}/{name}'"], input=base64.encodebytes(data), check=True)


def file_menu(s, what):
    y = {"new": 0.042, "open": 0.1, "save": 0.163, "import": 0.345}[what]
    s.controllers(); s.face(); s.tap(0.03, 0.027); time.sleep(0.7); s.tap(0.04, y); time.sleep(0.7)
    if what == "import": s.tap(0.25, 0.345); time.sleep(1)


def bring(s, name, data):
    put(s, name, data); file_menu(s, "import"); s.tap(0.45, 0.264); time.sleep(0.4); s.panel_shot(f"{s.out}/{s.headset}-files.png", step=2); s.tap(0.81, 0.83); time.sleep(2)


def svg(s):
    """A drawing from a file is embossed on the object, as on the desktop."""
    a = everything(s)
    bring(s, "sign.svg", b'<svg xmlns="http://www.w3.org/2000/svg" width="20mm" height="20mm" viewBox="0 0 20 20"><path d="M10 0 L20 20 L0 20 Z"/></svg>'); time.sleep(1)
    b = s.selected(); near(size(b), (20, 20, 10), 0.02, "the drawing's size"); check(abs(b[2] - 25.6) < 0.05, f"it stands on the cube: {b}"); look(s); s.shot(f"{s.out}/{s.headset}-svg.png", step=1)
    s.controllers(); s.face(); s.tap(0.607, 0.9); time.sleep(0.5); s.undo(); near(everything(s), a, 0.01, "after one undo")


def files(s):
    """Models from the headset's storage at their true size; a project saved, and opened again as it was."""
    stl, obj = solid(30, 20, 10); put(s, "x", b""); file_menu(s, "new"); time.sleep(1); s.panel_shot(f"{s.out}/{s.headset}-files-new.png", step=2)
    s.tap(0.62, 0.626); time.sleep(1.5); check(everything(s)[5] == 0, "a new project is not empty")          # "Would you like to save?" No
    bring(s, "block.stl", stl); near(size(s.selected()), (30, 20, 10), 0.01, "the STL's size"); bring(s, "part.obj", obj); near(size(s.selected()), (30, 20, 10), 0.01, "the OBJ's size")
    b = everything(s); bring(s, "cone.step", open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "cone.step"), "rb").read()); s.find("Step file import parameters", seconds=30); s.choose("OK")       # Orca's own question
    s.wait(lambda: everything(s) != b, 40, "the STEP file on the plate"); b = everything(s); folder = f"/sdcard/Android/media/{s.PACKAGE}/Models"; s.adb("shell", f"rm -f {folder}/*")
    file_menu(s, "save"); time.sleep(0.6); s.tap(0.81, 0.83); s.wait(lambda: ".3mf" in s.adb("shell", "ls", folder), 10, "the saved project")
    file_menu(s, "new"); time.sleep(1); check(everything(s)[5] == 0, "a new project is not empty"); file_menu(s, "open"); time.sleep(1); s.tap(0.45, 0.264); time.sleep(2.5)
    near(everything(s), b, 0.01, "the project opened again")


def slicing(s):
    """The print stands on the plate after slicing. Its top layer is where a ray or a hand puts it, or a stick, layer by layer; the window's slider follows."""
    a = everything(s); seen = s.log().count("a print of"); s.controllers(); s.face(); s.tap(0.805, 0.081)
    s.wait(lambda: s.log().count("a print of") > seen, 90, "the print"); n = int(re.findall(r"a print of (\d+) layers", s.log())[-1]); check(n == 128, f"{n} layers of 0.2 mm for 25.6 mm")
    def tops(): return [(int(l), float(z)) for l, z in re.findall(r"top layer (\d+) of \d+ at (\S+) mm", s.log())]
    def let_go(k): s.release("R", "trigger"); s.wait(lambda: len(tops()) == k, 5, "the top layer"); return tops()[-1]
    s.panel_shot(f"{s.out}/{s.headset}-preview-panel.png", step=2); slider = s.picture_of((0.75, 0.15, 1, 1)); look(s); s.shot(f"{s.out}/{s.headset}-preview.png", step=1)
    s.aim("R", s.room((128, 115, 5))); s.frames(6); s.press("R", "trigger"); s.frames(10); s.shot(f"{s.out}/{s.headset}-preview-held.png", step=1); l, z = let_go(1); check(abs(z - 5) < 1, f"the ray was at 5 mm, the top layer is at {z}")
    s.at("R", s.room((128, 128, z))); s.frames(20); s.press("R", "trigger"); s.frames(6)                              # at its top edge: nothing jumps, and it follows after 3 mm
    for i in range(1, 14): s.at("R", s.room((128, 128, z + i))); s.frames(2)
    l, y = let_go(2); check(abs(y - z - 10) < 0.5, f"the hand rose 13 mm, the top layer went from {z} to {y}"); check(abs(y - l * 0.2) < 0.01, f"layer {l} at {y} mm")
    if s.headset != "vr":
        s.press("R", "trigger"); s.frames(4)
        for v in (1, 1, 1, -1): s.set("R", "sticky", v); s.frames(3); s.set("R", "sticky", 0); s.frames(3)
        check(let_go(3)[0] == l + 2, f"the stick went three layers up and one down from {l}: {tops()[-1]}")
    k = len(tops()); s.at("R", s.room((128, 128, 70))); s.aim("R", s.room((128, 400, 300))); s.frames(10); s.click("R"); s.frames(10); check(len(tops()) == k, "a press above the print moved its layers")
    s.controllers(); s.face(); check(s.changed(slider, (0.75, 0.15, 1, 1)) > 0.005, "the window's slider did not follow"); s.panel_shot(f"{s.out}/{s.headset}-preview-after.png", step=2)
    s.tap(0.13, 0.081); time.sleep(0.8); near(everything(s), a, 0.01, "the object after the preview")


def ball(r=35, n=100):
    """A rippled ball as STL: it takes some seconds to slice."""
    def at(i, j): a, b = math.pi * i / n, 2 * math.pi * (j % n) / n; q = r - 2 + 2 * math.sin(9 * b) * math.sin(a) * math.sin(7 * a); return (q * math.sin(a) * math.cos(b), q * math.sin(a) * math.sin(b), q * math.cos(a))
    t = [f for i in range(n) for j in range(n) for f in ((at(i, j), at(i + 1, j), at(i + 1, j + 1)), (at(i, j), at(i + 1, j + 1), at(i, j + 1)))]
    return bytes(80) + struct.pack("<I", len(t)) + b"".join(struct.pack("<12fH", 0, 0, 0, *a, *b, *c, 0) for a, b, c in t)


def frames_of(s, since):
    """What the headset's loop said about its frames since then: the longest the engine held one, the average, how many were missed."""
    m = re.findall(r"fps (\d+), missed (\d+), engine (\S+) ms a frame, longest eye (\d+)", "\n".join(s.log().split("\n")[since:]))
    return (max(int(x[3]) for x in m), sum(float(x[2]) for x in m) / len(m), sum(int(x[1]) for x in m), sum(int(x[0]) for x in m) // len(m)) if m else None


def holes(s):
    """In the last picture: pixels within the orange walls that are of another colour than what is left, right, over and under them, two pixels away."""
    w, h, d = s.picture; orange = lambda x, y: (i := (y * w + x) * 4) and d[i] > 190 and 120 < d[i + 1] < 185 and d[i + 2] < 125; n = 0
    for y in range(4, h - 4):
        for x in range(4, w - 4):
            i = (y * w + x) * 4
            if d[i] - d[i + 2] < 90 and orange(x - 2, y) and orange(x + 2, y) and orange(x, y - 2) and orange(x, y + 2): n += 1
    return n


def large(s):
    """A large print with every layer shown: the headset's loop goes on while it is made ready, looked at and moved through."""
    a = everything(s); lines = lambda: len(s.log().split("\n")); said = {}
    def part(name, since): said[name] = frames_of(s, since); print(f"     {name}: longest eye %d ms, %.1f ms a frame, %d missed, %d a second%s" % (*(said[name] or (0, 0, 0, 0)), "".join("; " + m for m in re.findall(r"sliced view: (.*)", "\n".join(s.log().split("\n")[since:]))[-1:])))
    n = lines(); bring(s, "large.stl", ball(75, 360)); s.wait(lambda: size(s.selected())[0] > 120, 40, "the large model"); time.sleep(2); part("loading it", n)
    look(s); n = lines(); time.sleep(3); part("the model", n)
    seen = s.log().count("a print of"); s.controllers(); s.face(); n = lines(); s.tap(0.805, 0.081); s.wait(lambda: s.log().count("a print of") > seen, 240, "the print"); part("slicing and making it ready", n)
    time.sleep(3); s.head(0, 1.55, 0.1, 0, -0.5); s.at("R", (0.3, 1.3, -0.3)); s.frames(5); n = lines(); time.sleep(4); part("all layers", n); s.shot(f"{s.out}/{s.headset}-large.png", step=1); check((n := holes(s)) < 12, f"the room shows through the print at {n} places")
    k = s.log().count("top layer"); s.aim("R", s.room((128, 60, 75))); s.frames(6); n = lines(); s.press("R", "trigger"); s.frames(6)
    for z in list(range(75, 20, -3)) + list(range(20, 90, 3)): s.aim("R", s.room((128, 60, z))); s.frames(2)
    s.release("R", "trigger"); s.wait(lambda: s.log().count("top layer") > k, 10, "the top layer"); time.sleep(1); part("moving through its layers", n); s.shot(f"{s.out}/{s.headset}-large-part.png", step=1)
    look(s); s.frames(5); n = lines(); time.sleep(3); part("close to it", n); s.shot(f"{s.out}/{s.headset}-large-close.png", step=1)
    cost = [int(v) for v in re.findall(r"sliced view: (\d+) lines, ", s.log())]; print("     lines drawn:", cost[-3:] or "not said")
    s.controllers(); s.face(); s.tap(0.13, 0.081); time.sleep(1); s.undo(); time.sleep(1); near(everything(s), a, 0.01, "the object after undo")


def refused(s):
    """What the slicer refuses is said with the object's name and the reason."""
    s.start(); bring(s, "cone.step", open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "cone.step"), "rb").read()); s.find("Step file import parameters", seconds=30); s.choose("OK")       # Orca's own question
    s.wait(lambda: everything(s)[5] > 0, 40, "the cone"); n = s.log().count("slicing ended"); s.choose("Slice plate"); s.wait(lambda: s.log().count("slicing ended") > n, 60, "the end of the slicing"); s.wait(lambda: s.has("*empty first layer*"), 5, "the reason")
    s.panel_shot(f"{s.out}/{s.headset}-refused.png", step=2); check(not s.has("Errors") and any("empty first layer" in t[4] for t in s.texts()), "the reason is not told"); s.start(); cube(s)


def cancel(s):
    """Slicing shows its progress over the plate and can be cancelled; nothing is shown then. The plate can be sliced again."""
    a = s.selected(); prints = lambda: re.findall(r"a print of (\d+) layers", s.log()); start = lambda n: s.wait(lambda: s.log().count("labels: Slicing") > n, 10, "the progress over the plate")
    bring(s, "ball.stl", ball()); s.wait(lambda: size(s.selected())[0] > 60, 10, "the ball"); k = len(prints()); n = s.log().count("labels: Slicing"); s.tap(0.805, 0.081); start(n); s.tap(0.965, 0.875); time.sleep(12)
    check(len(prints()) == k, f"a cancelled slice is shown: {prints()}"); s.panel_shot(f"{s.out}/{s.headset}-cancelled.png", step=2)
    k = len(prints()); n = s.log().count("labels: Slicing"); s.tap(0.805, 0.081); start(n); s.wait(lambda: len(prints()) > k and prints()[-1] != "128", 90, "the print"); look(s); s.shot(f"{s.out}/{s.headset}-ball.png", step=1)
    s.controllers(); s.face(); s.tap(0.13, 0.081); time.sleep(0.8); s.undo(); look(s)
    if not any(s.selected()): tap_at(s, (128, 128, 25.6))
    s.becomes(a, 0.01, "the object")


def exported(s):
    """The G-code of the plate, exported to a file: its box, or None when the app does not give one."""
    folder = f"/sdcard/Android/media/{s.PACKAGE}/Models"; s.adb("shell", f"rm -f {folder}/*"); s.controllers(); s.face(); n = s.log().count("file window: Save"); s.tap(0.93, 0.081); time.sleep(1.5)
    if s.log().count("file window: Save") == n: return None
    s.tap(0.81, 0.83); s.wait(lambda: ".gcode" in s.adb("shell", f"find {folder} -size +0"), 10, "the exported file"); time.sleep(1)
    at, relative, lo, hi = {"X": 0.0, "Y": 0.0, "Z": 0.0}, False, [1e9] * 3, [-1e9] * 3
    printing = False
    for l in s.adb("shell", f"cat {folder}/*.gcode").replace("\r", "").split("\n"):
        if l.startswith("; FEATURE:"): printing = "wall" in l
        v = {w[0]: float(w[1:]) for w in l.split(";")[0].split()[1:] if re.fullmatch(r"[XYZE]-?\d*\.?\d+", w)} if re.match(r"G[0123] ", l) else {}
        at.update({k: v[k] for k in "XYZ" if k in v})
        if printing and v.get("E", 0) > 0 and ("X" in v or "Y" in v): lo = [min(i, at[k]) for i, k in zip(lo, "XYZ")]; hi = [max(i, at[k]) for i, k in zip(hi, "XYZ")]
    return lo + hi


def outdated(s):
    """A print is only shown and exported as long as it is of the plate as it is: not after a change of an object or a setting, and not half."""
    prints = lambda: re.findall(r"a print of (\d+) layers", s.log()); prepare = lambda: (s.controllers(), s.face(), s.tap(0.13, 0.081), time.sleep(0.8)); preview = lambda: (s.controllers(), s.face(), s.tap(0.225, 0.081))
    def sliced(): k = len(prints()); preview(); s.wait(lambda: len(prints()) > k, 60, "a new print"); time.sleep(0.5); return int(prints()[-1])
    def drag(dx, dy): b = s.selected(); c = middle(b); ray_drag(s, *[(c[0] + dx * i, c[1] + dy * i, b[5]) for i in (0, 0.5, 0.9, 1)]); check(s.selected() != b, "the object did not move"); return s.selected()
    def is_print_of(b): e = exported(s); check(e and all(abs(i - j) < 0.5 for i, j in zip(e, b)), f"the exported print is at {e}, the object at {b}")
    def layer(digits):                                             # the layer height's field: where it is with one filament
        n = s.log().count("keyboard for numbers"); s.tap(0.24, 0.777); s.wait(lambda: s.log().count("keyboard for numbers") > n, 5, "the keyboard"); s.at("R", (0.2, 1.5, -0.4)); s.head(0, 1.6, -0.2); s.frames(4); type_keys(s, NUMBERS, ["CLEAR", "0", ".", *digits, "OK"]); time.sleep(0.8)
    s.start(); cube(s); prepare(); look(s); a = s.selected(); b = drag(40, 0); check(sliced() == 128, "layers"); is_print_of(b)                    # the object moved: Preview slices again
    prepare(); layer("16")
    check(sliced() == 160, f"{prints()[-1]} layers of 0.16 mm"); is_print_of(b); prepare(); layer("2")
    prepare(); look(s); s.undo(); s.becomes(a, 0.01, "the object after undo"); c = drag(0, -145); check(-25 < c[1] < 0, f"it is not over the edge: {c}"); k = len(prints()); preview(); s.wait(lambda: "labels: Not sliced" in s.log(), 10, "the reason in the room")
    look(s); s.shot(f"{s.out}/{s.headset}-over-the-edge.png", step=1); check(len(prints()) == k and exported(s) is None, "a print without the object over the edge"); prepare(); look(s); s.undo(); s.becomes(a, 0.01, "the object")
    bring(s, "ball.stl", ball()); s.wait(lambda: size(s.selected())[0] > 60, 10, "the ball"); start = lambda n: s.wait(lambda: s.log().count("labels: Slicing") > n, 10, "the progress over the plate")
    n = s.log().count("labels: Slicing"); preview(); start(n); s.tap(0.965, 0.875); time.sleep(12); check(len(prints()) == k, "a cancelled slice is shown"); check(exported(s) is None, "a cancelled slice was exported")
    n = s.log().count("labels: Slicing"); s.tap(0.805, 0.081); start(n); s.undo(); time.sleep(12); check(len(prints()) == k, "a print of the plate as it was is shown"); check(exported(s) is None, "a print of the plate as it was is exported")
    s.panel_shot(f"{s.out}/{s.headset}-outdated.png", step=2); prepare(); look(s)
    if not any(s.selected()): tap_at(s, (128, 128, 25.6))
    s.becomes(a, 0.01, "the object")


def two_nozzles(s):
    """Two colours on a printer with two nozzles: slicing works out which nozzle prints which, and that is no change of the plate. The prime tower stands where both reach."""
    f = "Bambu PLA Basic @BBL H2D"; machine = "Bambu Lab H2D 0.4 nozzle"
    s.other = {"models": [{"vendor": "BBL", "model": "Bambu Lab H2D", "nozzle_diameter": "0.4"}], "filaments": [f], "presets": {"machine": machine, "filaments": [f, f]},
               "orca_presets": [{"machine": machine, "filament": f, "filament_01": f, "process": "0.20mm Standard @BBL H2D", "filament_colors": "#FF0000,#0000FF"}]}
    try:
        s.start(); bring(s, "block.stl", solid(30, 20, 10)[0]); s.wait(lambda: s.selected()[5] > 0, 20, "the block"); b = s.selected(); prints = lambda: s.log().count("a print of")
        tool(s, "Color painting"); time.sleep(1); s.controllers(); s.face(); s.tap(0.366, 0.3); time.sleep(0.5); look(s); ray_drag(s, (120, 128, 10), (136, 128, 10)); s.wait(lambda: painted(s), 8, "a stroke in the second colour"); time.sleep(0.8); tool(s, "Color painting")
        s.controllers(); s.face(); s.tap(0.805, 0.081); s.wait(lambda: prints() == 1, 120, "the print"); look(s); s.shot(f"{s.out}/{s.headset}-two-nozzles.png", step=1)
        e = exported(s); check(e and all(abs(i - j) < 0.5 for i, j in zip(e, b)), f"the exported print is at {e}, the block at {b}"); n = s.log().count("slicing ended")
        g = s.adb("shell", f"cat /sdcard/Android/media/{s.PACKAGE}/Models/*.gcode"); check({"T0", "T1"} <= set(re.findall(r"^T\d+", g, re.M)) and "FEATURE: Prime tower" in g, "both filaments and the tower are in it")
        s.tap(0.13, 0.081); time.sleep(1); s.tap(0.225, 0.081); time.sleep(4); check(s.log().count("slicing ended") == n, "it was sliced again without a change")
        # by hand: both filaments from the left nozzle
        s.choose("Prepare", "Filament grouping"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-grouping.png", step=2); s.choose("Filament-Saving Mode", "Custom Mode"); time.sleep(0.4); s.panel_shot(f"{s.out}/{s.headset}-grouping-hand.png", step=2)
        nozzles = lambda: re.findall(r"^; filament_map = (\S+)", exported(s) and s.adb("shell", f"cat /sdcard/Android/media/{s.PACKAGE}/Models/*.gcode"), re.M)[-1]
        row = [t for t in s.texts() if t[4].startswith("1. ") or t[4].startswith("1 ")][-1]; row = (row[1] + row[3]) / 2; s.tap(*min((((t[0] + t[2]) / 2, (t[1] + t[3]) / 2) for t in s.texts() if t[4] == "Left"), key=lambda q: abs(q[1] - row))); time.sleep(0.4); s.choose("OK"); time.sleep(0.6); n = s.log().count("slicing ended"); s.choose("Slice plate"); s.panel_shot(f"{s.out}/{s.headset}-grouping-slice.png", step=2)
        s.wait(lambda: s.log().count("slicing ended") > n, 60, "the slice with the new grouping"); time.sleep(1); check(nozzles() == "1,1", f"grouped by hand: {nozzles()}")
    finally: s.other = {}; s.start(); cube(s)


class FakePrinter:
    """tests/fake_printer.py on this computer; the simulated headset reaches it as 127.0.0.1. Never a real printer."""
    FILES = 18990
    def __init__(self, s, *serial):
        self.s, self.dir, self.at = s, tempfile.mkdtemp(), self.way(); self.p = subprocess.Popen([sys.executable, os.path.join(os.path.dirname(os.path.abspath(__file__)), "fake_printer.py"), self.dir, str(self.FILES), *serial], stdout=subprocess.PIPE, text=True, env={**os.environ, "PRINTER_AT": self.at})
        mqtt, ftps, self.control, camera, video = map(int, self.p.stdout.readline().split()); self.ports = {8883: mqtt, 990: ftps, 6000: camera, 322: video, self.FILES: self.FILES}
        self.redirect()
    @staticmethod
    def way():
        """In WSL the address that Windows, and so the emulator, reaches directly: its relay for 127.0.0.1 refuses a new port now and then."""
        if "microsoft" not in open("/proc/version").read().lower(): return "127.0.0.1"
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u: u.connect(("192.0.2.1", 9)); return u.getsockname()[0]      # (nothing is sent)
    def redirect(self, on=True):
        """The app always speaks to 127.0.0.1 and a real printer's ports; the emulator turns that into this computer's."""
        if self.at == "127.0.0.1":
            for there, here in self.ports.items(): self.s.adb("reverse", *([f"tcp:{there}", f"tcp:{here}"] if on else ["--remove", f"tcp:{there}"]))
            return
        rules = ["echo 1 > /proc/sys/net/ipv4/conf/all/route_localnet", *(f"(iptables -w -t nat -N {c} 2>/dev/null; iptables -w -t nat -F {c}; iptables -w -t nat -C {to} -j {c} 2>/dev/null || iptables -w -t nat -A {to} -j {c})" for c, to in (("orcasim_to", "OUTPUT"), ("orcasim_from", "POSTROUTING")))]
        if on: rules += [f"iptables -w -t nat -A orcasim_to -d 127.0.0.1 -p tcp --dport {there} -j DNAT --to-destination {self.at}:{here}" for there, here in self.ports.items()] + [f"iptables -w -t nat -A orcasim_from -s 127.0.0.1 -d {self.at} -j MASQUERADE"]
        self.s.adb("shell", "; ".join(rules[:3]) + "".join(" && " + r for r in rules[3:]))
    def __call__(self, line):
        with socket.create_connection(("127.0.0.1", self.control), 5) as c: f = c.makefile("rw"); f.write(line + "\n"); f.flush(); return f.readline().strip()
    def __enter__(self): return self
    def __exit__(self, *_):
        self.redirect(False)
        self.p.kill(); self.p.wait(); shutil.rmtree(self.dir)


def typed(s, at, keys, names):
    """Types into the field at that place of the window."""
    n = s.log().count("keyboard for"); s.tap(*at); s.wait(lambda: s.log().count("keyboard for") > n, 5, "the keyboard"); s.at("R", (0.2, 1.5, -0.4)); s.head(0, 1.6, -0.2); s.frames(4); type_keys(s, keys, [*names, "OK"]); time.sleep(0.6); s.controllers(); s.face()


def search(s):
    """Presses "Look for it". The computer's own way between the simulator and the simulated printer stands still for some seconds now and then: then once more, as a user would, and the log of the test says so."""
    for n in range(3):
        s.tap(0.27, 0.334); time.sleep(1.5); s.wait(lambda: s.has("Access code*") or s.has("*not like a Bambu printer*"), 15, "an answer about the printer")
        if not s.has("*not like a Bambu printer*"): return
        print(f"note: the simulated printer was not reached, press {n + 1}", flush=True)
    check(False, "the simulated printer is not reached")


def yes(s):
    at = s.green((0.35, 0.35, 0.7, 0.75)); check(at, "no question"); s.tap(*at); time.sleep(0.8)


def says(p, state, **more): p("report " + json.dumps({"print": {"command": "push_status", "msg": 1, "gcode_state": state, "subtask_name": "Cube", "mc_percent": 12, "mc_remaining_time": 21, "layer_num": 15, "total_layer_num": 128, **more}})); time.sleep(0.8)


def printer(s):
    """A Bambu printer in the local network, played by tests/fake_printer.py: a wrong code is told, the right one connects; nothing is sent or started before the confirmation, and then
    once, with the file that was sent; a cancel after the upload still counts; pausing, going on, stopping, and what the printer refuses."""
    with FakePrinter(s) as p:
        s.start(); cube(s); device = lambda: (s.controllers(), s.face(), s.tap(0.31, 0.081), time.sleep(0.8)); commands = lambda: [j["print"]["command"] for j in json.loads(p("got")) if "print" in j]; files = lambda: json.loads(p("files")); PRINT, NOW, PLATE, CANCEL, PAUSE, STOP = (0.965, 0.081), (0.665, 0.688), (0.313, 0.475), (0.047, 0.782), (0.045, 0.834), (0.124, 0.834)
        def connect(code): search(s); s.tap(0.247, 0.4165); typed(s, (0.46, 0.4795), LETTERS, code); s.tap(0.30, 0.5395)
        device(); typed(s, (0.46, 0.275), NUMBERS, "127.0.0.1"); connect("1111"); s.wait(lambda: "printer Failed" in s.log(), 10, "the refused code"); s.panel_shot(f"{s.out}/{s.headset}-printer-code.png", step=2)
        s.tap(0.378, 0.15); time.sleep(0.8); connect("12345678"); s.wait(lambda: "printer reports" in s.log(), 10, "the printer's status"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-printer.png", step=2)
        k = s.log().count("a print of"); s.tap(0.805, 0.081); s.wait(lambda: s.log().count("a print of") > k, 60, "the print"); s.controllers(); s.face(); s.tap(0.857, 0.081); time.sleep(0.8); s.tap(0.865, 0.14); time.sleep(1); check(s.has("Print") and not s.has("Print now"), "choosing it in the menu opened the window already"); s.tap(*PRINT); time.sleep(1); check(s.has("Print now"), "the window that asks"); s.panel_shot(f"{s.out}/{s.headset}-print-question.png", step=2)
        s.tap(*NOW); time.sleep(1); check(not files() and not commands(), "sent without the confirmation of the plate")
        s.tap(*PLATE); s.tap(*NOW); s.wait(files, 20, "the file"); check(not commands(), "started at once"); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-sending.png", step=2); s.tap(*CANCEL); time.sleep(6); check(not commands(), "started after a cancel")
        s.tap(*PRINT); time.sleep(1); s.tap(*PLATE); s.tap(*NOW); s.wait(commands, 30, "the start"); j = json.loads(p("got"))[-1]["print"]; name = j["file"]; check(j["command"] == "project_file" and j["ams_mapping"] == [0] and j["use_ams"] and j["param"] in json.loads(p("inside"))[name], f"the start: {j}")
        says(p, "RUNNING"); s.panel_shot(f"{s.out}/{s.headset}-printing.png", step=2); s.tap(*PAUSE); time.sleep(0.8); check(commands() == ["project_file", "pause"], f"pause: {commands()}")
        says(p, "PAUSE"); s.tap(*PAUSE); time.sleep(0.8); check(len(commands()) == 2, "it goes on without a question"); yes(s); check(commands()[2:] == ["resume"], f"going on: {commands()}")
        says(p, "RUNNING"); s.tap(*STOP); time.sleep(0.8); check(len(commands()) == 3, "stopped without a question"); yes(s); check(commands()[3:] == ["stop"], f"the stop: {commands()}")
        before = s.picture_of((0, 0.7, 0.5, 1)); p('report {"print":{"command":"stop","sequence_id":"9","result":"FAIL","reason":"not now"}}'); time.sleep(0.8); check(s.changed(before, (0, 0.7, 0.5, 1)) > 0.002, "a refusal is not shown")
        says(p, "FAILED"); check(len(commands()) == 4, f"more than was asked for: {commands()}"); log = s.adb("logcat", "-d"); check("12345678" not in log and "FAKE00A" not in log, "the code or the serial number is in the log")
    s.start(); cube(s)


def control(s):
    """The Device tab as on the desktop: the camera's picture, and the printer's light, fans, heat, axes and filament. What heats or moves asks first; what the printer must not do now is not sent."""
    with FakePrinter(s, "03900A000000001") as p:
        p("live on"); s.start(); sent = lambda: [(j["system"]["led_mode"] if "system" in j else j["print"].get("param") or f'{j["print"]["command"]} {j["print"]["target"]}').strip() for j in json.loads(p("got"))]
        def press(*at): s.tap(*at); time.sleep(0.8)
        def now(n, what, last=None): got = sent(); check(len(got) == n and (last is None or last in got[-1]), f"{what}: {got}")
        LAMP, NOZZLE, FAN, HOME, X10, FEED, SLOT, LOAD = (0.953, 0.151), (0.72, 0.2134), (0.809, 0.3217), (0.9143, 0.3355), (0.959, 0.312), (0.689, 0.569), (0.566, 0.76), (0.561, 0.8716)
        s.controllers(); s.face(); press(0.31, 0.081); typed(s, (0.46, 0.275), NUMBERS, "127.0.0.1"); search(s); typed(s, (0.46, 0.4175), LETTERS, "12345678"); s.tap(0.30, 0.4785)
        s.wait(lambda: "camera picture 640 x 360" in s.log(), 15, "the camera's picture"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-device.png", step=1); now(0, "sent without being asked")
        press(*LAMP); now(1, "the light", "off"); press(*FAN); now(2, "the fan", "M106 P1 S26")
        press(*X10); now(2, "moved without a question"); yes(s); now(2, "moved before the axes were homed"); press(*HOME); now(3, "homing", "G28"); press(*X10); now(4, "the X axis", "G1 X10.0 F3000"); press(*FEED); now(4, "fed with a cold nozzle")
        typed(s, NOZZLE, NUMBERS, ["CLEAR", *"400"]); now(4, "too hot"); typed(s, NOZZLE, NUMBERS, ["CLEAR", *"220"]); now(4, "heated without a question"); s.panel_shot(f"{s.out}/{s.headset}-device-question.png", step=1); yes(s); now(5, "the nozzle", "M104 S220")
        press(*FEED); now(6, "the extruder", "G0 E10.0"); press(*SLOT); press(*LOAD); now(6, "loaded without a question"); yes(s); now(7, "loading", "ams_change_filament 0"); s.panel_shot(f"{s.out}/{s.headset}-device-after.png", step=1)
        says(p, "RUNNING"); s.panel_shot(f"{s.out}/{s.headset}-device-printing.png", step=1)
        for at in (HOME, X10, FEED, LOAD): press(*at)
        now(7, "moved during a print"); check("12345678" not in (log := s.adb("logcat", "-d")) and "03900A" not in log, "the code or the serial number is in the log")
    s.start(); cube(s)


def camera(s):
    """The video of an X1, P2S or H2: with Liveview off the tab says so and asks for nothing; on, the video runs in the tab; a drop is told and it comes back; another tab ends it; a code that the camera refuses is told."""
    with FakePrinter(s, "03900A000000001") as p:
        asked = lambda: [q[0].split(" ")[0] for q in json.loads(p("asked"))]; shown = lambda: s.log().count("camera picture 640 x 360"); place = lambda: next((t for t in s.texts() if t[4] == "Camera"), None)
        s.start(); s.controllers(); s.face(); s.tap(0.31, 0.081); time.sleep(0.8); typed(s, (0.46, 0.275), NUMBERS, "127.0.0.1"); search(s); typed(s, (0.46, 0.4175), LETTERS, "12345678"); s.tap(0.30, 0.4785); s.wait(lambda: "printer reports" in s.log(), 15, "the printer")
        says(p, "IDLE", ipcam={"ipcam_dev": "1", "rtsp_url": "disable"}); s.wait(lambda: s.has("LAN Only Liveview is off.*"), 10, "that Liveview is off"); s.panel_shot(f"{s.out}/{s.headset}-camera-off.png", step=2); check(not asked(), f"asked for a video that is off: {asked()}")
        n = shown(); says(p, "IDLE", ipcam={"rtsp_url": "rtsps://127.0.0.1/streaming/live/1"}); s.wait(lambda: shown() > n, 20, "the video"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-camera-video.png", step=1)
        l, t, r, b, _ = s.wait(place, 5, "the video's place"); rows = [s.picture_of((l, t + (b - t) * y, r, t + (b - t) * (y + 0.05)))[:60] for y in (0.3, 0.6, 0.9)]      # (something moves in the clip: two of three heights decide)
        row = [sorted(x)[1] for x in zip(*rows)]; bars = [sum(g > 100 for g in row[10 * i:10 * i + 10]) > 5 for i in range(6)]; check(bars == [False, True, True, False, False, True], f"the clip's six colours: {row}")      # red, green, yellow, blue, magenta, cyan
        a = s.picture_of((l, t, r, b)); s.wait(lambda: s.changed(a, (l, t, r, b)) > 0.005, 10, "movement in the video")
        n = shown(); p("drop_video"); s.wait(lambda: s.has("The camera's picture is interrupted.") or shown() > n, 10, "a word about the drop"); s.wait(lambda: shown() > n, 20, "the video again")
        s.choose("Prepare"); s.wait(lambda: asked()[-1] == "TEARDOWN", 10, "the end of the video with another tab open"); links = s.log().count("printer Conn"); p("code 87654321"); s.controllers(); s.face(); s.tap(0.31, 0.081); s.wait(lambda: s.has("The camera does not accept this access code.*"), 15, "the refused code"); check(s.log().count("printer Conn") == links, "opening the tab again made a new connection to the printer"); s.panel_shot(f"{s.out}/{s.headset}-camera-code.png", step=2)
        check(set(asked()) <= {"OPTIONS", "DESCRIBE", "SETUP", "PLAY", "GET_PARAMETER", "TEARDOWN"} and not json.loads(p("got")), f"more than the video was asked for: {asked()} {p('got')}"); log = s.adb("logcat", "-d"); check("12345678" not in log and "03900A" not in log and "12345678" not in p("asked"), "the code or the serial number is in the log, or readable in a request")
def skip(s):
    """One of two objects is left out of a running print: read back from the file the app itself sent. Nothing is skipped before the question, and a skipped one stays skipped."""
    with FakePrinter(s, "03900A000000001") as p:
        s.start(); cube(s); s.choose("#instance_add"); time.sleep(0.5); s.choose("#toolbar_arrange", "Arrange"); time.sleep(1.5); sent = lambda: [j["print"] for j in json.loads(p("got")) if "print" in j]
        s.tap(0.31, 0.081); time.sleep(0.8); typed(s, (0.46, 0.275), NUMBERS, "127.0.0.1"); search(s); typed(s, (0.46, 0.4175), LETTERS, "12345678"); s.tap(0.30, 0.4785); s.wait(lambda: "printer reports" in s.log(), 15, "the printer")
        k = s.log().count("a print of"); s.choose("Slice plate"); s.wait(lambda: s.log().count("a print of") > k, 60, "the print"); s.controllers(); s.face(); s.tap(0.857, 0.081); time.sleep(0.8); s.tap(0.865, 0.14); time.sleep(1); s.tap(0.965, 0.081); time.sleep(1); s.tap(0.313, 0.475); s.tap(0.665, 0.688)
        s.wait(sent, 30, "the start"); job = sent()[0]["subtask_name"]; p("live on"); s.choose("Device")
        says(p, "RUNNING", subtask_name=job); check(not s.has("Skip objects"), "offered on a printer that cannot skip"); says(p, "RUNNING", subtask_name=job, fun="2000000000000", plate_idx=1); s.choose("Skip objects"); s.wait(lambda: s.has("*(1)") and s.has("*(2)"), 15, "both objects of the file")
        s.panel_shot(f"{s.out}/{s.headset}-skip.png", step=1); s.choose("Skip…"); check(s.has("Choose an object first.") and len(sent()) == 1, "nothing was chosen"); s.choose("*(2)"); s.panel_shot(f"{s.out}/{s.headset}-skip-chosen.png", step=1); s.choose("Skip…"); check(len(sent()) == 1, "skipped without a question")
        s.panel_shot(f"{s.out}/{s.headset}-skip-question.png", step=1); s.choose("Cancel"); check(len(sent()) == 1, "skipped after a cancel"); s.choose("Skip…", "Skip"); time.sleep(0.8); check(len(sent()) == 2 and sent()[1]["command"] == "skip_objects" and len(sent()[1]["obj_list"]) == 1, f"the order: {sent()[1:]}")
        s.choose("Skip objects"); s.wait(lambda: s.has("*(2): skipped"), 15, "the skipped one"); s.panel_shot(f"{s.out}/{s.headset}-skip-after.png", step=1); s.choose("*(1)", "Skip…"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-skip-last.png", step=1); s.choose("Skip"); s.wait(lambda: s.has("Nothing would be left to print*"), 5, "the refusal of the last one"); check(len(sent()) == 2, f"more than was asked for: {sent()[2:]}")
        log = s.adb("logcat", "-d"); check("12345678" not in log and "03900A" not in log, "the code or the serial number is in the log")
    s.start(); cube(s)


def presets(s):
    """A changed setting is marked, counts for the print, can be taken back, or saved as a preset of one's own: that one is chosen, listed, and deleted again."""
    field = lambda: (lambda y: min((t for t in s.texts() if re.fullmatch(r"\d+\.\d+", t[4]) and 0.19 < t[0] < 0.3), key=lambda t: abs((t[1] + t[3]) / 2 - y)))(s.find("Layer height")[1]); height = lambda: field()[4]; own = "0.20mm Standard @BBL A1 - Copy"
    s.controllers(); s.face(); change = lambda to: typed(s, (lambda t: ((t[0] + t[2]) / 2, (t[1] + t[3]) / 2))(field()), NUMBERS, ["CLEAR", *to]); change("0.16"); check(height() == "0.16" and any(t[4] == "* 0.20mm Standard" for t in s.texts()), "the change is not marked"); s.choose("#undo"); check(height() == "0.2" and s.has("0.20mm Standard"), "the change is not taken back")
    change("0.16"); s.choose("#save"); time.sleep(0.6); s.panel_shot(f"{s.out}/{s.headset}-save-preset.png", step=2); check(s.has(own), "the name the desktop proposes"); s.choose("Save"); time.sleep(1); check(s.has(own) and height() == "0.16" and not any(t[4].startswith("* ") for t in s.texts()), "the preset of one's own")
    k = s.log().count("slicing ended"); s.choose("Slice plate"); s.wait(lambda: s.log().count("slicing ended") > k, 60, "the slice"); time.sleep(0.6); check(exported(s), "no G-code"); g = s.adb("shell", f"cat /sdcard/Android/media/{s.PACKAGE}/Models/*.gcode"); check("; layer_height = 0.16" in g and f"; print_settings_id = {own}" in g, "the print is not made with it"); s.choose("Prepare"); time.sleep(0.6)
    s.choose(own); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-presets.png", step=2); check(s.has("User presets") and s.has("System presets"), "both kinds in the list"); s.choose("0.20mm Standard"); time.sleep(1); check(height() == "0.2", "back to the system's")
    s.choose("0.20mm Standard"); time.sleep(0.8); s.choose(own); time.sleep(1); check(height() == "0.16", "chosen again"); s.choose("#cross"); time.sleep(0.4); s.panel_shot(f"{s.out}/{s.headset}-delete-preset.png", step=2); s.choose("Cancel"); check(s.has(own), "deleted after a cancel"); s.choose("#cross", "Delete"); time.sleep(1); check(not s.has("*- Copy") and height() == "0.2", "it is still there")


def calibration(s):
    """The temperature tower as the desktop makes it: 230 to 190 degrees in steps of 5, each printed at its own temperature."""
    s.choose("Calibration"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-calibration.png", step=2); s.choose("Temperature"); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-calibration-temp.png", step=2); check(s.has("230") and s.has("190"), "the desktop's temperatures"); s.choose("OK"); s.choose("No")          # "Would you like to save?"
    s.wait(lambda: s.selected()[5] > 80 or everything(s)[5] > 80, 20, "the tower"); look(s); s.shot(f"{s.out}/{s.headset}-tower.png", step=1); k = s.log().count("slicing ended"); s.choose("Slice plate"); s.wait(lambda: s.log().count("slicing ended") > k, 100, "the slice"); time.sleep(0.6); check(exported(s), "no G-code")
    heat = [int(x) for x in re.findall(r"^M104 S(\d+)", s.adb("shell", f"cat /sdcard/Android/media/{s.PACKAGE}/Models/*.gcode"), re.M)]; steps = [t for i, t in enumerate(heat) if t in range(190, 231, 5) and (i == 0 or t != heat[i - 1])]
    check([t for t in range(230, 189, -5) if t in steps] == list(range(230, 189, -5)), f"the temperatures: {heat}"); s.start(); cube(s)


def filaments(s):
    """A second filament joins the project, gets another preset, and leaves again; one is always left."""
    names = lambda: [t[4] for t in s.texts() if t[0] < 0.3 and 0.45 < t[1] < 0.55 and re.match("Bambu|Generic", t[4])]; one = names(); s.choose("#add_filament"); s.wait(lambda: len(names()) == 2, 5, "two filaments")
    s.tap(*s.find(one[0])); time.sleep(0.8); s.choose("Bambu PETG HF"); s.wait(lambda: names() == [one[0], "Bambu PETG HF"], 5, "the second one as PETG"); s.panel_shot(f"{s.out}/{s.headset}-filaments.png", step=2); check(s.has("Flushing volumes"), "no flushing volumes for two filaments")
    s.choose("#delete_filament"); s.wait(lambda: names() == one, 5, "one filament again"); check(not s.has("#delete_filament"), "the last one could be removed")


def own_files(s, then=""): return [n for n in s.adb("shell", f"find /data/data/{s.PACKAGE}/files/OrcaSlicer/user -name 'mine ABS*' {then}").splitlines() if n.strip().endswith(".json")]


def own_filaments(s):
    """The wizard's "Custom Filaments", a web page: in words only its picture tells what stands there."""
    s.choose("Bambu PLA*"); time.sleep(0.8)
    if not s.has("Add/Remove filament"): drag_panel(s, (0.5, 0.78), (0.5, 0.25))      # (at the end of the list, which one more filament makes longer than its window)
    s.choose("Add/Remove filament"); time.sleep(4); s.tap(0.60, 0.163); time.sleep(1)


def own_filament(s):
    """In there, "Create New", up to the filament "mine ABS test" for the A1."""
    at = s.green((0.18, 0.18, 0.5, 0.35)); check(at, 'no "Create New" in the wizard'); s.tap(*at); s.wait(lambda: s.has("Create Filament"), 10, "the dialog")
    s.choose("Can't find vendor I want"); time.sleep(0.5); typed(s, (0.55, s.find("Vendor")[1]), LETTERS, "mine"); typed(s, (0.55, s.find("Serial")[1]), LETTERS, "test")
    s.choose("Create"); s.wait(lambda: s.has("Filament type is not selected*"), 5, "the refusal without a type"); s.choose("OK", "Select Type", "ABS"); time.sleep(0.8); s.choose("Select Filament Preset", "Bambu ABS"); time.sleep(0.8); s.choose("Bambu Lab A1 0.4 nozzle"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-create-filament.png", step=2)
    s.choose("Create"); s.wait(lambda: s.has("Filament Created Successfully"), 15, "the new filament"); s.choose("OK")


def create_filament(s):
    """The wizard's "Create New" filament asks what the desktop asks: without a type it refuses; the one it makes can be chosen for the print."""
    own_files(s, "-delete"); s.start(); s.controllers(); s.face(); own_filaments(s); s.panel_shot(f"{s.out}/{s.headset}-custom-filaments.png", step=2); own_filament(s)
    s.choose("Bambu PLA*"); time.sleep(0.8); s.choose("mine ABS test*"); time.sleep(1); check(s.has("mine ABS test*") and not s.has("Bambu PLA*"), f"it is not the project's filament: {[t[4] for t in s.texts()]}")
    own_files(s, "-delete"); s.start(); cube(s)


def edit_filament(s):
    """A filament of one's own stands in the wizard's list; its pen opens it: one more preset for another printer, its settings, deleting that one, deleting the filament. A cancel changes nothing, and the project keeps its filament."""
    A1, MINI = (f"mine ABS test @Bambu Lab A1{m} 0.4 nozzle" for m in ("", " mini")); files = lambda: sorted(n.strip().split("/")[-1][:-5] for n in own_files(s)); kept = lambda want, what: check(files() == want, f"{what}: {files()}")
    def pen():
        """The pen of the first filament in the page's list: grey lines on white."""
        l, t, r, b = box = (0.43, 0.245, 0.49, 0.31); on = [(k % 60, k // 60) for k, v in enumerate(s.picture_of(box)) if v < 225]
        return on and (l + (r - l) * (sum(x for x, _ in on) / len(on) + 0.5) / 60, t + (b - t) * (sum(y for _, y in on) / len(on) + 0.5) / 40)
    def open_it(): own_filaments(s); at = pen(); check(at, "it is not in the wizard's list"); s.panel_shot(f"{s.out}/{s.headset}-own-filaments.png", step=2); s.tap(*at); s.wait(lambda: s.has("Edit Filament") and s.has("+ Add Preset"), 15, "its dialog")
    def press(what, preset): y = s.find(preset)[1]; l, t, r, b, _ = min((q for q in s.texts() if q[4] == what), key=lambda q: abs((q[1] + q[3]) / 2 - y)); s.tap((l + r) / 2, (t + b) / 2); time.sleep(1)
    own_files(s, "-delete"); s.start(); s.controllers(); s.face(); own_filaments(s); check(not pen(), "a filament in the list before one was made"); own_filament(s); kept([A1], "the filament that was made"); open_it()
    check(all(s.has(n) for n in ("mine", "ABS", "test", A1, "Note: If the only preset*")), f"what the dialog tells: {[t[4] for t in s.texts()]}")
    s.choose("+ Add Preset"); s.wait(lambda: s.has("Add preset for new printer"), 30, "the question for the printer"); s.choose("Cancel"); time.sleep(0.5); kept([A1], "added by a cancel")
    s.choose("+ Add Preset"); s.wait(lambda: s.has("Add preset for new printer"), 30, "the question for the printer"); s.choose("OK"); s.wait(lambda: s.has("The filament choice not find filament preset*"), 5, "the refusal without a printer"); s.choose("OK"); s.wait(lambda: s.has("Add preset for new printer"), 5, "the question again")
    s.tap(*s.find("#drop_down", -2)); time.sleep(0.5); s.choose("Bambu Lab A1 mini 0.4 nozzle"); s.panel_shot(f"{s.out}/{s.headset}-add-preset.png", step=2); s.choose("OK"); s.wait(lambda: s.has(MINI), 15, "the second preset"); s.panel_shot(f"{s.out}/{s.headset}-edit-filament.png", step=2); kept([A1, MINI], "the two presets"); check(not s.has("Note: If the only preset*"), "the note about the only preset")
    press("Edit Preset", MINI); s.wait(lambda: s.has("Filament settings"), 10, "its settings"); time.sleep(1); s.panel_shot(f"{s.out}/{s.headset}-edit-filament-settings.png", step=2); check(s.has("mine ABS test*") and s.has("Bambu PLA*"), f"the settings of another preset, or the project has taken it over: {[t[4] for t in s.texts()]}"); s.choose("#topbar_close"); s.wait(lambda: s.has("+ Add Preset"), 10, "the dialog again")
    press("Delete Preset", MINI); check(s.has("Are you sure to delete the selected preset?*"), "deleted without a question"); s.choose("No"); time.sleep(0.8); kept([A1, MINI], "deleted after a no"); check(s.has(MINI), "gone from the dialog after a no")
    press("Delete Preset", MINI); s.choose("Yes"); s.wait(lambda: not s.has(MINI), 10, "the end of that preset"); kept([A1], "after one preset was deleted"); check(s.has(A1), "the other one went with it")
    s.choose("OK"); s.wait(lambda: not s.has("Edit Filament"), 10, "the dialog's end"); check(s.has("Bambu PLA*") and not s.has("mine ABS*"), f"the project has another filament: {[t[4] for t in s.texts()]}")
    open_it(); s.choose("Delete"); time.sleep(0.5); check(s.has("All the filament presets belong to this filament would be deleted.*"), "the filament deleted without a question"); s.panel_shot(f"{s.out}/{s.headset}-delete-filament.png", step=2); s.choose("Cancel"); time.sleep(0.8); kept([A1], "deleted after a cancel"); check(s.has(A1), "gone from the dialog after a cancel")
    s.choose("Delete"); time.sleep(0.5); s.choose("Yes"); s.wait(lambda: not s.has("Edit Filament"), 10, "the dialog's end"); kept([], "the filament is still there"); check(s.has("Bambu PLA*"), "the project lost its filament"); own_filaments(s); check(not pen(), "it is still in the wizard's list"); s.start(); cube(s)


def configs(s):
    """A process preset from the desktop's file is imported, and can be chosen."""
    put(s, "mine.json", json.dumps({"type": "process", "name": "Mine 0.12", "from": "User", "inherits": "0.20mm Standard @BBL A1", "layer_height": "0.12", "print_settings_id": "Mine 0.12", "version": "2.3.0.0"}).encode()); s.choose("File", "Import", "Import Configs"); time.sleep(1); s.tap(0.45, 0.264); time.sleep(0.4); s.tap(0.81, 0.83); time.sleep(1.5)
    s.panel_shot(f"{s.out}/{s.headset}-configs.png", step=2); check(s.has("Import result"), "no result is told"); s.choose("OK", "0.20mm Standard"); time.sleep(0.8); s.choose("Mine 0.12"); time.sleep(1); check(s.has("0.12"), "its layer height"); s.choose("#cross", "Delete"); time.sleep(1); check(not s.has("Mine 0.12"), "it is still there")


def warnings(s):
    """The printer's codes in words: those every series of printers agrees on, else the code alone; and nothing is sent for it."""
    word = lambda c: {"attr": int(c[:8], 16), "code": int(c[8:], 16)}
    with FakePrinter(s, "03900A000000001") as p:
        s.start(); s.controllers(); s.face(); s.tap(0.31, 0.081); time.sleep(0.8); typed(s, (0.46, 0.275), NUMBERS, "127.0.0.1"); search(s); typed(s, (0.46, 0.4175), LETTERS, "12345678"); s.tap(0.30, 0.4785); s.wait(lambda: "printer reports" in s.log(), 15, "the printer")
        says(p, "PAUSE", hms=[word("03000F0000010001"), word("0300910000010008")]); s.wait(lambda: s.has("Abnormal accelerometer data detected. Please try restarting the printer."), 15, "the warning in words"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-warnings.png", step=2)
        check(s.has("0300-0F00-0001-0001*") and s.has("*no text for*") and s.has("0300-9100-0001-0008") and s.has("Bambu's page"), f"the codes: {[t[4] for t in s.texts()]}"); says(p, "RUNNING", hms=[]); check(not s.has("*accelerometer*") and not s.has("Bambu's page"), "it stays"); check(not json.loads(p("got")), "something was sent to the printer")
    s.start(); cube(s)


def ams(s):
    """What the printer has loaded becomes the filaments of an empty project, after a look at the list. Without a connected printer it says so."""
    with FakePrinter(s, "03900A000000001") as p:
        s.start(); s.choose("#ams_fila_sync"); time.sleep(0.5); s.panel_shot(f"{s.out}/{s.headset}-ams-none.png", step=2); check(not s.has("Synchronize now"), "a list without a printer")
        s.controllers(); s.face(); s.tap(0.31, 0.081); time.sleep(0.8); typed(s, (0.46, 0.275), NUMBERS, "127.0.0.1"); search(s); typed(s, (0.46, 0.4175), LETTERS, "12345678"); s.tap(0.30, 0.4785); s.wait(lambda: "printer reports" in s.log(), 15, "the printer")
        s.choose("Prepare", "#ams_fila_sync"); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-ams.png", step=2); check(s.has("*AMS A1: PLA") and s.has("*Ext spool: PETG") and not s.has("Mapping"), "both spools, and nothing to map in an empty project")
        s.choose("Synchronize now"); s.wait(lambda: s.has("*unknown or incompatible filaments*"), 10, "the word about the spool without a number"); s.choose("OK"); time.sleep(1.5); s.panel_shot(f"{s.out}/{s.headset}-ams-after.png", step=2)
        check(s.has("Bambu PLA*") and s.has("*PETG*") and s.has("2") and not s.has("*(PLA)*"), f"the project's two filaments: {[t[4] for t in s.texts()]}"); check(not json.loads(p("got")), "something was sent to the printer")
    s.start(); cube(s)


def ams_map(s):
    """A project with an object can keep its list: its filament gets the spool of its type, first only the colour, which the print then has; then the other spool joins it. A cancel changes nothing."""
    names = lambda: [t[4] for t in s.texts() if t[0] < 0.3 and 0.45 < t[1] < 0.55 and re.match("Bambu|Generic", t[4])]
    with FakePrinter(s, "03900A000000001") as p:
        s.controllers(); s.face(); s.tap(0.31, 0.081); time.sleep(0.8); typed(s, (0.46, 0.275), NUMBERS, "127.0.0.1"); search(s); typed(s, (0.46, 0.4175), LETTERS, "12345678"); s.tap(0.30, 0.4785); s.wait(lambda: "printer reports" in s.log(), 15, "the printer")
        s.choose("Prepare"); one = names(); s.choose("#ams_fila_sync"); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-ams-map.png", step=2); check(s.has("Mapping") and s.has("Overwriting") and s.has("AMS A1: PLA") and not s.has("Ext spool*"), "the spool of its type is proposed"); s.choose("Cancel"); time.sleep(0.5); check(names() == one, "changed by a cancel")
        s.choose("#ams_fila_sync", "Color only", "Synchronize now"); time.sleep(1.5)
        if s.has("*unknown or incompatible filaments*"): s.choose("OK")
        check(names() == one, f"not only the colour: {names()}"); k = s.log().count("slicing ended"); s.choose("Slice plate"); s.wait(lambda: s.log().count("slicing ended") > k, 60, "the slice"); time.sleep(0.6); check(exported(s), "no G-code"); check("; filament_colour = #00AE42" in s.adb("shell", f"cat /sdcard/Android/media/{s.PACKAGE}/Models/*.gcode"), "the print has not the spool's colour")
        s.choose("Prepare", "#ams_fila_sync", "Filament & Color", "Synchronize now"); s.wait(lambda: s.has("*unknown or incompatible filaments*"), 10, "the word about the spool without a number"); s.choose("OK"); s.wait(lambda: len(names()) == 2, 10, "the unused spool in the list"); s.panel_shot(f"{s.out}/{s.headset}-ams-mapped.png", step=2)
        check(names()[0] == one[0] and "PETG" in names()[1], f"the filaments: {names()}"); check(not json.loads(p("got")), "something was sent to the printer")
    s.start(); cube(s)


def window(s):
    """Editing moves into the window and back: one model, one selection, one undo history. There the view turns, zooms with two hands
    like with two fingers, and the object is dragged."""
    a, plate = s.selected(), s.plate(); s.controllers(); s.face(); empty = s.picture_of(VIEW); s.badge(3); s.wait(lambda: "editing in the window" in s.log(), 5, "the window editing")
    time.sleep(1.5); full = s.picture_of(VIEW); check(s.changed(empty, VIEW) > 0.2, "nothing is drawn in the window"); s.panel_shot(f"{s.out}/{s.headset}-window.png", step=2)
    s.head(0, 1.6, 0, 0, -0.75); s.frames(4); s.shot(f"{s.out}/{s.headset}-window-room.png", step=2); s.face()
    def drag(hand, p, q, n=14):
        s.aim(hand, s.window(*p)); s.frames(4); s.press(hand, "trigger")
        for i in range(1, n + 1): s.aim(hand, s.window(p[0] + (q[0] - p[0]) * i / n, p[1] + (q[1] - p[1]) * i / n)); s.frames(1)
        s.frames(3); s.release(hand, "trigger"); time.sleep(0.8)
    drag("R", (0.655, 0.56), (0.70, 0.62)); b = s.selected(); check(b != a and abs(b[3] - b[0] - 25.6) < 0.05 and b[2] == 0, f"dragging the object in the window did not move it: {b}")
    s.tap(0.142, 0.027); s.becomes(a, 0.01, "the object after one undo"); s.face(); time.sleep(0.8); full = s.picture_of(VIEW)
    drag("R", (0.52, 0.80), (0.62, 0.80)); check(s.changed(full, VIEW) > 0.05, "a drag beside the object does not turn the view"); check(s.selected() == a, "turning the view changed the object")
    turned = s.picture_of(VIEW); s.aim("L", s.window(0.6, 0.5)); s.aim("R", s.window(0.7, 0.5)); s.frames(4); s.press("R", "trigger"); s.press("L", "trigger")
    for i in range(1, 15): s.aim("L", s.window(0.6 - 0.012 * i, 0.5)); s.aim("R", s.window(0.7 + 0.012 * i, 0.5)); s.frames(1)
    s.frames(3); s.release("L", "trigger"); s.release("R", "trigger"); time.sleep(0.8); s.panel_shot(f"{s.out}/{s.headset}-window-zoomed.png", step=2)
    check(s.changed(turned, VIEW) > 0.05, "two hands do not zoom the window's view"); check(s.selected() == a, "zooming changed the object")
    s.badge(3); s.wait(lambda: s.log().rfind("editing in the room") > s.log().rfind("editing in the window"), 5, "the room editing"); near(s.settled(), plate, 0.0005, "the plate, back in the room")


def tracking_loss(s):
    """A controller that drops out in the middle of a move: the plate stays where it was, also when the controller is back elsewhere."""
    s.face(); p = s.edge(); q = [p[0] + 0.05, p[1] + 0.05, p[2]]; s.hold("R", p); s.carry("R", p, q); s.frames(20); s.send("track", "R", 0); s.frames(30); a = s.settled()
    s.move("R", (0.5, 1.6, -0.1)); s.send("track", "R", 1); s.frames(30); s.release("R", "squeeze"); b = s.settled(); near(b, a, 0.01, "the plate after the loss")


def menu_button(s):
    """The menu button, held, puts everything in front of the viewer again; a short press moves nothing."""
    a = s.plate(); s.head(0.4, 1.5, 0.3, 0.6, -0.2); s.frames(5); s.click("L", MENU.get(s.headset, "menu/click")); near(s.settled(), a, 0.0005, "the bed after a short press")
    s.head(0.4, 1.5, 0.3, 0.6, -0.2); s.frames(5); s.menu(); b = s.settled(); f = (-math.sin(0.6), -math.cos(0.6))
    near(b[:3], (0.4 + f[0] * 0.62, 1.5 - 0.48, 0.3 + f[1] * 0.62), 0.03, "the plate"); near(b[3:4], (math.degrees(0.6),), 1, "its turn")
    s.head(); s.frames(5); s.menu(); near(s.settled()[:3], (0, 1.12, -0.62), 0.03, "the plate back again")


def taken_off(s):
    """The headset comes off and goes on again."""
    a = s.plate(); s.send("worn", 0); s.wait(lambda: not running(s), 10, "the end of the frames"); time.sleep(1); s.send("worn", 1)
    s.wait(lambda: running(s), 10, "new frames"); near(s.settled(), a, 0.001, "the plate"); tabs(s)


def system_menu(s):
    """The system's menu over the app in the middle of a move: the move ends, nothing jumps."""
    s.face(); p = s.edge(); s.hold("R", p); a = s.plate(); s.send("focus", 0); s.frames(10); s.move("R", (0.6, 1.5, 0)); s.frames(10)
    s.send("focus", 1); s.frames(20); s.release("R", "squeeze"); near(s.settled(), a, 0.02, "the plate")


def leave(s):
    """The system closes the app: it ends by itself, without a crash."""
    s.send("exit"); s.wait(lambda: not on_top(s), 15, "the app closing")


def on_top(s): return s.PACKAGE in "".join(l for l in s.adb("shell", "dumpsys", "activity", "activities").splitlines() if "topResumedActivity" in l)


def running(s):
    a = s.status()["frames"]; time.sleep(0.4); return s.status()["frames"] > a + 3


def launch(s, *how):
    """Starts the app after the system ended it: its own settings stay, unlike start()."""
    s.adb("shell", "am", "force-stop", s.PACKAGE); time.sleep(1); s.adb("logcat", "-c"); s.adb("shell", "am", "start", *how, "-n", ACTIVITY); s.connect(30); s.wait(s.plate, 60, "the plate"); s.controllers(); s.face()


def asked(s):
    """Orca's question whether an unsaved project is to be restored."""
    p = s.picture_of((0.33, 0.42, 0.55, 0.47)); return sum(v > 225 for v in p) > len(p) * 0.8


def gcode(s):
    """A G-code file from elsewhere is shown, and exported again as it is."""
    s.start(); cube(s); k = s.log().count("a print of"); s.controllers(); s.face(); s.tap(0.805, 0.081); s.wait(lambda: s.log().count("a print of") > k, 60, "the print"); time.sleep(0.5); check(exported(s), "no G-code"); m = f"/sdcard/Android/media/{s.PACKAGE}/Models"
    text = base64.b64decode(s.adb("shell", f"base64 {m}/*.gcode")); s.start(); k = s.log().count("a print of"); bring(s, "from-elsewhere.gcode", text); s.wait(lambda: s.log().count("a print of") > k, 60, "the file's print"); s.panel_shot(f"{s.out}/{s.headset}-gcode.png", step=2)
    s.adb("shell", f"rm -f {m}/*"); check(exported(s), "it is not exported"); name = s.adb("shell", "ls", m).strip(); check(name == "from-elsewhere.gcode", f"its name: {name}")
    check(base64.b64decode(s.adb("shell", f"base64 {m}/*.gcode")) == text, "the exported file is not the one that was opened"); s.start(); cube(s)


def quit_from_menu(s):
    """Work that was not saved outlives the app being ended from the system's menu, also after an undo."""
    # after an undo, something that was never on the plate before it: a change, for a project just opened or saved has nothing to restore
    if everything(s)[5]: edit(s, "delete"); s.undo(); time.sleep(0.5); check(everything(s)[5] > 0, "the undo brought nothing back"); edit(s, "delete")
    cube(s); everything(s); edit(s, "copy"); edit(s, "paste")
    a = everything(s); check(a[5] > 0, "nothing to lose"); n = s.log().count("project set aside"); s.send("focus", 0); s.wait(lambda: s.log().count("project set aside") > n, 5, "the project set aside")
    launch(s); s.wait(lambda: asked(s), 20, "the question"); s.panel_shot(f"{s.out}/{s.headset}-restore.png", step=2); s.tap(0.655, 0.547); time.sleep(2); s.ready(); near(everything(s), a, 0.01, "the restored project")


def open_with(s):
    """Another app hands over a model: the app starts with it on the plate; and once more while it runs. A project that was not saved is asked about first."""
    put(s, "block.stl", solid(30, 20, 10)[0]); how = ("-a", "android.intent.action.VIEW", "-d", f"content://{s.PACKAGE}.models/document/root%2Fblock.stl", "-t", "application/octet-stream")
    launch(s, *how); s.wait(lambda: asked(s) or s.selected()[5] > 0, 30, "a question or the model")
    if asked(s): check(s.selected()[5] == 0, "the model did not wait for the answer"); s.tap(0.61, 0.547)          # No
    s.ready(); s.wait(lambda: s.selected()[5] > 0, 20, "the model"); near(s.selected(), (113, 118, 0, 143, 138, 10), 0.01, "the model")
    a = s.selected(); s.adb("shell", "am", "start", *how, "-n", ACTIVITY); s.wait(lambda: s.selected() != a, 10, "the second model"); near(size(s.selected()), (30, 20, 10), 0.01, "its size")


ORDER = [placed, device_models, beds, cube, lit, object_move, object_hand, object_ray, object_two_hands, object_loss, lift, lift_hand, lift_two_hands, lift_ray, toolbar, toolbar_work, cut, paint, paint_ray, paint_hand, handles, connectors, layers, measure, text, brushes, boolean, assembly, section, large, keyboard, typing, shortcuts, objects, plates, plate_menu, names, all_plates, compare, transfer, frame, unframe, presets, filaments, create_filament, edit_filament, configs, calibration, svg, slicing, refused, cancel, outdated, two_nozzles, printer, control, skip, camera, warnings, ams, ams_map, window, tabs, menus, hands, grab, grab_hand, grab_trigger, two_hands, tilt, bar, tracking_loss, system_menu, taken_off, menu_button, files, gcode, quit_from_menu, leave, open_with]


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--adb", required=True); ap.add_argument("--out", required=True); ap.add_argument("names", nargs="*"); o = ap.parse_args()
    known = {f.__name__: f for f in ORDER}; bad = [n for n in o.names if n not in known and n not in HEADSETS]
    if bad: sys.exit(f"unknown: {bad}; there are {list(known)} and {list(HEADSETS)}")
    todo = [f for f in ORDER if f.__name__ in o.names] or ORDER; failed = 0; os.makedirs(o.out, exist_ok=True)
    for headset in [h for h in HEADSETS if h in o.names] or HEADSETS:
        s = App(o.adb, headset, o.out); t = time.time()
        try: s.start()
        except Exception as e: print(f"FAIL {headset:8} start: {e}"); failed += 1; continue
        print(f"ok   {headset:8} start ({time.time() - t:.0f} s)")
        for f in todo:
            t = time.time(); why = None
            if NEEDS.get(f.__name__) in LACKS.get(headset, ()): print(f"--   {headset:8} {f.__name__}: this headset has no {NEEDS[f.__name__]}"); continue
            try:
                s.send("clear"); f(s)
                if f is not leave: why = "; ".join(s.status()["broken"]) and "OpenXR misuse: " + "; ".join(s.status()["broken"])
            except (AssertionError, RuntimeError, ConnectionError, BrokenPipeError) as e: why = f"{type(e).__name__}: {e}"
            crash = [l for l in s.log("AndroidRuntime").splitlines() + s.log("DEBUG").splitlines() if "FATAL" in l or "signal " in l]
            if crash: why = f"{why or ''} CRASH {crash[-1]}"
            print(f"{'FAIL' if why else 'ok  '} {headset:8} {f.__name__} ({time.time() - t:.0f} s){': ' + why if why else ''}", flush=True); failed += bool(why)
            if why:
                open(f"{o.out}/{headset}-{f.__name__}-failed.txt", "w").write(s.log())
                try: s.shot(f"{o.out}/{headset}-{f.__name__}-failed.png", step=2)
                except Exception: pass
                if crash or "went away" in why: break
                try:                                                        # a fair start for the next one: the app new, a cube on the plate if there was one
                    s.other = {}; s.start()
                    if f in todo and cube in todo[:todo.index(f)]: cube(s)
                except Exception as e: print(f"FAIL {headset:8} cannot go on after {f.__name__}: {e}"); break
        s.close()
    print(f"{failed} failed"); sys.exit(bool(failed))


if __name__ == "__main__": main()
