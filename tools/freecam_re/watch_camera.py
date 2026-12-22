# gdb script (freecam RE, Task 3): hardware write watchpoints on guest addresses given in WATCH (env, comma-separated
# hex), recording each distinct writer call chain (lifted functions are named f_<guest address>) without stopping.
# Writes the summary to WATCH_OUT whenever a new chain appears.
import os
import gdb

out_path = os.environ.get("WATCH_OUT", "watch-out.txt")
addrs = [int(a, 16) for a in os.environ["WATCH"].split(",") if a]
seen = {}


def dump():
    with open(out_path, "w") as f:
        for (addr, chain), n in sorted(seen.items(), key=lambda kv: -kv[1]):
            f.write(f"{addr:#x} hits {n}: {' <- '.join(chain)}\n")


class Watch(gdb.Breakpoint):
    def __init__(self, addr):
        super().__init__(f"*(unsigned int *){addr:#x}", gdb.BP_WATCHPOINT, gdb.WP_WRITE, internal=True)
        self.addr = addr

    def stop(self):
        chain = []
        f = gdb.newest_frame()
        while f is not None and len(chain) < 6:
            chain.append(f.name() or hex(f.pc()))
            f = f.older()
        key = (self.addr, tuple(chain))
        new = key not in seen
        seen[key] = seen.get(key, 0) + 1
        if new:
            dump()
        return False


def on_exit(event):
    dump()


gdb.events.exited.connect(on_exit)
gdb.execute("set pagination off")
gdb.execute("set confirm off")
gdb.execute("handle all nostop noprint pass")
gdb.execute("starti")
for a in addrs:
    Watch(a)
gdb.execute("continue")
