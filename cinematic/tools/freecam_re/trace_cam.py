# gdb script (freecam RE, Task 3, stage 3): once per second each, logs
#   - main+0xa17c6c (camera update): the view (x0), its camera *(view+0x90), the caller chain, and after it returns
#     the camera's +0x10, +0xa0 and view-matrix translation (+0xe0);
#   - main+0x272414 (render packer): the camera it reads (*(a164bc result + 0x90)) and the same fields;
#   - main+0xa19200 (render-side copy): x0, x1, x2 (dst, src, size if it is a memcpy-like call) and the chain.
# Lifted functions take the Cpu * in rdi; guest x[n] is at offset 8 * n.
import os
import struct
import time

import gdb

out = open(os.environ.get("TRACE_OUT", "trace-cam.txt"), "w", buffering=1)
inf = gdb.selected_inferior()
last = {}


def u64(a):
    return struct.unpack("<Q", bytes(inf.read_memory(a, 8)))[0]


def f3(a):
    return "(%.2f %.2f %.2f)" % struct.unpack("<3f", bytes(inf.read_memory(a, 12)))


def due(key, period=1.0):
    now = time.monotonic()
    if now - last.get(key, 0) < period:
        return False
    last[key] = now
    return True


def chain(n=6):
    c, f = [], gdb.newest_frame().older()
    while f is not None and len(c) < n:
        c.append(f.name() or hex(f.pc()))
        f = f.older()
    return " <- ".join(c)


def cam_fields(cam):
    return f"+0x10 {f3(cam + 0x10)} +0xa0 {f3(cam + 0xa0)} view.t {f3(cam + 0xe0)} quat+0x120 {f3(cam + 0x120)} mode {u64(cam + 0x130) & 0xffffffff:#x}"


class After(gdb.FinishBreakpoint):
    def __init__(self, cpu, tag, view_from_x0):
        super().__init__(gdb.newest_frame(), internal=True)
        self.cpu, self.tag, self.view_from_x0 = cpu, tag, view_from_x0

    def stop(self):
        try:
            view = u64(self.cpu) if self.view_from_x0 else self.view_from_x0
            cam = u64(view + 0x90)
            out.write(f"{time.monotonic():.2f} {self.tag} after: view {view:#x} cam {cam:#x} {cam_fields(cam)}\n")
        except gdb.MemoryError:
            pass
        return False

    def out_of_scope(self):
        pass


class Update(gdb.Breakpoint):
    def stop(self):
        if not due("update"):
            return False
        cpu = int(gdb.parse_and_eval("$rdi"))
        view = u64(cpu)
        try:
            cam = u64(view + 0x90)
            out.write(f"{time.monotonic():.2f} update before: view {view:#x} cam {cam:#x} {cam_fields(cam)} | {chain()}\n")
        except gdb.MemoryError:
            return False
        After(cpu, "update", view)
        return False


class Lookup(gdb.Breakpoint):
    def stop(self):
        caller = gdb.newest_frame().older()
        if caller is None or caller.name() != "f_7000272414" or not due("packer"):
            return False
        After(int(gdb.parse_and_eval("$rdi")), "packer", 0)
        return False


class LookAt(gdb.Breakpoint):
    calls = 0

    def stop(self):
        LookAt.calls += 1
        if due("lookat"):
            out.write(f"{time.monotonic():.2f} lookat a18618 ({LookAt.calls} calls so far) | {chain()}\n")
        return False


class Copy(gdb.Breakpoint):
    def stop(self):
        if not due("copy"):
            return False
        cpu = int(gdb.parse_and_eval("$rdi"))
        out.write(f"{time.monotonic():.2f} copy a19200: x0 {u64(cpu):#x} x1 {u64(cpu + 8):#x} x2 {u64(cpu + 16):#x} | {chain()}\n")
        return False


gdb.events.exited.connect(lambda e: out.flush())
gdb.execute("set pagination off")
gdb.execute("set confirm off")
gdb.execute("handle all nostop noprint pass")
gdb.execute("starti")
Update("f_7000a17c6c", internal=True)
Lookup("f_7000a164bc", internal=True)
Copy("f_7000a19200", internal=True)
LookAt("f_7000a18618", internal=True)
gdb.execute("continue")
