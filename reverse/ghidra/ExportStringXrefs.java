// Export every defined string with the functions that reference it, as TSV:
// string address, referencing address, containing function entry, function name, value.
// Strings without references are listed once with empty reference columns.
// Usage (headless): -postScript ExportStringXrefs.java <out.tsv>
// @category FIFA99
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import java.io.PrintWriter;

public class ExportStringXrefs extends GhidraScript {
    private static String clean(Object v) {
        return String.valueOf(v).replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n").replace("\r", "\\r");
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String out = args.length > 0 ? args[0] : currentProgram.getName() + ".strings.tsv";
        try (PrintWriter w = new PrintWriter(out, "UTF-8")) {
            w.println("string_addr\tref_addr\tfunc_entry\tfunc_name\tvalue");
            DataIterator it = currentProgram.getListing().getDefinedData(true);
            while (it.hasNext() && !monitor.isCancelled()) {
                Data d = it.next();
                if (!d.hasStringValue()) continue;
                String value = clean(d.getValue());
                boolean any = false;
                for (Reference r : getReferencesTo(d.getAddress())) {
                    any = true;
                    Function f = getFunctionContaining(r.getFromAddress());
                    w.printf("%s\t%s\t%s\t%s\t%s%n", d.getAddress(), r.getFromAddress(), f == null ? "" : f.getEntryPoint(),
                            f == null ? "" : f.getName(), value);
                }
                if (!any) w.printf("%s\t\t\t\t%s%n", d.getAddress(), value);
            }
        }
        println("wrote " + out);
    }
}
