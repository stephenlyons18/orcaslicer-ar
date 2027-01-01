#!/usr/bin/env python3
"""The PC program in a real OpenXR runtime without a headset: Monado, its null compositor (nothing is shown) and its "remote" devices,
a head and two Index controllers moved over a local connection. `tools/pc.sh test [scenario ...]` runs it in a network of its own.
Needs MONADO (the folder its packages were unpacked into), or monado-service of this computer. Pictures of both eyes: $OUT or a
temporary folder. It proves that the program works with a runtime and that the gestures do; drawn by the processor, its speed means nothing."""
import math, os, re, shutil, socket, struct, subprocess, sys, tempfile, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pc_slice import Engine


def check(ok, what):
    if not ok: raise AssertionError(what)


def near(a, b, tol, what): check(len(a) == len(b) and all(abs(x - y) <= tol for x, y in zip(a, b)), f"{what}: {[round(x, 2) for x in a]}, expected {[round(x, 2) for x in b]} +- {tol}")


def box(x, y, z):
    """A block as an STL file."""
    c = [(i & 1 and x or 0, i & 2 and y or 0, i & 4 and z or 0) for i in range(8)]; out = b"\0" * 80 + struct.pack("<I", 12)
    for a, b, d, e in ((0, 2, 3, 1), (4, 5, 7, 6), (0, 1, 5, 4), (2, 6, 7, 3), (0, 4, 6, 2), (1, 3, 7, 5)):
        for t in ((a, b, d), (a, d, e)): out += struct.pack("<12fH", 0, 0, 0, *c[t[0]], *c[t[1]], *c[t[2]], 0)
    return out


def look(d):
    """The rotation (x y z w) that turns -Z to this direction, upright."""
    n = math.sqrt(sum(v * v for v in d)); x, y, z = (v / n for v in d); yaw, pitch = math.atan2(-x, -z), math.asin(y)
    a, b, c, s = math.cos(yaw / 2), math.sin(yaw / 2), math.cos(pitch / 2), math.sin(pitch / 2); return (a * s, b * c, -b * s, a * c)


class Hand:
    def __init__(self, at): self.at, self.rot, self.trigger, self.grip, self.stick, self.bare, self.curl, self.on = at, (0, 0, 0, 1), 0., 0., (0., 0.), False, (0.,) * 5, True      # curl: little finger to thumb

    def pack(self): return struct.pack("<7f6f5f3f2ff2f16B", *self.rot, *self.at, *(0,) * 6, *self.curl, self.trigger, self.grip, self.grip, *self.stick, 0, 0, 0, self.bare, self.on, *(0,) * 14)


class Monado:
    """Sends r_remote_data of Monado's remote driver (src/xrt/drivers/remote/r_interface.h)."""
    def __init__(self, out):
        root = os.environ.get("MONADO"); self.home = tempfile.mkdtemp(); self.env = dict(os.environ)
        for k in ("RUNTIME_DIR", "CONFIG_HOME", "CACHE_HOME", "DATA_HOME"): d = os.path.join(self.home, k); os.mkdir(d, 0o700); self.env["XDG_" + k] = d
        self.env.update(XRT_COMPOSITOR_NULL="1", P_OVERRIDE_ACTIVE_CONFIG="remote", OXR_VIEWPORT_SCALE_PERCENTAGE="300", LIBGL_ALWAYS_SOFTWARE="1")
        for k in ("WAYLAND_DISPLAY",) if os.environ.get("ORCA_PC_GRAPHICS") == "glx" else ("WAYLAND_DISPLAY", "DISPLAY"): self.env.pop(k, None)
        lvp = "/usr/share/vulkan/icd.d/lvp_icd.json"
        if os.path.exists(lvp): self.env["VK_DRIVER_FILES"] = lvp
        serve = dict(self.env); program = "monado-service"
        if root:
            lib = subprocess.run(["find", root, "-name", "*.so*", "-printf", "%h\n"], capture_output=True, text=True).stdout.split(); serve["LD_LIBRARY_PATH"] = self.env["LD_LIBRARY_PATH"] = ":".join(sorted(set(lib), key=len))
            program = os.path.join(root, "usr/bin/monado-service"); manifest = os.path.join(self.home, "monado.json"); self.env["XR_RUNTIME_JSON"] = manifest
            where = next(os.path.join(p, f) for p, _, fs in os.walk(root) for f in fs if f == "libopenxr_monado.so"); open(manifest, "w").write('{"file_format_version":"1.0.0","runtime":{"name":"Monado","library_path":"%s"}}' % where)
        self.log = open(os.path.join(out, "monado.log"), "w"); self.p = subprocess.Popen([program], stdin=subprocess.PIPE, stdout=self.log, stderr=self.log, env=serve); self.s = None
        for _ in range(50):
            try: self.s = socket.create_connection(("127.0.0.1", 4242), 1); break
            except OSError: check(self.p.poll() is None, "Monado ended: " + self.log.name); time.sleep(0.2)
        check(self.s, "Monado's remote devices do not answer"); self.head, self.look = [0, 1.6, 0], look((0, -0.5, -0.6)); self.hands = [Hand([-0.25, 1.2, -0.1]), Hand([0.25, 1.2, -0.1])]; self.send()

    def send(self):
        self.s.setblocking(False)
        try: self.s.recv(65536)
        except BlockingIOError: pass
        self.s.setblocking(True); self.s.sendall(struct.pack("<8s", b"mndrmt3") + b"\0" * 96 + struct.pack("<7f4x", *self.look, *self.head) + self.hands[0].pack() + self.hands[1].pack())

    def close(self):
        if self.s: self.s.close()
        self.p.terminate(); self.p.wait(10); shutil.rmtree(self.home, True)


