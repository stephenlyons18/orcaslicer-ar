#!/usr/bin/env python3
"""One project sliced by the app on the simulated headset and by the desktop's command line, compared line by line.
usage: ORCA_DESKTOP=<orca-slicer.exe> desktop_compare.py <adb.exe> <work folder on the Windows disk> <model.stl or project.3mf> [setting=value ...]
The app has to run on the simulator with an empty plate (tools/sim.sh start, install). The desktop gets its own data folder in the work
folder: the user's settings and projects are not touched."""
import json, os, shutil, subprocess, sys, time, zipfile
from sim_scenarios import App, bring, check, everything, file_menu, put
from gcode_compare import compare


def project(source, target, settings):
    """A copy of the project with other process settings. Orca takes only those that different_settings_to_system names."""
    with zipfile.ZipFile(source) as z, zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as o:
        for i in z.namelist():
            data = z.read(i)
            if i.endswith("project_settings.config"):
                c = json.loads(data); n = len(c["filament_settings_id"]) + 2; names = c.get("different_settings_to_system") or [""] * n
                for k, v in settings.items(): check(k in c, f"no setting {k}"); c[k] = [v] * len(c[k]) if isinstance(c[k], list) else v
                names[0] = ";".join(sorted(set(filter(None, names[0].split(";"))) | set(settings))); c["different_settings_to_system"] = names; c.setdefault("inherits_group", [""] * n)
                data = json.dumps(c, indent=4).encode()
            o.writestr(i, data)


def main(adb, work, source, *settings):
    s = App(adb, "quest3s", work); s.connect(10); folder = f"/sdcard/Android/media/{s.PACKAGE}/Models"; out = f"{work}/out"; shutil.rmtree(out, ignore_errors=True); os.makedirs(out)
    win = lambda p: subprocess.check_output(["wslpath", "-w", p], text=True).strip()
    def fetch(end, to):
        name = [f.strip() for f in s.adb("shell", "ls", folder).split("\n") if f.strip().endswith(end)][0]
        subprocess.run([adb, "-s", s.SERIAL, "pull", f"{folder}/{name}", f"{win(work)}\\{to}"], check=True, stdout=subprocess.DEVNULL); return f"{work}/{to}"
    def clear(): file_menu(s, "new"); time.sleep(1.2); s.tap(0.62, 0.626); time.sleep(1.2); check(everything(s)[5] == 0, "the plate is not empty")
    def keep(): time.sleep(0.8); s.tap(0.81, 0.83); time.sleep(3)
    s.controllers(); s.face(); s.tap(0.13, 0.081); time.sleep(0.6); clear()
    if not source.endswith(".3mf"): bring(s, "model" + os.path.splitext(source)[1], open(source, "rb").read()); s.adb("shell", f"rm -f {folder}/*"); file_menu(s, "save"); keep(); source = fetch(".3mf", "model.3mf"); clear()
    project(source, f"{work}/project.3mf", dict(a.split("=", 1) for a in settings)); put(s, "project.3mf", open(f"{work}/project.3mf", "rb").read())
    file_menu(s, "open"); time.sleep(1); s.tap(0.45, 0.264); time.sleep(3); check(everything(s)[5] > 0, "the project did not open"); s.adb("shell", f"rm -f {folder}/*")
    seen = s.log().count("slicing ended"); s.tap(0.805, 0.081); s.wait(lambda: s.log().count("slicing ended") > seen, 180, "the end of slicing"); time.sleep(1.5); s.tap(0.93, 0.081); keep(); ours = fetch(".gcode", "app.gcode")
    subprocess.run([os.environ["ORCA_DESKTOP"], "--datadir", win(work) + "\\data", "--debug", "2", "--slice", "0", "--outputdir", win(out), win(f"{work}/project.3mf")], cwd=work, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=300)
    return compare(ours, f"{out}/plate_1.gcode")


if __name__ == "__main__": sys.exit(0 if main(*sys.argv[1:]) else 1)
