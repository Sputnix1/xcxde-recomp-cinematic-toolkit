// Ghidra headless script (freecam RE): prints the instructions of main offsets [start, end) given as hex arguments,
// with their words, to <out file> (first argument).
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Instruction;
import java.io.PrintWriter;

public class Disasm extends GhidraScript {
    @Override
    protected void run() throws Exception {
        String[] a = getScriptArgs();
        Address base = currentProgram.getImageBase();
        long lo = Long.parseLong(a[1], 16), hi = Long.parseLong(a[2], 16);
        try (PrintWriter w = new PrintWriter(a[0])) {
            for (long off = lo; off < hi; off += 4) {
                Instruction i = getInstructionAt(base.add(off));
                int word = currentProgram.getMemory().getInt(base.add(off));
                w.printf("main+0x%x  %08x  %s%n", off, word, i == null ? "?" : i.toString());
            }
        }
    }
}