class Room:
    def __init__(self, out):
        self.out = out; self.m = Monado(out); self.data = tempfile.mkdtemp(); was = dict(os.environ)
        try:
            os.environ.clear(); os.environ.update(self.m.env); self.errors = open(os.path.join(out, "app.log"), "w"); self.e = Engine(self.data, self.errors, "app", "")
        except BaseException: self.m.close(); raise
        finally: os.environ.clear(); os.environ.update(was)
        try: self.wait(lambda: check("\"state\":\"none\"" not in str(self.e.events), str(self.e.events)) or self.place(), 60, "the bed in the room")
        except BaseException: self.e.p.kill(); self.m.close(); raise

    def log(self): return open(self.errors.name, errors="replace").read()
    def wait(self, what, s, name):
        end = time.time() + s
        while time.time() < end:
            if r := what(): return r
            time.sleep(0.1)
        raise AssertionError(f"waited {s} s for {name}")
    def place(self):
        """Where the bed's middle stands (m), how it is turned, its size in the room (1 = real)."""
        m = re.findall(r"plate at (\S+) (\S+) (\S+), turned (\S+), scale (\S+)", self.log()); return m and [float(v) for v in m[-1]]
    def selected(self):
        m = re.findall(r"selected from (\S+) (\S+) (\S+) to (\S+) (\S+) (\S+)", self.log()); return m and [float(v) for v in m[-1]]
    def world(self, p):
        """A point of the bed (mm) in the room (m)."""
        x, y, z, turned, k = self.place(); a = math.radians(turned); u, v, w = (p[0] - 128) * k / 1000, (p[1] - 128) * k / 1000, p[2] * k / 1000
        return [x + u * math.cos(a) - v * math.sin(a), y + w, z - u * math.sin(a) - v * math.cos(a)]
    def move(self, s=0.8, **to):
        """Hands (l, r) go to these places in the room, in a straight line at an even pace, and rest there a moment."""
        hands = {"l": self.m.hands[0], "r": self.m.hands[1]}; start = {k: list(hands[k].at) for k in to}; n = max(1, int(s * 30))
        for i in range(1, n + 1):
            for k, p in to.items(): hands[k].at = [a + (b - a) * i / n for a, b in zip(start[k], p)]
            self.m.send(); time.sleep(1 / 30)
        time.sleep(0.25)
    def set(self, hand="r", **what):
        for k, v in what.items(): setattr(self.m.hands["lr".index(hand)], k, v)
        self.m.send(); time.sleep(0.3)
    def picture(self, name):
        path = os.path.join(self.out, name + ".png"); n = self.e.events.count(("picture", {"path": path})); self.e("room.picture", path=path); time.sleep(1.5)
        check(os.path.exists(path), "no picture " + path)
    def stand(self): self.m.head, self.m.look = [0, 1.6, 0], look((0, -0.5, -0.6)); self.m.send(); time.sleep(0.5)
    def lean(self): self.m.head, self.m.look = self.world((128, -40, 200)), look((0, -0.75, -0.6)); self.m.send(); time.sleep(0.5)
    def load(self):
        f = os.path.join(self.data, "block.stl"); open(f, "wb").write(box(30, 20, 10)); self.e("project.load", paths=[f]); self.wait(lambda: self.selected() and self.selected()[5] > 0, 20, "the block"); return self.selected()
    def changed(self, before): return self.wait(lambda: (b := self.selected()) != before and b, 10, "the object to change")
    def rest(self): self.m.hands[0].__init__([-0.25, 1.2, -0.1]); self.m.hands[1].__init__([0.25, 1.2, -0.1]); self.m.send(); time.sleep(0.5)
    def close(self):
        try: code = self.e.close()
        finally: self.m.close(); shutil.rmtree(self.data, True)
        check(code == 0, f"the program ended with {code}")


