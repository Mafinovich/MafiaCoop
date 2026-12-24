// Ghidra headless post-script: decompiles functions at the given addresses into a text file
//   analyzeHeadless <proj dir> <proj> -process Game.exe -noanalysis -scriptPath tools/scripts
//       -postScript Decompile.java <out file> <hex address> [<hex address> ...]
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;

import java.io.FileWriter;
import java.io.PrintWriter;

public class Decompile extends GhidraScript {
    @Override
    protected void run() throws Exception {
        String[] args = getScriptArgs();
        DecompInterface decompiler = new DecompInterface();
        decompiler.openProgram(currentProgram);
        try (PrintWriter out = new PrintWriter(new FileWriter(args[0]))) {
            for (int i = 1; i < args.length; i++) {
                Address address = toAddr(Long.parseLong(args[i], 16));
                Function function = getFunctionContaining(address);
                if (function == null) {
                    function = createFunction(address, null);
                }
                if (function == null) {
                    out.println("// no function at " + args[i]);
                    continue;
                }
                DecompileResults result = decompiler.decompileFunction(function, 120, monitor);
                out.println("// ===== " + function.getName() + " @ " + function.getEntryPoint());
                out.println(result.decompileCompleted() ? result.getDecompiledFunction().getC() : "// failed: " + result.getErrorMessage());
            }
        }
    }
}
