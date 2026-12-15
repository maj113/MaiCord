#!/usr/bin/env python3
"""maicord-plugin: write, build, load, check and package MaiCord plugins and background effects.

    maicord-plugin new <name>         a plugin project: plugin.cpp, README.md, .gitignore, .clangd
    maicord-plugin build              compile and link it as the catalog does, then check the DLL (or .so)
    maicord-plugin dev [--watch]      build if needed, then copy it into Developer Mode's dev folder
    maicord-plugin check [file]       validate a DLL's PE or a shared object's ELF headers and descriptor offline
    maicord-plugin pack               check, then write the catalog submission folder (plugins/<slug>/)
    maicord-plugin effect new|build|preview    background effects

build, dev, check and pack take --target windows|linux (default: the system the tool runs on): a Windows DLL or a
Linux shared object, from the same plugin.cpp.

Python 3.9 or newer, standard library only. See include/maicord/sdk/README.md for the guide.
"""

from __future__ import annotations

import argparse
import sys

import plugin_tool as core
from plugin_tool import CATEGORIES, ToolError


def effect_command(name: str):
    """Runs mcfx_tool.<name>; mcfx_tool is imported only when an effect command runs."""
    def run(arguments) -> int:
        import mcfx_tool
        return getattr(mcfx_tool, name)(arguments)
    return run


def parser() -> argparse.ArgumentParser:
    top = argparse.ArgumentParser(prog="maicord-plugin", description=__doc__.split("\n\n")[0])
    commands = top.add_subparsers(dest="command", required=True)

    def common(p, project=True):
        p.add_argument("--sdk", help="a folder with include\\maicord\\sdk (default: this repository or SDK folder)")
        if project:
            p.add_argument("--dir", help="the project folder (default: the current folder)")

    def target(p):
        p.add_argument("--target", choices=core.TARGETS, help="windows (a DLL) or linux (a shared object); "
                       "default: the system the tool runs on")

    def compiler(p):
        p.add_argument("--llvm-bin", help="a folder with clang-cl.exe and lld-link.exe (Windows) or clang and ld.lld "
                                          "(Linux) (default: MAICORD_LLVM_BIN, the pin, PATH)")
        p.add_argument("-v", "--verbose", action="store_true", help="print the compiler and linker commands")

    p = commands.add_parser("new", help="create a plugin project")
    p.add_argument("name", help="the plugin's name, e.g. hello or \"My Plugin\"")
    p.add_argument("--dir", help="where to create it (default: ./<slug>)")
    common(p, False)
    p.set_defaults(run=core.command_new)

    p = commands.add_parser("build", help="compile build/<slug>.dll or .so and check it")
    common(p)
    compiler(p)
    target(p)
    p.set_defaults(run=core.command_build)

    p = commands.add_parser("dev", help="copy the DLL or shared object into the Developer Mode folder (building it if needed)")
    common(p)
    compiler(p)
    target(p)
    p.add_argument("--dev-folder", help="default: MAICORD_PLUGIN_DEV or %%LOCALAPPDATA%%\\MaiCord\\plugins\\dev "
                                        "($XDG_DATA_HOME/maicord/plugins/dev on Linux)")
    p.add_argument("--watch", action="store_true", help="rebuild and copy whenever a source changes")
    p.set_defaults(run=core.command_dev)

    p = commands.add_parser("check", help="validate a DLL's or shared object's headers and descriptor offline")
    p.add_argument("dll", nargs="?", help="a DLL or .so (default: the project's build/<slug>.dll or .so for --target)")
    common(p)
    target(p)
    p.set_defaults(run=core.command_check)

    p = commands.add_parser("pack", help="write the catalog submission folder for a pull request")
    common(p)
    target(p)
    p.add_argument("--author", help="the name the catalog credits (default: .author of MC_PLUGIN)")
    p.add_argument("--github", help="the author's GitHub user")
    p.add_argument("--license", help="an SPDX id that allows redistribution and modification")
    p.add_argument("--category", action="append", help=f"up to 3 of {', '.join(CATEGORIES)} (default: utility)")
    p.add_argument("--force", action="store_true", help="replace an existing dist/<slug>")
    p.set_defaults(run=core.command_pack)

    effect = commands.add_parser("effect", help="background effects: new, build, preview")
    effects = effect.add_subparsers(dest="effect_command", required=True)

    def shader_compiler(p):
        p.add_argument("--compiler", choices=("auto", "fxc", "d3dcompiler"), default="auto",
                       help="auto: fxc.exe when the Windows SDK has it, else the in-box d3dcompiler_47.dll "
                            "(Windows only; on Linux use --dxbc-from)")
        p.add_argument("--glsl", choices=("auto", "yes", "no"), default="auto",
                       help="the GLSL section of interface 4 (Linux clients): auto adds it when the pinned toolchain "
                            "is there (MAICORD_GLSL_TOOLCHAIN, or Linux in a MaiCord checkout), yes requires it, "
                            "no builds interface 3 or below")
        p.add_argument("--dxbc-from", metavar="MCFX",
                       help="take the DXBC sections of this package of the same HLSL instead of compiling (a Linux "
                            "runner adds the GLSL section to what a Windows one built)")

    p = effects.add_parser("new", help="create an effect project")
    p.add_argument("name", help="the effect's name, e.g. aurora or \"Soft Rain\"")
    p.add_argument("--dir", help="where to create it (default: ./<slug>)")
    p.add_argument("--author", help="the author named in @effect")
    p.set_defaults(run=effect_command("command_effect_new"))

    p = effects.add_parser("build", help="compile, lint and pack build/<slug>.mcfx")
    common(p)
    shader_compiler(p)
    p.set_defaults(run=effect_command("command_effect_build"))

    p = effects.add_parser("preview", help="build and copy the .mcfx into the Developer Mode folder")
    common(p)
    shader_compiler(p)
    p.add_argument("--dev-folder", help="default: MAICORD_EFFECT_DEV or %%LOCALAPPDATA%%\\MaiCord\\effects\\dev "
                                        "($XDG_DATA_HOME/maicord/effects/dev on Linux)")
    p.add_argument("--watch", action="store_true", help="rebuild and copy whenever the HLSL changes")
    simulated = p.add_argument_group("simulated inputs", "what every effect reads for @uses clock and appearance, "
                                     "kept in the dev folder until --real-inputs; a change glides as a real one does")
    simulated.add_argument("--time", metavar="HH:MM", help="the local time of day")
    simulated.add_argument("--date", metavar="MM-DD", help="the local date (month and day)")
    simulated.add_argument("--day-seconds", type=int, metavar="N", help="a whole day passes in N seconds, from --time")
    simulated.add_argument("--appearance", choices=("dark", "light"), help="the light or dark appearance")
    simulated.add_argument("--real-inputs", action="store_true", help="back to the real clock and appearance")
    p.set_defaults(run=effect_command("command_effect_preview"))
    return top


def main(argv=None) -> int:
    arguments = parser().parse_args(argv)
    try:
        return arguments.run(arguments)
    except ToolError as error:
        print(f"maicord-plugin: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
