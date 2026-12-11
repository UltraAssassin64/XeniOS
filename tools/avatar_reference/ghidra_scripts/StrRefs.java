// Args: <outfile> <regex> [addr ...]  - lists strings matching regex (case-insensitive) with referencing functions; then refs to given addrs
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.*;
import ghidra.program.util.DefinedDataIterator;
import java.io.*;
import java.util.regex.*;

public class StrRefs extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        PrintWriter out = new PrintWriter(new FileWriter(a[0]));
        Pattern p = Pattern.compile(a[1].replace("~","|"), Pattern.CASE_INSENSITIVE);
        ReferenceManager rm = currentProgram.getReferenceManager();
        for (Data d : currentProgram.getListing().getDefinedData(true)) {
            if (!d.hasStringValue()) continue;
            Object v = d.getValue();
            if (v == null) continue;
            String s = v.toString();
            if (!p.matcher(s).find()) continue;
            StringBuilder sb = new StringBuilder();
            for (Reference r : rm.getReferencesTo(d.getAddress())) {
                Function f = getFunctionContaining(r.getFromAddress());
                sb.append(r.getFromAddress()).append("(").append(f == null ? "?" : f.getEntryPoint().toString()).append(") ");
            }
            out.println(d.getAddress() + " \"" + s.replace("\n", "\\n") + "\" <- " + sb);
        }
        for (int i = 2; i < a.length; i++) {
            Address ad = toAddr(Long.parseUnsignedLong(a[i], 16));
            out.print("refs to " + ad + ": ");
            for (Reference r : rm.getReferencesTo(ad)) {
                Function f = getFunctionContaining(r.getFromAddress());
                out.print(r.getFromAddress() + "/" + r.getReferenceType() + "(" + (f == null ? "?" : f.getEntryPoint().toString()) + ") ");
            }
            out.println();
        }
        out.close();
    }
}
