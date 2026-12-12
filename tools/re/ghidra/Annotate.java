// Ghidra headless post-script: apply names / calling conventions to gb.exe and save them in the project.
// Args: NAMESFILE [AUTO_START AUTO_END]
//   NAMESFILE lines: ADDR NAME [thiscall|stdcall|cdecl]   ('#' comments; NAME '-' = keep name)
//   AUTO_START..AUTO_END: functions there whose decompile reads ECX unset become __thiscall.
// ChaosBumps Engine RE helper; GPL-2.0-or-later.
//@category ChaosBumps

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.symbol.SourceType;

import java.nio.file.Files;
import java.nio.file.Paths;

public class Annotate extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        int named = 0, conv = 0;
        for (String line : Files.readAllLines(Paths.get(a[0]))) {
            int h = line.indexOf('#');
            if (h >= 0) line = line.substring(0, h);
            String[] p = line.trim().split("\\s+");
            if (p.length < 2) continue;
            Address e = toAddr(Long.decode(p[0]));
            Function f = getFunctionAt(e);
            if (f == null) {
                disassemble(e);
                f = createFunction(e, null);
                if (f == null) { printerr("no function at " + e); continue; }
            }
            if (!p[1].equals("-")) { f.setName(p[1], SourceType.USER_DEFINED); named++; }
            if (p.length > 2) { f.setCallingConvention("__" + p[2]); conv++; }
        }
        if (a.length >= 3) {
            Address s = toAddr(Long.decode(a[1])), end = toAddr(Long.decode(a[2]));
            DecompInterface d = new DecompInterface();
            d.setOptions(new DecompileOptions());
            d.openProgram(currentProgram);
            FunctionIterator it = currentProgram.getFunctionManager().getFunctions(s, true);
            while (it.hasNext()) {
                Function f = it.next();
                if (f.getEntryPoint().compareTo(end) >= 0) break;
                if (f.getCallingConventionName().equals("__thiscall")) continue;
                DecompileResults r = d.decompileFunction(f, 120, monitor);
                if (r.decompileCompleted() && r.getDecompiledFunction().getC().contains("in_ECX")) {
                    f.setCallingConvention("__thiscall");
                    conv++;
                }
            }
            d.dispose();
        }
        println("Annotate: " + named + " names, " + conv + " calling conventions");
    }
}
