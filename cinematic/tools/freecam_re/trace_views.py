# gdb script (freecam RE, effect FOV): once per second per view index, logs which camera object the render packer
# (main+0x272414, x2 = view index) reads through main+0xa164bc and that camera's eye (+0x0), FOV (+0x1f8) and
# 1/tan(FOV/2) (+0x1fc). Run with the freecam on and zoomed: a view whose FOV stays at the game's while the main
# view's follows the freecam is drawn with the game's projection. Lifted functions take the Cpu * in rdi.
import os
import struct
import time

import gdb

out = open(os.environ.get("TRACE_OUT", "trace-views.txt"), "w", buffering=1)
inf = gdb.selected_inferior()
last = {}
pending = {}


def u64(a):
    return struct.unpack("<Q", bytes(inf.read_memory(a, 8)))[0]


def f(a, n=1):
    return struct.unpack(f"<{n}f", bytes(inf.read_memory(a, 4 * n)))


class After(gdb.FinishBreakpoint):
    def __init__(self, cpu, idx):
        super().__init__(gdb.newest_frame(), internal=True)
        self.cpu, self.idx = cpu, idx

    def stop(self):
        try:
            view = u64(self.cpu)
            cam = u64(view + 0x90)
            out.write("%.2f view index %d: view %#x cam %#x eye (%.1f %.1f %.1f) fov %.2f 1/tan %.3f\n" %
                      (time.monotonic(), self.idx, view, cam, *f(cam, 3), *f(cam + 0x1f8), *f(cam + 0x1fc)))
        except gdb.MemoryError:
            pass
        return False

    def out_of_scope(self):
        pass


class Packer(gdb.Breakpoint):
    def stop(self):
        cpu = int(gdb.parse_and_eval("$rdi"))
        pending[gdb.selected_thread().num] = u64(cpu + 16) & 0xffffffff   # x2: the view index
        return False


class Lookup(gdb.Breakpoint):
    def stop(self):
        caller = gdb.newest_frame().older()
        if caller is None or caller.name() != "f_7000272414":
            return False
        idx = pending.get(gdb.selected_thread().num, -1)
        now = time.monotonic()
        if now - last.get(idx, 0) < 1.0:
            return False
        last[idx] = now
        After(int(gdb.parse_and_eval("$rdi")), idx)
        return False


gdb.execute("set pagination off")
gdb.execute("set confirm off")
gdb.execute("handle all nostop noprint pass")
gdb.execute("starti")
Packer("f_7000272414", internal=True)
Lookup("f_7000a164bc", internal=True)
gdb.execute("continue")
