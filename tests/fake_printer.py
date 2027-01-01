#!/usr/bin/env python3
"""A Bambu printer on this computer: MQTT and FTPS inside TLS, as the real ones speak them, and their bad days.
usage: fake_printer.py <empty folder> [port for files, else any] [serial]. Prints "<mqtt port> <ftps port> <control port> <camera port> <video port>". Nothing of a real printer is in here.
Control, one line each: code|cert|report <json>|drop|deaf|full|cut|mute|plain, live (it reacts to what the Device tab sends) on/off, dark (Liveview off), basic, h265, holes (lost packets) on/off, drop_video, asked (of the video), got (commands), files, inside (what the sent .3mf files hold), logins, resumed, reset."""
import base64, copy, hashlib, io, json, os, re, select, socket, ssl, subprocess, sys, threading, time, zipfile

CODE, DIR, DATA, SERIAL = "12345678", sys.argv[1], int((sys.argv + ["0"])[2]), sys.argv[3] if len(sys.argv) > 3 else "FAKE00A000000001"
AT = os.environ.get("PRINTER_AT", "127.0.0.1")      # where it listens; its control port is always here
PICTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "camera.jpg")
# ours: ffmpeg -f lavfi -i testsrc2=size=640x360:rate=10:duration=2 -pix_fmt yuv420p -c:v libx264 -profile:v high -preset veryslow -tune zerolatency -crf 38 -g 10 -keyint_min 10 -sc_threshold 0
# -x264-params slices=2:sliced-threads=0 -bsf:v filter_units=remove_types=6 -f h264 camera.h264: 20 pictures in two slices each, every tenth stands alone
VIDEO = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "camera.h264")
FULL = {"print": {"command": "push_status", "msg": 0, "sequence_id": "1", "gcode_state": "IDLE", "mc_percent": 0, "nozzle_temper": 24.5, "nozzle_target_temper": 0, "bed_temper": 22,
                  "bed_target_temper": 0, "nozzle_diameter": "0.4", "nozzle_type": "stainless_steel", "wifi_signal": "-45dBm", "layer_num": 0, "total_layer_num": 0, "print_error": 0, "hms": [],
                  "cali_version": 0, "ams": {"tray_now": "255", "tray_exist_bits": "1", "ams": [{"id": "0", "humidity": "4", "tray": [{"id": "0", "tray_type": "PLA", "tray_info_idx": "GFA00", "tray_color": "00AE42FF", "remain": 80, "nozzle_temp_min": "190", "nozzle_temp_max": "230", "tag_uid": "0000000000000000"}, {"id": "1"}]}]},
                  "cooling_fan_speed": "0", "big_fan1_speed": "0", "big_fan2_speed": "0", "lights_report": [{"node": "chamber_light", "mode": "on"}], "home_flag": 256 | 7 << 17, "spd_lvl": 2, "ams_status": 0,
                  "vt_tray": {"id": "254", "tray_type": "PETG", "tray_color": "FFFFFFFF"}}}


def run(*a): subprocess.run(["openssl", *a], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=DIR)


