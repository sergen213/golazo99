// Export decompiled C. Mode "named" (default) writes one file per user-named function
// (SourceType.USER_DEFINED, i.e. names applied from names.csv) to <outdir>/<program>/;
// mode "all" writes every non-thunk function into a single <outdir>/<program>.all.c for grep.
// Usage (headless): -postScript ExportDecomp.java <outdir> [named|all]
// @category FIFA99
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;
import java.io.File;
import java.io.PrintWriter;

public class ExportDecomp extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) throw new IllegalArgumentException("usage: ExportDecomp.java <outdir> [named|all]");
        boolean all = args.length > 1 && args[1].equals("all");
        File outDir = new File(args[0]);
        File progDir = new File(outDir, currentProgram.getName());
        if (!(all ? outDir : progDir).mkdirs() && !(all ? outDir : progDir).isDirectory()) throw new RuntimeException("cannot create output dir");
        DecompInterface di = new DecompInterface();
        di.setOptions(new DecompileOptions());
        di.openProgram(currentProgram);
        PrintWriter combined = all ? new PrintWriter(new File(outDir, currentProgram.getName() + ".all.c"), "UTF-8") : null;
        int n = 0, failed = 0;
        try {
            for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
                if (monitor.isCancelled()) break;
                if (f.isThunk() || f.isExternal()) continue;
                if (!all && f.getSymbol().getSource() != SourceType.USER_DEFINED) continue;
                DecompileResults res = di.decompileFunction(f, 60, monitor);
                String body;
                if (res != null && res.decompileCompleted()) body = res.getDecompiledFunction().getC();
                else { body = "/* decompile failed: " + (res == null ? "null" : res.getErrorMessage()) + " */\n"; failed++; }
                String header = "/* " + f.getEntryPoint() + " " + f.getName() + (f.getComment() != null ? " -- " + f.getComment().replace("*/", "* /") : "") + " */\n";
                if (all) combined.print(header + body + "\n");
                else try (PrintWriter w = new PrintWriter(new File(progDir, f.getEntryPoint() + "_" + f.getName() + ".c"), "UTF-8")) { w.print(header + body); }
                n++;
            }
        } finally {
            if (combined != null) combined.close();
            di.dispose();
        }
        println("ExportDecomp: " + n + " functions, " + failed + " failed");
    }
}
