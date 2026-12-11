// Pre-script: create functions from Xbox 360 .pdata (begin u32, (len_insns<<8)|prolog).
// Args: <pdata_va_hex> <pdata_size_hex>
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.app.cmd.disassemble.DisassembleCommand;

public class PdataFuncs extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        long va = Long.parseUnsignedLong(a[0], 16), size = Long.parseUnsignedLong(a[1], 16);
        int made = 0;
        for (long o = 0; o + 8 <= size; o += 8) {
            long begin = getInt(toAddr(va + o)) & 0xFFFFFFFFL;
            long info = getInt(toAddr(va + o + 4)) & 0xFFFFFFFFL;
            if (begin == 0) continue;
            long len = ((info >> 8) & 0x3FFFFF) * 4;
            Address s = toAddr(begin);
            if (getFunctionAt(s) != null) continue;
            new DisassembleCommand(s, new AddressSet(s, s.add(Math.max(len, 4) - 1)), true).applyTo(currentProgram, monitor);
            if (createFunction(s, null) != null) made++;
        }
        println("PdataFuncs: created " + made + " functions");
    }
}
