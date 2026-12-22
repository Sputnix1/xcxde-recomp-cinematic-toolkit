// Ghidra headless script (freecam RE): decompiles the functions at the main offsets given as script arguments (hex,
// relative to main's base) into <out dir>/<offset>.c. First argument: the output directory.
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import java.io.File;
import java.io.PrintWriter;

public class Decomp extends GhidraScript {
    @Override
    protected void run() throws Exception {
        String[] args = getScriptArgs();
        File dir = new File(args[0]);
        dir.mkdirs();
        DecompInterface d = new DecompInterface();
        d.openProgram(currentProgram);
        Address base = currentProgram.getImageBase();
        for (int i = 1; i < args.length; i++) {
            long off = Long.parseLong(args[i], 16);
            Address a = base.add(off);
            Function f = getFunctionContaining(a);
            if (f == null) { f = createFunction(a, null); }
            if (f == null) { println("no function at " + args[i]); continue; }
            DecompileResults r = d.decompileFunction(f, 120, monitor);
            try (PrintWriter w = new PrintWriter(new File(dir, args[i] + ".c"))) {
                w.println("// main+0x" + args[i] + " in " + f.getName() + " @ " + f.getEntryPoint());
                w.println(r.decompileCompleted() ? r.getDecompiledFunction().getC() : "// failed: " + r.getErrorMessage());
            }
        }
    }
}
