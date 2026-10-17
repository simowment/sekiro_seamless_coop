// Ghidra headless export for the Sekiro 1.06 analysis project (Java GhidraScript).
//
// Ghidra 12 runs Python only through PyGhidra, so this exporter is authored in
// Java to compile on the fly under the classic headless analyzer. Two outputs
// are written into <outdir>:
//   data_xrefs.tsv  -- every reference TO each requested data global, with the
//                      containing function (locates writers/readers of a global
//                      such as the net-player slab or session context).
//   decompiled.c    -- C decompilation of each requested function address.
//
// Script args (positional; comma-separated address lists, absolute VAs on the
// 0x140000000 image base):
//   args[0] = output directory (created if missing)
//   args[1] = function addresses to decompile   e.g. 140a7a080,140a4c910
//   args[2] = data addresses to list xrefs for   e.g. 143d5aac0,143d67408
//
// Provenance: authored for analysis task t6 (net-player registration RVA hunt);
// operates read-only on analysis/ghidra/23E174.../sekiro_1_06.

import java.io.File;
import java.io.PrintWriter;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionManager;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.ReferenceIterator;
import ghidra.program.model.symbol.ReferenceManager;
import ghidra.util.task.ConsoleTaskMonitor;

public class GhidraHeadlessExport extends GhidraScript {

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            println("GhidraHeadlessExport: missing output directory arg");
            return;
        }

        File outdir = new File(args[0]);
        if (!outdir.exists()) {
            outdir.mkdirs();
        }

        String[] decompAddrs = split(args.length > 1 ? args[1] : "");
        String[] dataAddrs = split(args.length > 2 ? args[2] : "");

        FunctionManager functions = currentProgram.getFunctionManager();
        ReferenceManager references = currentProgram.getReferenceManager();
        ConsoleTaskMonitor monitor = new ConsoleTaskMonitor();

        File xrefFile = new File(outdir, "data_xrefs.tsv");
        PrintWriter xw = new PrintWriter(xrefFile, "UTF-8");
        xw.println("data_addr\tfrom_addr\tref_type\tfunc\tfunc_entry");
        for (String dataAddr : dataAddrs) {
            Address target = toAddr(dataAddr);
            if (target == null) {
                println("GhidraHeadlessExport: skipping unresolvable data address " + dataAddr);
                continue;
            }
            ReferenceIterator it = references.getReferencesTo(target);
            while (it.hasNext()) {
                Reference ref = it.next();
                Address from = ref.getFromAddress();
                Function owner = functions.getFunctionContaining(from);
                String name = owner != null ? owner.getName() : "";
                String entry = owner != null ? owner.getEntryPoint().toString() : "";
                xw.println(dataAddr + "\t" + from.toString() + "\t"
                        + ref.getReferenceType().getName() + "\t" + name + "\t" + entry);
            }
        }
        xw.close();
        println("GhidraHeadlessExport: wrote " + xrefFile.getPath());

        DecompInterface decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);

        File decompFile = new File(outdir, "decompiled.c");
        PrintWriter dw = new PrintWriter(decompFile, "UTF-8");
        for (String funcAddr : decompAddrs) {
            Address target = toAddr(funcAddr);
            if (target == null) {
                dw.println("/* unresolvable address " + funcAddr + " */\n");
                continue;
            }
            Function owner = functions.getFunctionContaining(target);
            if (owner == null) {
                dw.println("/* no function at " + funcAddr + " */\n");
                continue;
            }
            DecompileResults result = decompiler.decompileFunction(owner, 60, monitor);
            dw.println("/* ===== requested " + funcAddr + ", function "
                    + owner.getEntryPoint().toString() + " " + owner.getName() + " ===== */");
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
        println("GhidraHeadlessExport: wrote " + decompFile.getPath());
        println("GhidraHeadlessExport: DONE");
    }

    private String[] split(String value) {
        if (value == null || value.isEmpty()) {
            return new String[0];
        }
        String[] parts = value.split(",");
        int count = 0;
        for (String part : parts) {
            if (!part.isEmpty()) {
                count++;
            }
        }
        String[] out = new String[count];
        int i = 0;
        for (String part : parts) {
            if (!part.isEmpty()) {
                out[i++] = part;
            }
        }
        return out;
    }
}
