# gdb script (freecam RE, Task 3, stage 4; WATCH_OFFS picks other fields): at the first call of main+0xa17c6c (camera update) whose view's camera has
# a perspective FOV, puts write watchpoints on that camera's +0x0 (position input), +0x70 (world matrix row 0),
# +0x100 (Euler angles) and +0x120 (quaternion), and records each distinct writer call chain. Lifted functions take
# the Cpu * in rdi; guest x[n] is at offset 8 * n.
import os
import struct

import gdb

out_path = os.environ.get("WATCH_OUT", "watch-inputs.txt")
inf = gdb.selected_inferior()
seen = {}
info = []


def u64(a):
    return struct.unpack("<Q", bytes(inf.read_memory(a, 8)))[0]


def f32(a):
    return struct.unpack("<f", bytes(inf.read_memory(a, 4)))[0]


def dump():
    with open(out_path, "w") as f:
        for line in info:
            f.write(line + "\n")
        for (name, chain), n in sorted(seen.items(), key=lambda kv: (kv[0][0], -kv[1])):
            f.write(f"{name} hits {n}: {' <- '.join(chain)}\n")


class Watch(gdb.Breakpoint):
    def __init__(self, addr, name):
        super().__init__(f"*(unsigned int *){addr:#x}", gdb.BP_WATCHPOINT, gdb.WP_WRITE, internal=True)
        self.name = name

    def stop(self):
        chain = []
        f = gdb.newest_frame()
        while f is not None and len(chain) < 8:
            chain.append(f.name() or hex(f.pc()))
            f = f.older()
        key = (self.name, tuple(chain))
        new = key not in seen
        seen[key] = seen.get(key, 0) + 1
        if new:
            dump()
        return False


class Update(gdb.Breakpoint):
    def stop(self):
        try:
            view = u64(int(gdb.parse_and_eval("$rdi")))
            cam = u64(view + 0x90)
            fov = f32(cam + 0x1f8)
        except gdb.MemoryError:
            return False
        if not 5 < fov < 150 or f32(cam + 0x4) == 0:   # wait for a scene camera that has a position
            return False
        info.append(f"view {view:#x} camera {cam:#x} fov {fov:.2f}")
        offs = os.environ.get("WATCH_OFFS")   # comma-separated hex offsets of the camera object, else the defaults
        fields = [(int(o, 16), "+" + o) for o in offs.split(",")] if offs else \
            [(0x0, "+0x0 pos"), (0x70, "+0x70 world"), (0x100, "+0x100 euler"), (0x120, "+0x120 quat")]
        for off, name in fields:
            Watch(cam + off, name)
        self.enabled = False
        dump()
        return False


gdb.events.exited.connect(lambda e: dump())
gdb.execute("set pagination off")
gdb.execute("set confirm off")
gdb.execute("handle all nostop noprint pass")
gdb.execute("starti")
Update("f_7000a17c6c", internal=True)
gdb.execute("continue")
