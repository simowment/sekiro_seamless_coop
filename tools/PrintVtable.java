// Dump function pointers from any vtable specified in the first script argument.
//
// Author: Antigravity

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionManager;

public class PrintVtable extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            println("Missing vtable address argument");
            return;
        }
        Address startAddr = toAddr(args[0]);
        FunctionManager fm = currentProgram.getFunctionManager();
        
        println("Dumping vtable at " + startAddr + ":");
        for (int i = 0; i < 32; i++) {
            Address entryAddr = startAddr.add(i * 8);
            long ptrVal = getPointer(entryAddr);
            Address targetAddr = toAddr(toHex(ptrVal));
            Function f = fm.getFunctionContaining(targetAddr);
            String funcName = f != null ? f.getName() : "None";
            println(String.format("Slot %02d (offset +0x%03X at %s): %s -> %s", 
                i, i * 8, entryAddr, targetAddr, funcName));
        }
        println("PrintVtable: done");
    }
    
    private long getPointer(Address addr) throws Exception {
        return currentProgram.getMemory().getLong(addr);
    }
    
    private String toHex(long val) {
        return Long.toHexString(val);
    }
}
