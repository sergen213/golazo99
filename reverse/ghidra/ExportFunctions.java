// Export every function as TSV: entry, name, size (bytes in body), callers, callees,
// incoming references, thunk flag, first called import names.
// Usage (headless): -postScript ExportFunctions.java <out.tsv>
// @category FIFA99
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import java.io.PrintWriter;
import java.util.Set;
import java.util.TreeSet;

public class ExportFunctions extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String out = args.length > 0 ? args[0] : currentProgram.getName() + ".functions.tsv";
        try (PrintWriter w = new PrintWriter(out, "UTF-8")) {
            w.println("entry\tname\tsize\tcallers\tcallees\trefs_to\tthunk\timports_called");
            for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
                if (monitor.isCancelled()) break;
                Set<Function> callers = f.getCallingFunctions(monitor);
                Set<Function> callees = f.getCalledFunctions(monitor);
                int refs = 0;
                for (Reference r : getReferencesTo(f.getEntryPoint())) refs++;
                Set<String> imports = new TreeSet<>();
                for (Function c : callees) {
                    Function t = c.isThunk() ? c.getThunkedFunction(true) : c;
                    if (t != null && t.isExternal()) imports.add(t.getName());
                }
                w.printf("%s\t%s\t%d\t%d\t%d\t%d\t%s\t%s%n", f.getEntryPoint(), f.getName(), f.getBody().getNumAddresses(),
                        callers.size(), callees.size(), refs, f.isThunk() ? "1" : "0", String.join(",", imports));
            }
        }
        println("wrote " + out);
    }
}
