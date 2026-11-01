// Export every reference originating inside a function as TSV: from function entry, from
// address, to address, reference type, target function entry (if the target is code in a
// function), target symbol name. Used to grep call graphs and data (global/float) usage.
// Usage (headless): -postScript ExportReferences.java <out.tsv>
// @category FIFA99
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.Symbol;
import java.io.PrintWriter;

public class ExportReferences extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        String out = args.length > 0 ? args[0] : currentProgram.getName() + ".refs.tsv";
        try (PrintWriter w = new PrintWriter(out, "UTF-8")) {
            w.println("from_func\tfrom_addr\tto_addr\ttype\tto_func\tto_symbol");
            InstructionIterator it = currentProgram.getListing().getInstructions(true);
            while (it.hasNext() && !monitor.isCancelled()) {
                Instruction ins = it.next();
                Function f = getFunctionContaining(ins.getAddress());
                for (Reference r : ins.getReferencesFrom()) {
                    Address to = r.getToAddress();
                    if (to.isStackAddress() || to.isRegisterAddress()) continue;
                    Function tf = getFunctionAt(to);
                    Symbol s = getSymbolAt(to);
                    w.printf("%s\t%s\t%s\t%s\t%s\t%s%n", f == null ? "" : f.getEntryPoint(), ins.getAddress(), to, r.getReferenceType(),
                            tf == null ? "" : tf.getEntryPoint(), s == null ? "" : s.getName());
                }
            }
        }
        println("wrote " + out);
    }
}
