// Force-create + decompile functions at addresses Ghidra left undefined.
// Companion to GhidraHeadlessExport.java for addresses where
// getFunctionContaining() returns null (e.g. 140a4a3f0 in sekiro 1.06).
//
// args[0] = output directory
// args[1] = comma-separated absolute VAs (0x140000000 image base)

import java.io.File;
import java.io.PrintWriter;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionManager;
import ghidra.program.model.listing.Listing;
import ghidra.util.task.ConsoleTaskMonitor;

public class GhidraForceDecompile extends GhidraScript {

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        File outdir = new File(args[0]);
        if (!outdir.exists()) {
            outdir.mkdirs();
        }

        String[] addrs = args[1].split(",");
        FunctionManager functions = currentProgram.getFunctionManager();
        Listing listing = currentProgram.getListing();
        ConsoleTaskMonitor monitor = new ConsoleTaskMonitor();

        DecompInterface decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);

        File decompFile = new File(outdir, "decompiled.c");
        PrintWriter dw = new PrintWriter(decompFile, "UTF-8");
        for (String raw : addrs) {
            String funcAddr = raw.trim();
            if (funcAddr.isEmpty()) {
                continue;
            }
            Address target = toAddr(funcAddr);
            Function owner = functions.getFunctionContaining(target);
            if (owner == null) {
                // Clear any data/instruction defined at the target, then
                // create the function so the decompiler has a body to chew on.
                listing.clearCodeUnits(target, target, false, monitor);
                owner = createFunction(target, "forced_" + funcAddr);
                if (owner == null) {
                    dw.println("/* could not create function at " + funcAddr + " */\n");
                    continue;
                }
                println("GhidraForceDecompile: created function at " + funcAddr);
            }
            dw.println("/* ===== requested " + funcAddr + ", function "
                    + owner.getEntryPoint().toString() + " " + owner.getName() + " ===== */");
            DecompileResults result = decompiler.decompileFunction(owner, 60, monitor);
            if (result != null && result.decompileCompleted()) {
                dw.print(result.getDecompiledFunction().getC());
            } else {
                dw.println("/* decompile failed: "
                        + (result != null ? result.getErrorMessage() : "null") + " */");
            }
            dw.println();
            dw.println();
        }
        dw.close();
        println("GhidraForceDecompile: wrote " + decompFile.getPath());
        println("GhidraForceDecompile: DONE");
    }
}
