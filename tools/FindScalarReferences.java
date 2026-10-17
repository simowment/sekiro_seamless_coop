// Scan all instructions for scalar or address operands matching a target value.
//
// Author: Antigravity

import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.scalar.Scalar;
import ghidra.program.model.address.Address;

public class FindScalarReferences extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            println("Missing target value argument");
            return;
        }
        long targetVal = Long.parseUnsignedLong(args[0], 16);
        println("Searching for scalar value: 0x" + Long.toHexString(targetVal));
        InstructionIterator iter = currentProgram.getListing().getInstructions(true);
        long count = 0;
        while (iter.hasNext() && !monitor.isCancelled()) {
            Instruction inst = iter.next();
            for (int i = 0; i < inst.getNumOperands(); i++) {
                Object[] opObjects = inst.getOpObjects(i);
                for (Object obj : opObjects) {
                    if (obj instanceof Scalar) {
                        Scalar s = (Scalar) obj;
                        if (s.getValue() == targetVal) {
                            Function f = currentProgram.getFunctionManager().getFunctionContaining(inst.getAddress());
                            String funcName = f != null ? f.getName() : "None";
                            println("FOUND_TARGET\t" + inst.getAddress() + "\t" + funcName + "\t" + inst.toString());
                            count++;
                        }
                    }
                    if (obj instanceof Address) {
                        Address a = (Address) obj;
                        if (a.getOffset() == targetVal) {
                            Function f = currentProgram.getFunctionManager().getFunctionContaining(inst.getAddress());
                            String funcName = f != null ? f.getName() : "None";
                            println("FOUND_TARGET_ADDR\t" + inst.getAddress() + "\t" + funcName + "\t" + inst.toString());
                            count++;
                        }
                    }
                }
            }
        }
        println("FindScalarReferences: done, count=" + count);
    }
}
