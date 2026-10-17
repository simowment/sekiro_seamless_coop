// Get function byte signature at 1408e6b50.
//
// Author: Antigravity

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;

public class GetFunctionSignature extends GhidraScript {
    @Override
    public void run() throws Exception {
        Address addr = toAddr("1408e6b50");
        println("Function address: " + addr);
        byte[] bytes = new byte[32];
        currentProgram.getMemory().getBytes(addr, bytes);
        StringBuilder sb = new StringBuilder();
        for (byte b : bytes) {
            sb.append(String.format("%02X ", b));
        }
        println("PROLOGUE_BYTES\t" + sb.toString().trim());
    }
}
