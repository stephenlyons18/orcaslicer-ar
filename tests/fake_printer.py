#!/usr/bin/env python3
"""A Bambu printer on this computer: MQTT and FTPS inside TLS, as the real ones speak them, and their bad days.
usage: fake_printer.py <empty folder> [port for files, else any]. Prints "<mqtt port> <ftps port> <control port>". Nothing of a real printer is in here.
Control, one line each: code|cert|report <json>|drop|deaf|full|cut|mute|plain on/off, got (commands), files, inside (what the sent .3mf files hold), logins, resumed, reset."""
import hashlib, io, json, os, socket, ssl, subprocess, sys, threading, zipfile

SERIAL, CODE, DIR, DATA = "FAKE00A000000001", "12345678", sys.argv[1], int((sys.argv + ["0"])[2])
FULL = {"print": {"command": "push_status", "msg": 0, "sequence_id": "1", "gcode_state": "IDLE", "mc_percent": 0, "nozzle_temper": 24.5, "nozzle_target_temper": 0, "bed_temper": 22,
                  "bed_target_temper": 0, "nozzle_diameter": "0.4", "wifi_signal": "-45dBm", "layer_num": 0, "total_layer_num": 0, "print_error": 0, "hms": [],
                  "ams": {"tray_now": "255", "ams": [{"id": "0", "humidity": "4", "tray": [{"id": "0", "tray_type": "PLA", "tray_color": "00AE42FF", "remain": 80}, {"id": "1"}]}]},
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
        self.code, self.cert, self.drop, self.deaf, self.full, self.cut, self.mute, self.plain = CODE, "good", 0, False, False, False, False, False
        self.got, self.files, self.logins, self.resumed, self.clients = [], {}, [], 0, []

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
                    elif j.get("info", {}).get("command") == "get_version": self.report(s, {"info": {"command": "get_version", "module": [{"name": "ota", "sw_ver": "01.02.03.04"}]}})
                    else: self.got.append(j)
        except (OSError, ValueError, IndexError): pass
        finally:
            if s in self.clients: self.clients.remove(s)
            s.close()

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
                    listener = socket.create_server(("127.0.0.1", DATA)); p = listener.getsockname()[1]; say(f"227 Entering Passive Mode (10,9,8,7,{p >> 8},{p & 255}).")      # a wrong address, as behind a router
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
                elif c == "SIZE": say(f"213 {len(self.files[a])}" if a in self.files else "550 no")
                elif c == "DELE": self.files.pop(a, None); say("250 gone")
                elif c == "QUIT": say("221 bye"); return
                else: say("502 what?")
        except (OSError, ValueError, AssertionError): pass
        finally: s.close()

    # ---- what the test wants
    def control(self, s):
        f = s.makefile("rw")
        for line in f:
            c, _, a = line.strip().partition(" ")
            if c == "reset": [k.close() for k in list(self.clients)]; self.reset(); r = "ok"
            elif c in ("code", "cert"): setattr(self, c, a); r = "ok"
            elif c in ("deaf", "full", "cut", "mute", "plain"): setattr(self, c, a == "on"); r = "ok"
            elif c == "report": [self.report(k, a.encode()) for k in list(self.clients)]; r = "ok"
            elif c == "drop":
                for k in list(self.clients): k.shutdown(socket.SHUT_RDWR)
                r = "ok"
            elif c == "got": r = json.dumps(self.got)
            elif c == "files": r = json.dumps({k: [len(v), hashlib.md5(v).hexdigest()] for k, v in self.files.items()})
            elif c == "inside": r = json.dumps({k: zipfile.ZipFile(io.BytesIO(v)).namelist() for k, v in self.files.items() if k.endswith(".3mf")})
            elif c == "logins": r = json.dumps(self.logins)
            elif c == "resumed": r = str(self.resumed)
            else: r = "what?"
            f.write(r + "\n"); f.flush()


def serve(handler, p=None):
    l = socket.create_server(("127.0.0.1", 0))
    def loop():
        while True:
            s, _ = l.accept()
            if p and p.deaf: held.append(s); continue             # accepts and says nothing
            threading.Thread(target=handler, args=(s,), daemon=True).start()
    held = []; threading.Thread(target=loop, daemon=True).start(); return l.getsockname()[1]


if __name__ == "__main__":
    certificates(); p = Printer(); print(serve(p.mqtt, p), serve(p.ftps, p), serve(p.control), flush=True); threading.Event().wait()