def certificates():
    """A maker's root, a printer's certificate signed by it with the serial as its name, and an impostor with the same name."""
    run("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "ca.key", "-out", "ca.pem", "-days", "30", "-subj", "/O=Fake Printers/CN=FAKE CA")
    run("req", "-newkey", "rsa:2048", "-nodes", "-keyout", "good.key", "-out", "good.csr", "-subj", f"/CN={SERIAL}")
    run("x509", "-req", "-in", "good.csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial", "-out", "good.pem", "-days", "30")
    run("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", "other.key", "-out", "other.pem", "-days", "30", "-subj", f"/CN={SERIAL}")


class Printer:
    def __init__(self): self.lock = threading.Lock(); self.reset()

    def reset(self):
        self.code, self.cert, self.drop, self.deaf, self.full, self.cut, self.mute, self.plain, self.live = CODE, "good", 0, False, False, False, False, False, False
        self.dark = self.basic = self.h265 = self.holes = False; self.asked, self.viewers = [], []
        self.got, self.files, self.logins, self.resumed, self.clients = [], {}, [], 0, []; self.state = copy.deepcopy(FULL["print"])

    def context(self):
        c = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); c.load_cert_chain(f"{DIR}/{self.cert}.pem", f"{DIR}/{self.cert}.key"); return c

    # ---- MQTT
    def mqtt(self, raw):
        if self.plain: raw.sendall(b"HTTP/1.0 400 no\r\n\r\n"); raw.close(); return
        try: s = self.context().wrap_socket(raw, server_side=True)
        except (ssl.SSLError, OSError): return
        try:
            kind, b = self.packet(s)
            if kind != 1: return
            i = 10; fields = []
            while i < len(b): n = b[i] << 8 | b[i + 1]; fields.append(b[i + 2:i + 2 + n].decode()); i += 2 + n
            self.logins.append(fields[1:])
            if self.mute: self.packet(s); return
            if fields[1:] != ["bblp", self.code]: s.sendall(b"\x20\x02\x00\x05"); return
            s.sendall(b"\x20\x02\x00\x00")
            while True:
                kind, b = self.packet(s)
                if kind == 8:
                    assert b[4:-1].decode() == f"device/{SERIAL}/report", b
                    s.sendall(b"\x90\x03" + b[:2] + b"\x00"); self.clients.append(s)
                elif kind == 12: s.sendall(b"\xd0\x00")
                elif kind == 14: return
                elif kind == 3:
                    n = b[0] << 8 | b[1]; assert b[2:2 + n].decode() == f"device/{SERIAL}/request", b; j = json.loads(b[2 + n:])
                    if j.get("pushing", {}).get("command") == "pushall": self.report(s, FULL)
                    elif j.get("info", {}).get("command") == "get_version": self.report(s, {"info": {"command": "get_version", "module": [{"name": "ota", "sw_ver": "01.02.03.04", "sn": SERIAL}, {"name": "ams/0", "sw_ver": "00.00.06.49", "sn": "FAKEAMS0000001"}, {"name": "mc", "sw_ver": "00.00.31.80"}]}})
                    else:
                        self.got.append(j); r = self.reacts(j)
                        if r and self.live: self.report(s, {"print": {"command": "push_status", "msg": 1, **r}})
        except (OSError, ValueError, IndexError): pass
        finally:
            if s in self.clients: self.clients.remove(s)
            s.close()

    def reacts(self, j):
        """What a printer reports after a command of the Device tab."""
        p = j.get("print", {})
        if p.get("command") == "print_option":
            for k, bit in (("auto_recovery", 4), ("sound_enable", 17), ("filament_tangle_detect", 20)):
                if k in p: self.state["home_flag"] = self.state["home_flag"] & ~(1 << bit) | p[k] << bit
            return {"home_flag": self.state["home_flag"]}
        if "xcam" in j: x = self.state.setdefault("xcam", {}); x[j["xcam"]["module_name"]] = j["xcam"]["control"]; return {"xcam": x}
        if p.get("command") == "ams_filament_setting":
            t = {k: p[k] for k in ("tray_info_idx", "tray_type", "tray_color")} | {k: str(p[k]) for k in ("nozzle_temp_min", "nozzle_temp_max")}
            if p["ams_id"] == 255: self.state["vt_tray"].update(t); return {"vt_tray": self.state["vt_tray"]}
            self.state["ams"]["ams"][p["ams_id"]]["tray"][p["slot_id"]].update(t); return {"ams": {"ams": self.state["ams"]["ams"]}}
        g = j.get("print", {}).get("param", "") if j.get("print", {}).get("command") == "gcode_line" else ""; m = re.match(r"M10([46]) (?:P(\d) )?S(\d+)|M(140) S(\d+)", g)
        if "led_mode" in j.get("system", {}): return {"lights_report": [{"node": "chamber_light", "mode": j["system"]["led_mode"]}]}
        if g.startswith("G28"): self.state["home_flag"] |= 7; return {"home_flag": self.state["home_flag"]}
        if m and m[4]: return {"bed_target_temper": int(m[5]), "bed_temper": int(m[5])}
        if m and m[1] == "4": return {"nozzle_target_temper": int(m[3]), "nozzle_temper": int(m[3])}
        if m: return {{"1": "cooling_fan_speed", "2": "big_fan1_speed", "3": "big_fan2_speed"}[m[2]]: str(-(-int(m[3]) * 15 // 255))}
        if j.get("print", {}).get("command") == "skip_objects": return {"s_obj": j["print"]["obj_list"]}
        if j.get("print", {}).get("command") == "ams_change_filament": return {"ams": {"tray_now": str(j["print"]["target"])}}

    @staticmethod
    def packet(s):
        def read(n):
            r = b""
            while len(r) < n:
                k = s.recv(n - len(r))
                if not k: raise OSError("closed")
                r += k
            return r
        head = read(1)[0]; n = shift = 0
        while True:
            c = read(1)[0]; n |= (c & 127) << shift; shift += 7
            if not c & 128: return head >> 4, read(n)

    @staticmethod
    def report(s, j, pieces=1):
        body = json.dumps(j).encode() if not isinstance(j, bytes) else j; t = f"device/{SERIAL}/report".encode(); b = len(t).to_bytes(2, "big") + t + body; n, k = len(b), b""
        while True:
            k += bytes([n & 127 | (128 if n > 127 else 0)]); n >>= 7
            if not n: break
        s.sendall(b"\x30" + k + b)

    # ---- FTPS
    def ftps(self, raw):
        try: s = self.context().wrap_socket(raw, server_side=True)
        except (ssl.SSLError, OSError): return
        context = s.context; f = s.makefile("rwb"); say = lambda t: (f.write(t.encode() + b"\r\n"), f.flush()); ok = False; listener = None
        try:
            say("220-hello"); say("220 (fake)")
            for line in f:
                c, _, a = line.decode().strip().partition(" ")
                if c == "USER": user = a; say("331 password")
                elif c == "PASS":
                    self.logins.append([user, a]); ok = [user, a] == ["bblp", self.code]; say("230 in" if ok else "530 Login incorrect.")
                    if not ok: return
                elif not ok: say("530 no")
                elif c in ("PBSZ", "PROT", "TYPE"): say("200 ok")
                elif c == "PASV":
                    listener = socket.create_server((AT, DATA)); p = listener.getsockname()[1]; say(f"227 Entering Passive Mode (10,9,8,7,{p >> 8},{p & 255}).")      # a wrong address, as behind a router
                elif c == "STOR":
                    if self.full: say("552 full"); listener.close(); continue
                    say("150 go"); d, _ = listener.accept(); listener.close(); d = context.wrap_socket(d, server_side=True)
                    if not d.session_reused: say("522 SSL connection failed: session reuse required"); d.close(); continue
                    self.resumed += 1; data = b""
                    while True:
                        try: k = d.recv(65536)
                        except OSError: break
                        if not k: break
                        data += k
                        if self.cut and len(data) > 100000: d.close(); s.close(); return
                    self.files[a] = data; say("226 done")
                    # some printers never answer the end of the data connection: neither does this one
                elif c == "RETR":
                    if a not in self.files: say("550 no"); listener.close(); continue
                    say("150 go"); d, _ = listener.accept(); listener.close(); d = context.wrap_socket(d, server_side=True)
                    if not d.session_reused: say("522 SSL connection failed: session reuse required"); d.close(); continue
                    d.sendall(self.files[a][:100000] if self.cut else self.files[a]); d.close(); say("226 done")
                elif c == "SIZE": say(f"213 {len(self.files[a])}" if a in self.files else "550 no")
                elif c == "DELE": self.files.pop(a, None); say("250 gone")
                elif c == "QUIT": say("221 bye"); return
                else: say("502 what?")
        except (OSError, ValueError, AssertionError): pass
        finally: s.close()

    # ---- the camera of a P1 or A1
    def camera(self, raw):
        try: s = self.context().wrap_socket(raw, server_side=True)
        except (ssl.SSLError, OSError): return
        try:
            b = b""
            while len(b) < 80:
                k = s.recv(80 - len(b))
                if not k: return
                b += k
            who, code = b[16:48].rstrip(b"\0").decode(), b[48:80].rstrip(b"\0").decode(); self.logins.append([who, code, "camera"])
            if b[:16] != bytes.fromhex("40000000003000000000000000000000") or [who, code] != ["bblp", self.code]: return
            jpeg = open(PICTURE, "rb").read()
            while True:
                for part in (len(jpeg).to_bytes(4, "little") + bytes.fromhex("000000000100000000000000"), jpeg[:3000], jpeg[3000:]): s.sendall(part)
                time.sleep(0.3)
        except OSError: pass
        finally: s.close()

    # ---- the camera of an X1, P2S or H2: RTSP inside TLS, the video (H.264 over RTP) in the same connection
    def rtsp(self, raw):
        if self.dark: raw.close(); return
        try: s = self.context().wrap_socket(raw, server_side=True)
        except (ssl.SSLError, OSError): return
        md5 = lambda t: hashlib.md5(t.encode()).hexdigest(); nonce, realm, base, b, play, heard = os.urandom(8).hex(), 'Fake \\"Camera\\"', "rtsps://127.0.0.1/streaming/live/1/", b"", None, time.time(); self.viewers.append(s)
        want = f'Basic realm="{realm}"' if self.basic else f'Digest realm="{realm}", nonce="{nonce}"'
        def right(method, url, a):
            if self.basic: return a == "Basic " + base64.b64encode(f"bblp:{self.code}".encode()).decode()
            v = dict(re.findall(r'(\w+)="((?:[^"\\]|\\.)*)"', a)); return a.startswith("Digest ") and v.get("nonce") == nonce and v.get("uri") == url and v.get("response") == md5(md5(f'bblp:{realm}:{self.code}'.replace("\\", "")) + f":{nonce}:" + md5(f"{method}:{url}"))
        try:
            while True:
                while b"\r\n\r\n" not in b:
                    if play: s.sendall(next(play))
                    if not play or select.select([s], [], [], 0.05)[0]:
                        k = s.recv(65536)
                        if not k: return
                        b += k
                    if time.time() - heard > 2.5 and play: return                       # it said "timeout=2"
                q, _, b = b.partition(b"\r\n\r\n"); q = q.decode().split("\r\n"); method, url, _ = q[0].split(" "); h = {k.lower(): v for k, v in (l.split(": ", 1) for l in q[1:])}; heard = time.time()
                self.asked.append(q); code, more, body = 200, [], ""
                if method == "OPTIONS": more = ["Public: OPTIONS, DESCRIBE, SETUP, TEARDOWN, PLAY, GET_PARAMETER"]
                elif not right(method, url, h.get("authorization", "")): code, more = 401, ["WWW-Authenticate: " + want]
                elif method == "DESCRIBE":
                    sps, pps = [base64.b64encode(n).decode() for n in units()[:2]]; more = ["Content-Base: " + base, "Content-Type: application/sdp"]
                    body = "v=0\r\ns=fake\r\na=control:*\r\nm=audio 0 RTP/AVP 97\r\na=control:track0\r\nm=video 0 RTP/AVP 96\r\n" + ("a=rtpmap:96 H265/90000\r\n" if self.h265 else f"a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1;profile-level-id=64001E;sprop-parameter-sets={sps},{pps}\r\n") + "a=control:track1\r\n"
                elif method == "SETUP": code, more = (200, ["Transport: RTP/AVP/TCP;unicast;interleaved=2-3", "Session: 5E55;timeout=2"]) if url == base + "track1" and "interleaved=0-1" in h["transport"] else (461, [])
                elif h.get("session") != "5E55": code = 454
                s.sendall("\r\n".join([f"RTSP/1.0 {code} so", "CSeq: " + h["cseq"], *more, *([f"Content-Length: {len(body)}"] if body else []), "", body]).encode())
                if method == "PLAY" and code == 200: play = self.packets()
                if method == "TEARDOWN": return
        except (OSError, ValueError, KeyError): pass
        finally: self.viewers = [k for k in self.viewers if k is not s]; s.close()

    def packets(self):
        """The clip over and over, a picture at a time, as packets of channel 2; the numbers and the clock run over soon."""
        seq, clock, pictures = 65500, 2 ** 32 - 30000, [[]]
        for n in units():
            if n[0] & 31 in (7, 1, 5) and pictures[-1] and pictures[-1][-1][0] & 31 in (1, 5) and (n[0] & 31 == 7 or n[1] & 128): pictures.append([])
            pictures[-1].append(n)
        while True:
            for p in pictures:
                parts = [b"\x78" + b"".join(len(n).to_bytes(2, "big") + n for n in p[:2])] if p[0][0] & 31 == 7 else []
                for n in p[2 if parts else 0:]:
                    if len(n) <= 1000: parts.append(n); continue
                    c = [n[i:i + 1000] for i in range(1, len(n), 1000)]; parts += [bytes([n[0] & 0xE0 | 28, n[0] & 31 | (128 if i == 0 else 0) | (64 if i == len(c) - 1 else 0)]) + k for i, k in enumerate(c)]
                r = b"$\x03\x00\x08" + b"\x80\xc9\0\1\0\0\0\7"                    # a report of the sender
                for i, k in enumerate(parts):
                    seq = (seq + 1) % 65536; k = bytes([0x80, 96 | (128 if i == len(parts) - 1 else 0)]) + seq.to_bytes(2, "big") + clock.to_bytes(4, "big") + b"\0\0\0\7" + k
                    if not (self.holes and seq % 9 == 0): r += b"$\x02" + len(k).to_bytes(2, "big") + k
                clock = (clock + 9000) % 2 ** 32; yield r

    # ---- what the test wants
    def control(self, s):
        f = s.makefile("rw")
        for line in f:
            c, _, a = line.strip().partition(" ")
            if c == "reset": [k.close() for k in list(self.clients)]; self.reset(); r = "ok"
            elif c in ("code", "cert"): setattr(self, c, a); r = "ok"
            elif c in ("deaf", "full", "cut", "mute", "plain", "live", "dark", "basic", "h265", "holes"): setattr(self, c, a == "on"); r = "ok"
            elif c == "report": [self.report(k, a.encode()) for k in list(self.clients)]; r = "ok"
            elif c == "drop":
                for k in list(self.clients): k.shutdown(socket.SHUT_RDWR)
                r = "ok"
            elif c == "drop_video":
                for k in list(self.viewers): k.shutdown(socket.SHUT_RDWR)
                r = "ok"
            elif c == "asked": r = json.dumps(self.asked)
            elif c == "got": r = json.dumps(self.got)
            elif c == "files": r = json.dumps({k: [len(v), hashlib.md5(v).hexdigest()] for k, v in self.files.items()})
            elif c == "inside": r = json.dumps({k: zipfile.ZipFile(io.BytesIO(v)).namelist() for k, v in self.files.items() if k.endswith(".3mf")})
            elif c == "copy": k, _, n = a.partition(" "); self.files[n] = self.files[k]; r = "ok"
            elif c == "logins": r = json.dumps(self.logins)
            elif c == "resumed": r = str(self.resumed)
            else: r = "what?"
            f.write(r + "\n"); f.flush()


def units(): return [n for n in re.split(b"\0\0\0?\1", open(VIDEO, "rb").read()) if n]


def serve(handler, p=None):
    l = socket.create_server((AT if p else "127.0.0.1", 0))
    def loop():
        while True:
            s, _ = l.accept()
            if p and p.deaf: held.append(s); continue             # accepts and says nothing
            threading.Thread(target=handler, args=(s,), daemon=True).start()
    held = []; threading.Thread(target=loop, daemon=True).start(); return l.getsockname()[1]


if __name__ == "__main__":
    certificates(); p = Printer(); print(serve(p.mqtt, p), serve(p.ftps, p), serve(p.control), serve(p.camera, p), serve(p.rtsp, p), flush=True); threading.Event().wait()