def mid(b): return [(b[0] + b[3]) / 2, (b[1] + b[4]) / 2, (b[2] + b[5]) / 2]
def size(b): return [b[3] - b[0], b[4] - b[1], b[5] - b[2]]
def shifted(b, d): return [v + d[i % 3] for i, v in enumerate(b)]
def begun(d, start=8.):
    """What a hand's way moves: all but the millimetres after which it counts (grab.h: kMoveStart)."""
    n = math.hypot(*d); return [v * (n - start) / n for v in d]
def told(name, a, b): print(f"  {name}: from {[round(v, 2) for v in a]} to {[round(v, 2) for v in b]}")


def picture(r):
    """The bed and the object, from where one stands and from close by."""
    r.load(); r.stand(); r.picture("bed"); r.lean(); r.picture("close")


def take(r, name, close, open_, fingers=(0, 0, 0)):
    """A hand at the object closes, moves 40 and 30 mm over the bed and opens: the object moved with it, and one undo takes it back."""
    b = r.selected(); c = mid(b); at = lambda *p: [v - f for v, f in zip(r.world(p), fingers)]; r.move(r=at(*c)); r.set(**close); r.move(r=at(c[0] + 40, c[1] - 30, c[2])); r.picture(name)
    r.set(**open_); after = r.changed(b); told("moved", b, after)
    near(after, shifted(b, begun((40, -30, 0))), 0.5, "moved by the hand"); near(size(after), size(b), 0.02, "its size"); r.rest(); r.e("project.undo"); near(r.changed(after), b, 0.02, "undone")


def grab(r): take(r, "grab", {"trigger": 1.}, {"trigger": 0.})
def grip(r): take(r, "grip", {"grip": 1.}, {"grip": 0.})
# fingers: where thumb and index finger of Monado's made-up hand meet, from the place it is sent to
def hand(r):
    """The same with a bare hand that pinches."""
    r.set(bare=True); take(r, "hand", {"curl": (0., 0., 0., 0.9, 0.8)}, {"curl": (0.,) * 5}, (-0.0245, -0.044, -0.0745))
def fist(r):
    """And with one that closes."""
    r.set(bare=True); take(r, "fist", {"curl": (1.,) * 5}, {"curl": (0.,) * 5}, (-0.020, -0.034, -0.064))


def ray(r):
    """Held from a distance: the point the ray took hold of follows it over the bed."""
    b = r.selected(); c = mid(b); at = [0.1, 1.35, -0.15]; aim = lambda p: look([q - a for q, a in zip(r.world(p), at)]); top = (c[0], c[1], b[5])
    r.move(r=at); r.set(rot=aim(top)); r.set(trigger=1.)
    for i in range(1, 25): r.m.hands[1].rot = aim((top[0] - 50 * i / 24, top[1] + 20 * i / 24, top[2])); r.m.send(); time.sleep(0.04)
    time.sleep(0.3); r.picture("ray"); r.set(trigger=0.); after = r.changed(b); told("by ray", b, after)
    d = [q - a for q, a in zip(r.world((top[0] - 50, top[1] + 20, top[2])), at)]; slack = 12 * sum(v * v for v in d) / abs(d[1])      # a ray counts after 0.012 rad: more mm, the flatter it meets the bed (ar_room.h: kDragStart)
    near(after, shifted(b, begun((-50, 20, 0), slack)), 2, "moved by the ray"); r.rest(); r.e("project.undo"); near(r.changed(after), b, 0.02, "undone")


def scale(r):
    """Both hands at it, 48 mm apart, go 96 mm apart: larger by that, and it still stands on the bed."""
    b = r.selected(); c = mid(b); at = lambda d: {"l": r.world((c[0] - d, c[1], c[2])), "r": r.world((c[0] + d, c[1], c[2]))}
    r.move(**at(24)); r.set(trigger=1.); r.set("l", trigger=1.)
    r.move(s=1.5, **at(48)); r.picture("scaled"); r.set("l", trigger=0.); r.set(trigger=0.); after = r.changed(b); k = [x / y for x, y in zip(size(after), size(b))]; told("scaled", size(b), size(after))
    near(k, [k[0]] * 3, 0.01, "evenly"); check(1.5 < k[0] < 2.1, f"scaled by {k[0]:.2f}"); near([after[2]], [0], 0.02, "on the bed"); r.rest(); r.e("project.undo"); near(r.changed(after), b, 0.02, "undone")


