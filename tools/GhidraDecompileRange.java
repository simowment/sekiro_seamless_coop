// Decompile every function whose entry lies in [start, end), with its callers.
// Companion to GhidraHeadlessExport.java for exploring a neighbourhood of an
// address (e.g. all methods of one class) when individual entry points are not
// yet known. Driven by tools/ghidra_export.ps1 -Mode Range.
//
// Script args (positional):
//   args[0] = output file (parent directories are created)
//   args[1] = start address (absolute VA on the 0x140000000 image base)
//   args[2] = end address   (exclusive)

import java.io.File;
import java.io.PrintWriter;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.ReferenceIterator;
import ghidra.util.task.ConsoleTaskMonitor;

public class GhidraDecompileRange extends GhidraScript {
    private static final int MAX_LISTED_CALLERS = 12;
    private static final int DECOMPILE_TIMEOUT_SECONDS = 30;

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 3) {
            throw new IllegalArgumentException("Expected: outfile start end");
        }
        File outFile = new File(args[0]);
        outFile.getParentFile().mkdirs();
        Address start = toAddr(args[1]);
        Address end = toAddr(args[2]);

        ConsoleTaskMonitor monitor = new ConsoleTaskMonitor();
        DecompInterface decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);

        try (PrintWriter out = new PrintWriter(outFile, "UTF-8")) {
            FunctionIterator functions = currentProgram.getFunctionManager()
                .getFunctions(new AddressSet(start, end), true);
            while (functions.hasNext()) {
                Function function = functions.next();
                out.println("/* ===== " + function.getEntryPoint() + " " + function.getName()
                    + " size=" + function.getBody().getNumAddresses()
                    + " callers: " + list_callers(function) + "===== */");
                DecompileResults result =
                    decompiler.decompileFunction(function, DECOMPILE_TIMEOUT_SECONDS, monitor);
                if (result != null && result.decompileCompleted()) {
                    out.println(result.getDecompiledFunction().getC());
                } else {
                    out.println("/* decompile failed */");
                }
            }
        }
        println("GhidraDecompileRange: DONE");
    }

    private String list_callers(Function function) {
        StringBuilder callers = new StringBuilder();
        ReferenceIterator references = currentProgram.getReferenceManager()
            .getReferencesTo(function.getEntryPoint());
        int listed = 0;
        while (references.hasNext() && listed < MAX_LISTED_CALLERS) {
            Reference reference = references.next();
            Function caller = currentProgram.getFunctionManager()
                .getFunctionContaining(reference.getFromAddress());
            callers.append(caller != null ? caller.getEntryPoint() : reference.getFromAddress())
                .append(' ');
            listed++;
        }
        return callers.toString();
    }
}
