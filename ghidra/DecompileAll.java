// SPDX-FileCopyrightText: 2026 Ingo Ruhnke
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Write the decompilation of every function in the current program to one
// text file (script argument: output path). The output is derived from the
// original game binaries: keep it under ignored data/, never commit it.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import java.io.PrintWriter;

public class DecompileAll extends GhidraScript {
    public void run() throws Exception {
        String out = getScriptArgs()[0];
        DecompInterface d = new DecompInterface();
        d.openProgram(currentProgram);
        try (PrintWriter w = new PrintWriter(out)) {
            for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
                w.println("//// FUNCTION " + f.getEntryPoint() + " " + f.getName());
                DecompileResults r = d.decompileFunction(f, 60, monitor);
                if (r.decompileCompleted()) {
                    w.println(r.getDecompiledFunction().getC());
                } else {
                    w.println("// FAILED " + r.getErrorMessage());
                }
            }
        }
        d.dispose();
    }
}
