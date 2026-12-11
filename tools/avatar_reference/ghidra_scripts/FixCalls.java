// Post-fix: make calls to __savegprlr_* fall through, disassemble after them and regrow function bodies.
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class FixCalls extends GhidraScript {
    @Override
    public void run() throws Exception {
        Listing L = currentProgram.getListing();
        ReferenceManager rm = currentProgram.getReferenceManager();
        Set<Function> touched = new HashSet<>();
        int calls = 0;
        for (Function h : L.getFunctions(true)) {
            if (!h.getName().startsWith("__savegprlr_")) continue;
            h.setNoReturn(false);
            for (Reference r : rm.getReferencesTo(h.getEntryPoint())) {
                if (!r.getReferenceType().isCall()) continue;
                Instruction ins = L.getInstructionAt(r.getFromAddress());
                if (ins == null) continue;
                ins.setFlowOverride(FlowOverride.NONE);
                ins.clearFallThroughOverride();
                Address nx = ins.getMaxAddress().add(1);
                if (L.getInstructionAt(nx) == null) disassemble(nx);
                calls++;
                Function f = getFunctionContaining(ins.getAddress());
                if (f != null) touched.add(f);
            }
        }
        int fixed = 0;
        for (Function f : touched) { if (CreateFunctionCmd.fixupFunctionBody(currentProgram, f, monitor)) fixed++; }
        println("FixCalls: calls=" + calls + " functions regrown=" + fixed + "/" + touched.size());
    }
}
