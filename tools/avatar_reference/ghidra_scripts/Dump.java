// Headless helper: decompile functions and list call graph neighbours.
// Args: <outfile> <addr>[,depth] ...   depth = how many levels of callees to also decompile (default 0)
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import java.io.*;
import java.util.*;

public class Dump extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Set<Function> done = new HashSet<>();
        Deque<Object[]> q = new ArrayDeque<>();
        for (int i = 1; i < a.length; i++) {
            String[] p = a[i].split(":");
            Address ad = toAddr(Long.parseUnsignedLong(p[0].replace("0x", ""), 16));
            int depth = p.length > 1 ? Integer.parseInt(p[1]) : 0;
            Function f = getFunctionContaining(ad);
            if (f == null) { disassemble(ad); f = createFunction(ad, null); }
            if (f == null) { out.println("// no function at " + ad); continue; }
            q.add(new Object[]{f, depth});
        }
        while (!q.isEmpty()) {
            Object[] e = q.poll(); Function f = (Function) e[0]; int depth = (Integer) e[1];
            if (!done.add(f)) continue;
            out.println("// ===== " + f.getName() + " @ " + f.getEntryPoint() + " size=" + f.getBody().getNumAddresses());
            StringBuilder callers = new StringBuilder();
            for (Function c : f.getCallingFunctions(monitor)) callers.append(c.getName()).append("@").append(c.getEntryPoint()).append(" ");
            out.println("// callers: " + callers);
            StringBuilder callees = new StringBuilder();
            for (Function c : f.getCalledFunctions(monitor)) {
                callees.append(c.getName()).append("@").append(c.getEntryPoint()).append(" ");
                if (depth > 0 && !c.isThunk() && !c.isExternal()) q.add(new Object[]{c, depth - 1});
            }
            out.println("// callees: " + callees);
            DecompileResults r = di.decompileFunction(f, 120, monitor);
            if (r != null && r.decompileCompleted()) out.println(r.getDecompiledFunction().getC());
            else out.println("// decompile failed: " + (r == null ? "null" : r.getErrorMessage()));
            out.flush();
        }
        out.close();
    }
}
