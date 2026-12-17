// Ghidra headless post-script: apply names / calling conventions to gb.exe and save them in the project.
// Args: NAMESFILE [AUTO_START AUTO_END]
//   NAMESFILE lines: ADDR NAME [thiscall|stdcall|cdecl|label]   ('#' comments; NAME '-' = keep name;
//   'label' names data, e.g. an import slot Ghidra left unnamed)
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
            if (p.length > 2 && p[2].equals("label")) {      // data label, e.g. an import slot
                createLabel(e, p[1], true, SourceType.USER_DEFINED);
                named++;
                continue;
            }
            Function f = getFunctionAt(e);
            if (f == null) {
                disassemble(e);
                f = createFunction(e, null);
                if (f == null) { printerr("no function at " + e); continue; }
            }
            if (!p[1].equals("-")) { f.setName(p[1], SourceType.USER_DEFINED); named++; }
            if (p.length > 2) { f.setCallingConvention("__" + p[2]); conv++; }
        }
        // MSVC's __ftol converts ST0 (x87) to a 64-bit int in EDX:EAX; without this Ghidra
        // drops the value being converted.
        for (Function f : getGlobalFunctions("__ftol")) {
            ghidra.program.model.lang.Register st0 = currentProgram.getRegister("ST0");
            ghidra.program.model.listing.Parameter p = new ghidra.program.model.listing.ParameterImpl(
                    "x", new ghidra.program.model.data.Float10DataType(), st0, currentProgram);
            f.setCustomVariableStorage(true);
            f.replaceParameters(Function.FunctionUpdateType.CUSTOM_STORAGE, true,
                    SourceType.USER_DEFINED, p);
            f.setReturn(new ghidra.program.model.data.LongLongDataType(),
                    new ghidra.program.model.listing.VariableStorage(currentProgram,
                            currentProgram.getRegister("EDX"), currentProgram.getRegister("EAX")),
                    SourceType.USER_DEFINED);
            println("__ftol at " + f.getEntryPoint() + ": ST0 -> EDX:EAX");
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