def lift(r):
    """Raised 80 mm and let go it stays in the air, but the model stands on the bed below it, as it is sliced; it comes down once it is not selected."""
    b = r.selected(); c = mid(b); stands = lambda: r.e("object.transform_get", obj=0, inst=0)["offset"]; was = stands(); r.move(r=r.world(c)); r.set(trigger=1.); r.move(r=r.world((c[0], c[1], c[2] + 80))); r.picture("lifted"); r.set(trigger=0.)
    o = r.changed(b); told("shown", b, o); check(o[2] > 30, "not in the air"); near(size(o), size(b), 0.02, "its size"); near(stands(), was, 0.02, "the model on the bed"); r.rest()
    r.e("selection.set", items=[]); time.sleep(0.5); r.e("selection.set", items=[{"obj": 0, "inst": -1, "vol": -1}]); near(r.changed([0.] * 6), b, 0.02, "back on the bed")


def slice_(r):
    """What a hand moved is what is sliced: the print lies where the object stands."""
    b = r.selected(); c = mid(b); r.move(r=r.world(c)); r.set(trigger=1.); r.move(r=r.world((c[0] - 60, c[1] + 40, c[2]))); r.set(trigger=0.); after = r.changed(b); r.rest(); r.e("slice.start")
    done = r.e.answer(lambda name, x: name == "slice" and x.get("state") in ("done", "error", "canceled", "empty")); check(done["state"] == "done", f"slicing: {done}")
    g = os.path.join(r.out, "block.gcode"); r.e("slice.export_gcode", path=g); xy, wall = [], False
    for line in open(g, errors="replace"):
        if line.startswith("; FEATURE:") or line.startswith(";TYPE:"): wall = "uter wall" in line
        elif wall and (m := re.match(r"G1 (?=.*E[\d.])X(\S+) Y(\S+)", line)): xy.append((float(m.group(1)), float(m.group(2))))
    check(xy, "no walls in the G-code"); x, y = zip(*xy); walls = [min(x), min(y), max(x), max(y)]; told("the object, and the print's walls", after[:2] + after[3:5], walls); near(walls, after[:2] + after[3:5], 0.5, "the print")


def bed(r):
    """A grip at the bed's edge moves the bed in the room, and nothing on it."""
    b, p = r.selected(), r.place(); at = r.world((262, 128, 0)); r.move(r=at); r.set(grip=1.); r.move(r=[at[0] + 0.1, at[1] + 0.05, at[2] + 0.1]); r.set(grip=0.)
    q = r.wait(lambda: (n := r.place()) != p and n, 10, "the bed to move"); told("the bed", p[:3], q[:3]); near([y - x for x, y in zip(p[:3], q[:3])], [0.1, 0.05, 0.1], 0.07, "the bed follows"); near([q[4]], [p[4]], 1e-3, "its size")
    check(r.selected() == b, "the object moved on the bed"); r.rest()


def miss(r):
    """Near misses change nothing: a tremble while it is held, an open hand that passes through it."""
    b = r.selected(); c = mid(b); r.move(r=r.world(c)); r.set(trigger=1.); r.move(r=r.world((c[0] + 4, c[1] + 3, c[2]))); r.set(trigger=0.)
    r.move(r=r.world((c[0], c[1] - 60, c[2]))); r.move(r=r.world((c[0], c[1] + 60, c[2]))); r.rest(); check(r.selected() == b, f"changed: {r.selected()}, was {b}")


ALL = [picture, grab, grip, ray, scale, lift, miss, hand, fist, slice_, bed]


def main(names):
    out = os.environ.get("OUT") or tempfile.mkdtemp(); os.makedirs(out, exist_ok=True); todo = [s for s in ALL if not names or s.__name__.strip("_") in names]; bad = 0
    if hand in todo or fist in todo: os.environ["ORCA_AR_ANY_HANDS"] = "1"
    r = Room(out); print(re.search(r"(egl|glx): .*", r.log()).group(0)); print(re.search(r"runtime .*", r.log()).group(0))
    try:
        if picture not in todo: r.load(); r.lean()
        for s in todo:
            try: s(r); print("ok  ", s.__name__.strip("_"), flush=True)
            except AssertionError as e: bad += 1; print("FAIL", s.__name__.strip("_"), "-", e, flush=True); r.rest()
        times = [float(t) for t in re.findall(r"engine (\S+) ms a frame", r.log())][3:]
        if times: print(f"drawn by the processor, so no measure of speed: the engine's part {sum(times) / len(times):.1f} ms a frame")
    finally: r.close()
    print("pictures and logs in", out); return bad


if __name__ == "__main__": sys.exit(1 if main(sys.argv[1:]) else 0)
