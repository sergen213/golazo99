// Apply version-controlled names to the current program from a CSV with header
// address,name,confidence,evidence (evidence may contain commas; it is the rest of the line).
// Creates a function at the address if none exists, renames it (USER_DEFINED source) and
// stores "confidence: evidence" as the function plate comment. Lines starting with '#' are
// ignored. Rows whose address is outside the program's memory are reported and skipped.
// Usage (headless, not -readOnly): -postScript ApplyNames.java <names.csv> [globals.csv]
// @category FIFA99
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.CodeUnit;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;

public class ApplyNames extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1 || args.length > 2) throw new IllegalArgumentException("usage: ApplyNames.java <names.csv> [globals.csv]");
        applyNames(Path.of(args[0]), false);
        if (args.length == 2) applyNames(Path.of(args[1]), true);
    }

    private void applyNames(Path source, boolean globals) throws Exception {
        List<String> lines = Files.readAllLines(source, StandardCharsets.UTF_8);
        int applied = 0, skipped = 0;
        for (int i = 1; i < lines.size(); i++) {
            String line = lines.get(i).strip();
            if (line.isEmpty() || line.startsWith("#")) continue;
            String[] p = line.split(",", 4);
            if (p.length < 3) { printerr("line " + (i + 1) + ": expected address,name,confidence,evidence"); skipped++; continue; }
            Address a = toAddr(p[0].strip());
            if (a == null || !currentProgram.getMemory().contains(a)) { printerr("line " + (i + 1) + ": address not in program: " + p[0]); skipped++; continue; }
            if (globals) {
                // Data must never reach disassemble/createFunction.
                if (getFunctionContaining(a) != null) throw new IllegalArgumentException("data label in function: " + a);
                createLabel(a, p[1].strip(), true, SourceType.USER_DEFINED);
                applied++;
                continue;
            }
            Function f = getFunctionAt(a);
            if (f == null) {
                disassemble(a);
                f = createFunction(a, null);
            }
            if (f == null) { printerr("line " + (i + 1) + ": cannot create function at " + a); skipped++; continue; }
            f.setName(p[1].strip(), SourceType.USER_DEFINED);
            String evidence = p.length > 3 ? p[3].strip() : "";
            if (evidence.startsWith("\"") && evidence.endsWith("\"") && evidence.length() >= 2) evidence = evidence.substring(1, evidence.length() - 1);
            f.setComment("[" + p[2].strip() + "] " + evidence);
            applied++;
        }
        println("ApplyNames " + source.getFileName() + ": applied " + applied + ", skipped " + skipped);
    }
}
