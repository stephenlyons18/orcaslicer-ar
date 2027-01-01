#!/usr/bin/env python3
"""The engine on Linux (tools/pc.sh) slices a model. usage: pc_slice.py <model> <G-code to write> [machine] [process setting=value ...]
It has a data folder of its own, set up like the simulated headset's: nothing of the user's OrcaSlicer is read or written."""
import json, os, shutil, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


class Engine:
    """tools/pc.sh console: a command and its JSON in, one answer out; events in between are kept, questions are answered with `says`."""
    def __init__(self, data, log, what="console", *more, **conf):
        c = {"header": "OrcaSlicer 2.5.0-dev", "firstguide": {"finish": True}, "app": {"region": "North America", "show_hints": False},
             "models": [{"vendor": "BBL", "model": "Bambu Lab A1", "nozzle_diameter": "0.4"}], "presets": {"machine": "Bambu Lab A1 0.4 nozzle", "filaments": None}, **conf}
        json.dump(c, open(os.path.join(data, "OrcaSlicer.conf"), "w")); self.events, self.says = [], {}
        self.p = subprocess.Popen([os.path.join(ROOT, "tools", "pc.sh"), what, *(more or (data,))], env={**os.environ, "ORCA_PC_DATA": data}, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, text=True); self.about = self.answer()

    def answer(self, until=None):
        for line in self.p.stdout:
            kind, _, rest = line.partition(" ")
            if kind == "event":
                name, _, what = rest.partition(" "); self.events.append((name, json.loads(what)))
                if until and until(*self.events[-1]): return self.events[-1][1]
            elif kind == "ask": self.p.stdin.write(json.dumps(self.says) + "\n"); self.p.stdin.flush(); self.events.append(("ask", json.loads(rest)))
            elif not until:
                r = json.loads(line)
                if "ok" not in r: raise RuntimeError(line.strip())
                return r["ok"]
        raise RuntimeError("the engine ended")

    def __call__(self, command, **what): self.p.stdin.write(f"{command} {json.dumps(what)}\n"); self.p.stdin.flush(); return self.answer()
    def close(self): self.p.stdin.close(); return self.p.wait(20)


def main(model, out, machine="Bambu Lab A1 0.4 nozzle", *settings):
    data = tempfile.mkdtemp()
    try:
        with open(out + ".log", "w") as log:
            e = Engine(data, log); print("engine", e.about["version"])
            s = e("presets.state")
            if s["printer"]["name"] != machine: s = e("presets.select", type="printer", name=machine)
            print(" | ".join(str(s[k]["name"]) for k in ("printer", "print", "filament") if k in s))
            e("project.load", paths=[os.path.abspath(model)]); e("slice.start")
            r = e.answer(lambda name, x: name == "slice" and x.get("state") in ("done", "error", "canceled", "empty")); print({k: r[k] for k in list(r)[:12] if not isinstance(r[k], (dict, list))})
            e("slice.export_gcode", path=os.path.abspath(out))
            if os.environ.get("PROJECT"): e("project.save", path=os.path.abspath(os.environ["PROJECT"]))
            print(os.path.getsize(out), "bytes; ended with", e.close())
    finally: shutil.rmtree(data)


if __name__ == "__main__": main(*sys.argv[1:])
