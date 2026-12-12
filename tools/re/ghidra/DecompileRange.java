// Ghidra headless post-script: decompile every function in an address range to a C file.
// Args: START END OUTFILE [EXTRA_ENTRY ...]   (hex addresses, e.g. 0x412790 0x416E20 out.c)
// EXTRA_ENTRY addresses get a function created first if auto-analysis missed them.
// Run with tools/re/ghidra.sh (ChaosBumps Engine RE helper; GPL-2.0-or-later).
//@category ChaosBumps

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;

import java.io.PrintWriter;

public class DecompileRange extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        if (a.length < 3) {
            printerr("usage: START END OUTFILE [EXTRA_ENTRY ...]");
            return;
        }
        Address start = toAddr(Long.decode(a[0]));
        Address end = toAddr(Long.decode(a[1]));
        for (int i = 3; i < a.length; i++) {
            Address e = toAddr(Long.decode(a[i]));
            if (getFunctionAt(e) == null) {
                disassemble(e);
                createFunction(e, null);
            }
        }
        DecompInterface d = new DecompInterface();
        d.setOptions(new DecompileOptions());
        d.openProgram(currentProgram);
        int n = 0;
        try (PrintWriter out = new PrintWriter(a[2], "UTF-8")) {
            FunctionIterator it = currentProgram.getFunctionManager().getFunctions(start, true);
            while (it.hasNext()) {
                Function f = it.next();
                if (f.getEntryPoint().compareTo(end) >= 0) break;
                DecompileResults r = d.decompileFunction(f, 120, monitor);
                out.println("// ==== " + f.getEntryPoint() + " " + f.getName()
                        + " (" + f.getBody().getNumAddresses() + " bytes)");
                if (r.decompileCompleted()) {
                    out.println(r.getDecompiledFunction().getC());
                } else {
                    out.println("// decompile failed: " + r.getErrorMessage());
                }
                n++;
            }
        }
        d.dispose();
        println("DecompileRange: " + n + " functions -> " + a[2]);
    }
}
