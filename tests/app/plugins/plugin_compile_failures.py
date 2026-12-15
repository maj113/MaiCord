"""Compiles tests/app/plugins/plugin_compile_failures.cpp with MC_CASE_<CASE> defined and the flags plugins build with
(tools/maicord-plugin): with no EXPECT it must compile cleanly, otherwise it must fail with EXPECT in the diagnostics.

    plugin_compile_failures.py COMPILER SOURCE_DIR CASE [EXPECT]
"""
import subprocess
import sys

compiler, source, case = sys.argv[1:4]
expect = sys.argv[4] if len(sys.argv) > 4 else ""
flags = ["-fsyntax-only", "-std=c++23", "-Wall", "-Wextra", "-Werror", "-fno-rtti", "-fno-exceptions", "-nostdinc",
         "-DMC_RUNTIME", f"-DMC_CASE_{case}"] + ([] if sys.platform == "win32" else ["-Wno-missing-field-initializers"])
run = subprocess.run([compiler, *flags, f"-I{source}/include", f"-I{source}/include/maicord/sys/libc",
                      f"{source}/tests/app/plugins/plugin_compile_failures.cpp"], capture_output=True, encoding="utf-8",
                     errors="replace")
output = run.stdout + run.stderr
if not expect and run.returncode:
    sys.exit(f"MC_CASE_{case} failed to compile:\n{output}")
if expect and not run.returncode:
    sys.exit(f"MC_CASE_{case} compiled; expected: {expect}")
if expect and expect not in output:
    sys.exit(f"MC_CASE_{case} failed without \"{expect}\":\n{output}")
