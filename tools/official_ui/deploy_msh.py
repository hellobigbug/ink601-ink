# -*- coding: utf-8 -*-
"""Deploy the BC-601 UI package from /sd0/ui_build to the internal FS over msh.

Usage (device must be running the official firmware, msh on COM8):
    python deploy_msh.py backup
    python deploy_msh.py install [--no-reboot]
    python deploy_msh.py rollback [--no-reboot]
    python deploy_msh.py verify

Install layout expected on the TF card (copy from _epui_build/stage):
    /sd0/ui_build/settings.epui      9476
    /sd0/ui_build/toolbar.epui       1910
    /sd0/ui_build/quick_panel.epui   4337
    /sd0/ui_build/main.so            543180
"""
import serial, time, sys, os
try:
    sys.stdout.reconfigure(errors="replace")
except Exception:
    pass

PORT = "COM8"
BAUD = 1000000

PAGE_DIR = "/dyn/dynamic_app/app/main/external/epdui/zh_cn"
INST_DIR = "/dyn/dynamic_app/app/installer"
BAK_DIR = "/sd0/bak_ui"
SRC_DIR = "/sd0/ui_build"

PAGES = {
    "settings.epui": 9476,
    "toolbar.epui": 1910,
    "quick_panel.epui": 4337,
}
MAIN = ("main.so", 543180)


class Msh:
    def __init__(self):
        self.s = serial.Serial(PORT, BAUD, timeout=0.3)
        self.s.write(b"\r\n")
        time.sleep(0.6)
        self.s.reset_input_buffer()

    def run(self, cmd, wait=1.5, quiet=False):
        self.s.reset_input_buffer()
        self.s.write((cmd + "\r\n").encode())
        self.s.flush()
        end = time.time() + wait
        buf = b""
        while time.time() < end:
            n = self.s.in_waiting
            if n:
                buf += self.s.read(n)
                if b"msh /" in buf[-80:] and (b">" in buf[-80:]):
                    break
            else:
                time.sleep(0.03)
        out = buf.decode("utf-8", "replace")
        if not quiet:
            print(">>>", cmd)
            print(out)
        return out

    def size(self, dirpath, name, wait=1.5):
        out = self.run("ls %s" % dirpath, wait=wait, quiet=True)
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 2 and parts[0].lower() == name.lower() and parts[1].isdigit():
                return int(parts[1])
        return None

    def wait_size(self, dirpath, name, expect, timeout=60.0):
        end = time.time() + timeout
        got = None
        while time.time() < end:
            got = self.size(dirpath, name, wait=1.5)
            if got == expect:
                return got
            time.sleep(1.0)
        return got

    def close(self):
        self.s.close()


def backup(m):
    m.run("mkdir " + BAK_DIR, wait=1.0)
    m.run("cd " + PAGE_DIR, wait=0.8)
    for name in ("settings.epui", "toolbar.epui"):
        m.run("cp %s %s/%s" % (name, BAK_DIR, name), wait=4.0)
    m.run("cd " + INST_DIR, wait=0.8)
    m.run("cp main.so %s/main.so" % BAK_DIR, wait=4.0)
    for name, expect in (("settings.epui", 7590), ("toolbar.epui", 1884), ("main.so", 543180)):
        got = m.wait_size(BAK_DIR, name, expect, timeout=90.0)
        print("backup %-14s %r (expect %d)" % (name, got, expect))
    print("backup done ->", BAK_DIR)


def _put(m, src_name, dst_dir, dst_name, expect):
    m.run("cd " + dst_dir, wait=0.8)
    m.run("cp %s/%s %s.new" % (SRC_DIR, src_name, dst_name), wait=max(2.0, expect / 30000.0))
    got = m.wait_size(dst_dir, dst_name + ".new", expect, timeout=90.0)
    if got != expect:
        print("!! stage copy size %s != %d (got %r)" % (dst_name, expect, got))
        return False
    m.run("rm %s" % dst_name, wait=1.0)
    m.run("mv %s.new %s" % (dst_name, dst_name), wait=1.5)
    got = m.wait_size(dst_dir, dst_name, expect, timeout=15.0)
    if got != expect:
        print("!! final size %s != %d (got %r)" % (dst_name, expect, got))
        return False
    print("ok", dst_dir + "/" + dst_name, got)
    return True


def install(m, reboot=True):
    ok = True
    for name, size in PAGES.items():
        ok &= _put(m, name, PAGE_DIR, name, size)
    ok &= _put(m, MAIN[0], INST_DIR, MAIN[0], MAIN[1])
    if ok and reboot:
        m.run("reboot", wait=1.0)
    return ok


def rollback(m, reboot=True):
    ok = True
    for name, expect in (("settings.epui", 7590), ("toolbar.epui", 1884)):
        m.run("cd " + PAGE_DIR, wait=0.8)
        m.run("cp %s/%s %s.new" % (BAK_DIR, name, name), wait=4.0)
        got = m.wait_size(PAGE_DIR, name + ".new", expect, timeout=30.0)
        m.run("rm %s" % name, wait=1.0)
        m.run("mv %s.new %s" % (name, name), wait=1.5)
        got = m.wait_size(PAGE_DIR, name, expect, timeout=15.0)
        print("restored", name, got)
        ok &= got == expect
    m.run("cd " + INST_DIR, wait=0.8)
    m.run("cp %s/main.so main.new" % BAK_DIR, wait=4.0)
    m.wait_size(INST_DIR, "main.new", MAIN[1], timeout=90.0)
    m.run("rm main.so", wait=1.0)
    m.run("mv main.new main.so", wait=2.0)
    got = m.wait_size(INST_DIR, "main.so", MAIN[1], timeout=15.0)
    print("restored main.so", got)
    ok &= got == MAIN[1]
    # quick_panel is additive: remove it if present
    m.run("cd " + PAGE_DIR, wait=0.8)
    m.run("rm quick_panel.epui", wait=1.0)
    if ok and reboot:
        m.run("reboot", wait=1.0)
    return ok


def verify(m):
    for name, size in PAGES.items():
        got = m.size(PAGE_DIR, name, wait=2.0)
        print("PAGE %-18s %r (expect %d)" % (name, got, size))
    got = m.size(INST_DIR, "main.so", wait=2.0)
    print("MAIN main.so          %r (expect %d)" % (got, MAIN[1]))


def main(argv):
    action = argv[1] if len(argv) > 1 else "verify"
    reboot = "--no-reboot" not in argv
    m = Msh()
    try:
        if action == "backup":
            backup(m)
        elif action == "install":
            sys.exit(0 if install(m, reboot) else 1)
        elif action == "rollback":
            sys.exit(0 if rollback(m, reboot) else 1)
        elif action == "verify":
            verify(m)
        else:
            print(__doc__)
    finally:
        m.close()


if __name__ == "__main__":
    main(sys.argv)
