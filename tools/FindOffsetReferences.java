// Find all instructions in the program referencing the offset 0x20b8.
//
// Author: Antigravity

import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.scalar.Scalar;
import ghidra.program.model.address.Address;

public class FindOffsetReferences extends GhidraScript {
    @Override
    public void run() throws Exception {
        InstructionIterator iter = currentProgram.getListing().getInstructions(true);
        long count = 0;
        while (iter.hasNext() && !monitor.isCancelled()) {
            Instruction inst = iter.next();
            for (int i = 0; i < inst.getNumOperands(); i++) {
                Object[] opObjects = inst.getOpObjects(i);
                for (Object obj : opObjects) {
                    if (obj instanceof Scalar) {
                        Scalar s = (Scalar) obj;
                        if (s.getValue() == 0x20b8) {
                            Function f = currentProgram.getFunctionManager().getFunctionContaining(inst.getAddress());
                            String funcName = f != null ? f.getName() : "None";
                            String funcEntry = f != null ? f.getEntryPoint().toString() : "None";
                            println("FOUND_OFFSET_20B8\t" + inst.getAddress() + "\t" + funcEntry + "\t" + funcName + "\t" + inst.toString());
                            count++;
                        }
                    }
                }
            }
        }
        println("FindOffsetReferences: done, count=" + count);
    }
}
