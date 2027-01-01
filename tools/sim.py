"""Moves the simulated headset (sim/runtime.cpp) and looks through it. Used by tests/sim_scenarios.py; for trying things by
hand:  python3 -i tools/sim.py <adb>   then e.g.  s.shot("a.png"); s.aim("R", s.window(0.5, 0.5)); s.click("R")
Places are metres in the room: x right, y up from the floor, z towards the viewer, who stands at 0, 1.6, 0 looking at -z."""
import json, math, os, socket, struct, subprocess, sys, time, zlib


def rotate(q, v):
    x, y, z, w = q
    t = [2 * (y * v[2] - z * v[1]), 2 * (z * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0])]
    return [v[0] + w * t[0] + y * t[2] - z * t[1], v[1] + w * t[1] + z * t[0] - x * t[2], v[2] + w * t[2] + x * t[1] - y * t[0]]


def write_png(path, w, h, rgba, step=1, box=(0, 0, 1, 1)):
    """box: the part to keep, left top right bottom (0..1); step: every nth pixel."""
    l, t, r, b = int(box[0] * w), int(box[1] * h), int(box[2] * w), int(box[3] * h); w0, w = w, r - l
    rows = [rgba[(y * w0 + l) * 4:(y * w0 + r) * 4] for y in range(h - 1 - t, h - 1 - b, -step)]      # GL images start at the bottom
    if step > 1:
        rows = [b"".join(r[x * 4:x * 4 + 4] for x in range(0, w, step)) for r in rows]
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    data = zlib.compress(b"".join(b"\0" + r for r in rows), 3)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", len(rows[0]) // 4, len(rows), 8, 6, 0, 0, 0)) + chunk(b"IDAT", data) + chunk(b"IEND", b""))


