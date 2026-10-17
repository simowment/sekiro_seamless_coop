// List instructions that store to a struct field: any instruction whose first
// operand is a memory reference [register + <offset>] (a write target), within
// an address range. Finds who writes a known field (for example the dispatch
// manager's mode at +0xDC) without scanning the whole image.
// Driven by tools/ghidra_export.ps1 -Mode FieldStores.
//
// Script args (positional):
//   args[0] = field offset in hex (for example DC)
//   args[1] = start address (inclusive)
//   args[2] = end address (exclusive)

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSet;
import ghidra.program.model.lang.Register;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;
import ghidra.program.model.scalar.Scalar;

public class GhidraFindFieldStores extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 3) {
            throw new IllegalArgumentException("Expected: offset_hex start end");
        }
        long offset = Long.parseUnsignedLong(args[0], 16);
        Address start = toAddr(args[1]);
        Address end = toAddr(args[2]);

        InstructionIterator instructions =
            currentProgram.getListing().getInstructions(new AddressSet(start, end), true);
        long matches = 0;
        while (instructions.hasNext() && !monitor.isCancelled()) {
            Instruction instruction = instructions.next();
            if (instruction.getNumOperands() == 0) continue;
            boolean has_register = false;
            boolean has_offset = false;
            for (Object operand : instruction.getOpObjects(0)) {
                if (operand instanceof Register) has_register = true;
                if (operand instanceof Scalar && ((Scalar) operand).getValue() == offset) {
                    has_offset = true;
                }
            }
            if (!(has_register && has_offset)) continue;
            // Operand 0 must be a memory reference: its text is bracketed.
            String text = instruction.getDefaultOperandRepresentation(0);
            if (!text.contains("[")) continue;

            Function function = currentProgram.getFunctionManager()
                .getFunctionContaining(instruction.getAddress());
            println("FIELD_STORE\t" + instruction.getAddress() + "\t"
                + (function != null ? function.getEntryPoint() : "None") + "\t"
                + instruction);
            matches++;
        }
        println("GhidraFindFieldStores: DONE matches=" + matches);
    }
}
