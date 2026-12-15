#!/usr/bin/env python3
"""Runs the source rules that need no build, in one process, and records what they read.

    check_source_rules.py [--stamp FILE]

  * tools/check_shader_twins.py: every packed HLSL shader has its GLSL twin, written against the HLSL as it is;
  * tools/check_cbuffer_layout.py and its self-test: the cbuffers agree between HLSL packing and std140;
  * tools/generate_theme_example.py --check: assets/themes/example.maicord-theme.json matches the token tables;
  * tools/check_processor_entry.py's self-test: the image audit's processor entry check finds what it must;
  * tools/check_jni_natives.py and its self-test: every Android native method wakes the application's loop.

The build runs it with --stamp: on success it touches FILE and writes FILE.d, a depfile that lists every file and
directory the rules read, so the build runs it again only when one of them changes (an added or removed file changes its
directory). Each rule's own script keeps its options (check_shader_twins.py --stamp).

Exit status: nonzero when a rule fails; every rule runs.
"""

import argparse
import contextlib
import io
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import check_cbuffer_layout  # noqa: E402
import check_jni_natives  # noqa: E402
import check_processor_entry  # noqa: E402
import check_shader_twins  # noqa: E402
import generate_theme_example  # noqa: E402

RULES = (
    ("shader twins", lambda: check_shader_twins.main([])),
    ("cbuffer layout", check_cbuffer_layout.main),
    ("cbuffer layout self-test", check_cbuffer_layout.self_test),
    ("theme example", lambda: generate_theme_example.main(["--check"])),
    ("processor entry self-test", check_processor_entry.self_test),
    ("jni natives", check_jni_natives.main),
    ("jni natives self-test", check_jni_natives.self_test),
)


def inputs():
    """Every file and directory the rules read."""
    shaders = ROOT / "src" / "render" / "shaders"
    theme = ROOT / "include" / "maicord" / "ui" / "theme"
    paths = [pathlib.Path(module.__file__) for module in (
        check_cbuffer_layout, check_jni_natives, check_processor_entry, check_shader_twins, generate_theme_example)]
    paths += [pathlib.Path(__file__), ROOT / "rules" / "generated.txt",
              ROOT / "include" / "maicord" / "sdk" / "background.hlsli",
              generate_theme_example.OUTPUT, shaders, shaders / "gles"]
    paths += sorted(shaders.glob("*.hlsl")) + sorted((shaders / "gles").glob("*.glsl"))
    paths += [theme / name for name in ("theme.hpp", "presets.hpp", "tokens.inc", "styles.hpp")]
    # A new table can come in any Android directory: each is read, and each file that holds a table.
    android = sorted(path for path in (ROOT / "src").rglob("android") if path.is_dir())
    paths += android + [path for directory in android for path in sorted(directory.glob("*.cpp"))]
    return paths


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--stamp", type=pathlib.Path, help="touch this file and write its depfile (FILE.d) on success")
    arguments = parser.parse_args()
    failed = []
    for name, rule in RULES:
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            status = rule()
        if status:
            print("%s:\n%s" % (name, output.getvalue().rstrip()))
            failed.append(name)
    if failed:
        print("check_source_rules: failed: %s" % ", ".join(failed), file=sys.stderr)
        return 1
    if arguments.stamp:
        escaped = (path.as_posix().replace(" ", "\\ ") for path in inputs())
        depfile = arguments.stamp.with_name(arguments.stamp.name + ".d")
        depfile.write_text("%s: %s\n" % (arguments.stamp.as_posix().replace(" ", "\\ "), " \\\n  ".join(escaped)),
                           encoding="utf-8", newline="\n")
        arguments.stamp.write_bytes(b"")
    return 0


if __name__ == "__main__":
    sys.exit(main())
