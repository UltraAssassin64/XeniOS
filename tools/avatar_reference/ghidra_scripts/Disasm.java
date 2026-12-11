// Args: <outfile> <start_hex> <count>  - prints instructions (or raw words when undecodable)
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import java.io.*;

public class Disasm extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        Address ad = toAddr(Long.parseUnsignedLong(a[1], 16));
        int n = Integer.parseInt(a[2]);
        Listing L = currentProgram.getListing();
        for (int i = 0; i < n; i++) {
            Instruction ins = L.getInstructionAt(ad);
            if (ins == null) { disassemble(ad); ins = L.getInstructionAt(ad); }
            int w = getInt(ad);
            out.println(ad + "  " + String.format("%08x", w) + "  " + (ins == null ? "??" : ins.toString()));
            ad = ad.add(4);
        }
        out.close();
    }
}