class Sim:
    SERIAL = "emulator-5584"
    PACKAGE = "org.orcaslicerar.app"

    def __init__(self, adb):
        self.adb_exe, self.proc = adb, None

    def adb(self, *args, check=True):
        for again in (True, False):
            r = subprocess.run([self.adb_exe, "-s", self.SERIAL, *args], capture_output=True, text=True, errors="replace")
            # the way from WSL to a Windows program sometimes times out. Only reading the log is asked again: anything else may have been done already
            if not (again and r.returncode and args[:2] == ("logcat", "-d") and "UtilAcceptVsock" in r.stderr): break
        if check and r.returncode:
            raise RuntimeError(f"adb {' '.join(args)}: {r.stderr.strip() or r.stdout.strip()}")
        return r.stdout.replace("\r", "")

    # ---- the link: adb runs on Windows, so its forwarded ports are Windows' own; netcat on the device needs none
    # (as root, which the emulator's image allows: the socket is in the app's folder)
    def connect(self, wait=30):
        self.close()
        end = time.time() + wait
        while True:
            self.proc = subprocess.Popen([self.adb_exe, "-s", self.SERIAL, "shell", "-T", f"nc -U /data/data/{self.PACKAGE}/orcasim"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            try:
                self.status()
                return self
            except (ConnectionError, BrokenPipeError):
                self.close()
                if time.time() > end:
                    raise RuntimeError("the simulated headset does not answer; is the app running?")
                time.sleep(0.5)

    def close(self):
        if self.proc:
            self.proc.kill(); self.proc.wait(); self.proc = None

    def _line(self):
        s = self.proc.stdout.readline()
        if not s:
            raise ConnectionError("the simulated headset went away (did the app crash?)")
        return s.decode(errors="replace").strip()

    def send(self, *words):
        self.proc.stdin.write((" ".join(f"{w:.5f}" if isinstance(w, float) else str(w) for w in words) + "\n").encode()); self.proc.stdin.flush()
        r = self._line()
        if r.startswith("error"):
            raise RuntimeError(f"{words}: {r}")
        return r

    def status(self):
        return json.loads(self.send("status"))

    # ---- hands: "L" or "R"
    def head(self, x=0.0, y=1.6, z=0.0, yaw=0.0, pitch=0.0): self.send("head", x, y, z, yaw, pitch)
    def mode(self, hand, mode): self.send("mode", hand, mode)                             # controller, hand, off
    def at(self, hand, p): self.send("at", hand, *map(float, p))
    def aim(self, hand, p): self.send("aim", hand, *map(float, p))
    def set(self, hand, what, v): self.send("set", hand, what, float(v))
    def frames(self, n=3):
        end, t = self.status()["frames"] + n, time.time() + 20
        while self.status()["frames"] < end:
            if time.time() > t: raise RuntimeError("no more frames")
            time.sleep(0.01)

    def press(self, hand, what, v=1): self.set(hand, what, v); self.frames()
    def release(self, hand, what): self.set(hand, what, 0); self.frames()
    def click(self, hand, what="trigger"): self.frames(); self.press(hand, what); self.release(hand, what)

    def windows(self):
        """The app's flat windows, cursors left out."""
        return [l for l in self.status()["layers"] if l["type"] == "window" and l["px"][0] > 64]

    def window(self, u, v, i=0):
        """A place on window i: u from its left, v from its top (0..1)."""
        w = self.windows()[i]
        d = rotate(w["rot"], [(u - 0.5) * w["size"][0], (0.5 - v) * w["size"][1], 0])
        return [a + b for a, b in zip(w["pos"], d)]

    def shot(self, path, eye=0, step=1, box=(0, 0, 1, 1)):
        _, w, h, n = self.send("shot", eye).split()
        data = b""
        while len(data) < int(n):
            b = self.proc.stdout.read(int(n) - len(data))
            if not b: raise ConnectionError("cut picture")
            data += b
        data = data.replace(b"\x1b\x01", b"\n").replace(b"\x1b\x02", b"\x1b")
        self.picture = (int(w), int(h), data)
        if path:
            os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True); write_png(path, int(w), int(h), data, step, box)
        return self.picture

    # ---- the panel straight on: a place in its picture is the same place for window() and tap()
    FOV = (0.90, 0.78, 0.80, 0.86)                                  # kFov in sim/runtime.cpp, the left eye

    def face(self, i=0, distance=0.62):
        """Stands squarely in front of window i."""
        w = self.windows()[i]; n = rotate(w["rot"], [0, 0, 1])
        self.head(*[a + b * distance for a, b in zip(w["pos"], n)], math.atan2(n[0], n[2]), -math.asin(n[1])); self.frames(3)
        self.near = distance

    def panel_shot(self, path, i=0, step=1):
        self.face(i); w = self.windows()[i]["size"]; l, r, u, d = map(math.tan, self.FOV); k = self.near
        box = [(l + (x + 0.0315) / k) / (l + r) for x in (-w[0] / 2, w[0] / 2)], [(u + y / k) / (u + d) for y in (-w[1] / 2, w[1] / 2)]
        box = (max(0, box[0][0]), max(0, box[1][0]), min(1, box[0][1]), min(1, box[1][1]))
        self.shot(path, 0, step, box); W, H = self.picture[:2]; self.crop = (int(box[0] * W), int(box[1] * H), int(box[2] * W), int(box[3] * H))

    def tap(self, u, v, hand="R", i=0, what="trigger"):
        self.aim(hand, self.window(u, v, i)); self.frames(14 if what == "pinch" else 4); self.click(hand, what); self.frames(3)      # (a bare hand's ray is steadied: it settles within 0.2 s)

    def green(self, box=(0, 0, 1, 1), i=0, least=300):
        """The middle of the largest patch of Orca's green in a part of the panel, or None. Buttons are found by it: they move."""
        self.panel_shot(None, i); w, h, d = self.picture; l, t, r, b = self.crop; cw, ch, step = r - l, b - t, 4
        on = {(x, y) for y in range(int(box[1] * ch), int(box[3] * ch), step) for x in range(int(box[0] * cw), int(box[2] * cw), step)
              for k in [((h - 1 - t - y) * w + l + x) * 4] if d[k] < 40 and 120 < d[k + 1] < 180 and 105 < d[k + 2] < 165}
        best = []
        while on:
            todo, patch = [on.pop()], []
            while todo:
                x, y = todo.pop(); patch.append((x, y))
                for n in ((x + step, y), (x - step, y), (x, y + step), (x, y - step)):
                    if n in on: on.remove(n); todo.append(n)
            if len(patch) > len(best): best = patch
        if len(best) * step * step < least: return None
        xs, ys = [p[0] for p in best], [p[1] for p in best]
        return (min(xs) + max(xs)) / 2 / cw, (min(ys) + max(ys)) / 2 / ch

    def scroll(self, u, v, amount, hand="R", frames=20, i=0):
        self.aim(hand, self.window(u, v, i)); self.set(hand, "sticky", amount); self.frames(frames); self.release(hand, "sticky")


if __name__ == "__main__":
    s = Sim(sys.argv[1]).connect()
    print(json.dumps(s.status(), indent=1))
