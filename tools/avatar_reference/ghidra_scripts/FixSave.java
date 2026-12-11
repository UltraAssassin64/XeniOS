// Pre-script: define __savegprlr_N / __restgprlr_N helpers as normal (returning) functions so callers are not truncated.
// Args: <save_start_hex> <rest_start_hex>
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.SourceType;

public class FixSave extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        long save = Long.parseUnsignedLong(a[0], 16), rest = Long.parseUnsignedLong(a[1], 16);
        int n = 0;
        for (int r = 14; r <= 31; r++) {
            Address s = toAddr(save + 4L * (r - 14));
            disassemble(s);
            Function f = getFunctionAt(s);
            if (f == null) f = createFunction(s, "__savegprlr_" + r);
            else f.setName("__savegprlr_" + r, SourceType.USER_DEFINED);
            if (f != null) { f.setNoReturn(false); n++; }
            Address t = toAddr(rest + 4L * (r - 14));
            disassemble(t);
            Function g = getFunctionAt(t);
            if (g == null) g = createFunction(t, "__restgprlr_" + r);
            else g.setName("__restgprlr_" + r, SourceType.USER_DEFINED);
            if (g != null) { g.setNoReturn(false); n++; }
        }
        println("FixSave: defined " + n + " helpers");
    }
}
