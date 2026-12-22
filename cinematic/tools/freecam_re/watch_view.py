# gdb script (freecam RE, Task 3, stage 2): at the first call of main+0xa164bc (view lookup) from main+0x272414 (the
# render constant packer), reads the returned view (guest x0 after the call) and its camera object (*(view + 0x90)),
# logs both, then puts write watchpoints on the camera's matrix rows (+0xb0, +0x70) and the view's position (+0x100)
# and records each distinct writer call chain, as watch_camera.py does. Lifted functions take the Cpu * in rdi; guest
# x[n] is at offset 8 * n of it.
import os
import struct

import gdb

out_path = os.environ.get("WATCH_OUT", "watch-view.txt")
inf = gdb.selected_inferior()
seen = {}
info = []


def u64(a):
    return struct.unpack("<Q", bytes(inf.read_memory(a, 8)))[0]


def floats(a, n):
    return struct.unpack(f"<{n}f", bytes(inf.read_memory(a, 4 * n)))


def dump():
    with open(out_path, "w") as f:
        for line in info:
            f.write(line + "\n")
        for (name, chain), n in sorted(seen.items(), key=lambda kv: -kv[1]):
            f.write(f"{name} hits {n}: {' <- '.join(chain)}\n")


class Watch(gdb.Breakpoint):
    def __init__(self, addr, name):
        super().__init__(f"*(unsigned int *){addr:#x}", gdb.BP_WATCHPOINT, gdb.WP_WRITE, internal=True)
        self.name = name

    def stop(self):
        chain = []
        f = gdb.newest_frame()
        while f is not None and len(chain) < 7:
            chain.append(f.name() or hex(f.pc()))
            f = f.older()
        key = (self.name, tuple(chain))
        new = key not in seen
        seen[key] = seen.get(key, 0) + 1
        if new:
            dump()
        return False


class AfterLookup(gdb.FinishBreakpoint):
    def __init__(self, frame, cpu):
        super().__init__(frame, internal=True)
        self.cpu = cpu

    def stop(self):
        view = u64(self.cpu)
        cam = u64(view + 0x90)
        info.append(f"view {view:#x} camera {cam:#x}")
        info.append(f"view+0x100 {floats(view + 0x100, 3)}")
        info.append(f"camera+0x70 {floats(cam + 0x70, 16)}")
        info.append(f"camera+0xb0 {floats(cam + 0xb0, 16)}")
        Watch(cam + 0xb0, "camera+0xb0")
        Watch(cam + 0x7c, "camera+0x7c")
        Watch(view + 0x100, "view+0x100")
        dump()
        return False

    def out_of_scope(self):
        pass


class Lookup(gdb.Breakpoint):
    done = False

    def stop(self):
        if Lookup.done:
            return False
        caller = gdb.newest_frame().older()
        if caller is None or caller.name() != "f_7000272414":
            return False
        Lookup.done = True
        cpu = int(gdb.parse_and_eval("$rdi"))
        AfterLookup(gdb.newest_frame(), cpu)
        self.enabled = False
        return False


gdb.events.exited.connect(lambda e: dump())
gdb.execute("set pagination off")
gdb.execute("set confirm off")
gdb.execute("handle all nostop noprint pass")
gdb.execute("starti")
Lookup("f_7000a164bc", internal=True)
gdb.execute("continue")
