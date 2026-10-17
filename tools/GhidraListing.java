// Print the disassembly of [start, end): address, raw bytes, instruction text, and
// the function containing the range start. Driven by tools/ghidra_export.ps1
// -Mode Listing. Exists because decompiler output hides exact byte patterns and
// mid-function entry points.
//
// Script args (positional):
//   args[0] = start address (inclusive)
//   args[1] = end address (exclusive)

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;

public class GhidraListing extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) {
            throw new IllegalArgumentException("Expected: start end");
        }
        Address start = toAddr(args[0]);
        Address end = toAddr(args[1]);

        Function owner = currentProgram.getFunctionManager().getFunctionContaining(start);
        println("LISTING range owner: "
            + (owner != null ? owner.getName() + " entry " + owner.getEntryPoint() : "none"));
        InstructionIterator instructions =
            currentProgram.getListing().getInstructions(new AddressSet(start, end), true);
        while (instructions.hasNext() && !monitor.isCancelled()) {
            Instruction instruction = instructions.next();
            StringBuilder bytes = new StringBuilder();
            for (byte value : instruction.getBytes()) {
                bytes.append(String.format("%02x ", value & 0xff));
            }
            println("LISTING " + instruction.getAddress() + "  " + String.format("%-24s", bytes)
                + instruction);
        }
        println("GhidraListing: DONE");
    }
}
