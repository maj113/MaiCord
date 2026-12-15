#!/usr/bin/env python3
"""Checks the declarations of a library that the Linux build resolves with dlsym against the installed headers: the
Linux analogue of the sys-header conformance unit of the Windows build.

    check_dlopen_abi.py LIBRARY [--compiler CC]

LIBRARY      declarations                                      development headers
openssl      src/platform/crypto/openssl/openssl.hpp           libssl-dev (OpenSSL 3.0 or newer)
pulse        include/maicord/platform/audio/pulse/abi.hpp      libpulse-dev
speechd      include/maicord/platform/audio/speechd/abi.hpp    libspeechd-dev
fido2        include/maicord/platform/desktop/fido2/abi.hpp    libfido2-dev
pipewire     include/maicord/platform/capture/pipewire/abi.hpp libpipewire-0.3-dev, libspa-0.2-dev

MaiCord never links these libraries: it declares the functions it resolves with dlsym, and the constants and struct
layouts it uses, itself. Nothing at build time proves those declarations match the library, so this script does:

  * every constant whose comment names a library macro or enumerator (`// SSL_ERROR_SSL`, `// PA_STREAM_READY`) is
    compiled against the real headers in a _Static_assert, so a value that differs fails;
  * the sizeof and offsetof numbers pinned by the static_asserts of pulse's and pipewire's abi.hpp are compiled against
    the library's structs;
  * every function of the X-macro tables is found in the preprocessed headers, and its argument count and the kind
    (pointer, integer of a size, double, void) of its return type and every argument must be the declared one. Opaque
    structs and callback typedefs are pointers in both, and the enumerations are int-sized.

The system headers (/usr/include, and the library's own directories) are used; CI installs the development headers and
runs this beside the build. tools/check_video_abi.py uses the helpers below too.
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OPENSSL_HEADER = os.path.join(ROOT, "src", "platform", "crypto", "openssl", "openssl.hpp")
OPENSSL_INCLUDES = ("openssl/crypto.h", "openssl/err.h", "openssl/evp.h", "openssl/ssl.h", "openssl/bio.h",
                    "openssl/bn.h", "openssl/x509.h", "openssl/x509v3.h", "openssl/x509_vfy.h", "openssl/rsa.h",
                    "openssl/obj_mac.h", "openssl/core.h", "openssl/core_names.h", "openssl/safestack.h")

# Sizes in bytes of the scalar type names either side uses; LIBRARIES adds each library's.
SCALARS = {
    "int": 4, "unsigned int": 4, "unsigned": 4, "uint32_t": 4, "u32": 4,
    "long": 8, "unsigned long": 8, "size_t": 8, "uint64_t": 8, "u64": 8, "usize": 8, "ossl_ssize_t": 8,
    "long long": 8, "unsigned long long": 8,
}

# The abi.hpp libraries: the file under include/maicord/platform, its X-macro table, the prefix of the macros its
# constant comments name, the headers to include, the extra scalars, the int-sized enumeration typedefs (never a
# pointer), the callback typedefs (pointers), the extra include directories and the structs of its layout asserts
# (abi.hpp's name -> the C one).
LIBRARIES = {
    "pulse": {
        "path": "audio/pulse/abi.hpp", "table": "MAICORD_PULSE_FUNCTIONS", "macros": "PA_",
        "headers": ("pulse/pulseaudio.h",),
        "scalars": {"i32": 4, "i64": 8, "u8": 1, "int64_t": 8, "uint8_t": 1, "double": "double", "pa_volume_t": 4,
                    "pa_usec_t": 8},
        "enums": r"pa_\w+_t", "callbacks": r"\w+_cb_t|\w+Cb",
        "structs": {
            "SampleSpec": "pa_sample_spec", "BufferAttr": "pa_buffer_attr", "ChannelMap": "pa_channel_map",
            "CVolume": "pa_cvolume", "SinkInfo": "pa_sink_info", "SourceInfo": "pa_source_info",
            "ServerInfo": "pa_server_info", "TimingInfo": "pa_timing_info",
        },
    },
    "speechd": {
        "path": "audio/speechd/abi.hpp", "table": "MAICORD_SPEECHD_FUNCTIONS", "macros": "SPD_",
        "headers": ("speech-dispatcher/libspeechd.h",),
        "scalars": {"i32": 4, "signed int": 4, "signed": 4},
        "enums": r"SPD\w+",
    },
    "fido2": {
        "path": "desktop/fido2/abi.hpp", "table": "MAICORD_FIDO2_FUNCTIONS", "macros": "(?:FIDO_|COSE_)",
        "headers": ("fido.h",),
        "scalars": {"i32": 4, "u8": 1, "signed int": 4, "signed": 4, "bool": 1, "_Bool": 1, "uint8_t": 1},
        "enums": r"fido_\w+_t",
    },
    "pipewire": {
        "path": "capture/pipewire/abi.hpp", "table": "MAICORD_PIPEWIRE_FUNCTIONS", "macros": "(?:SPA|PW)_",
        "headers": ("pipewire/pipewire.h", "spa/param/video/format-utils.h", "spa/param/audio/format-utils.h",
                    "spa/param/buffers.h", "spa/buffer/meta.h"),
        "scalars": {"i32": 4, "i64": 8, "u8": 1, "int32_t": 4, "int64_t": 8, "uint8_t": 1},
        "enums": r"(pw|spa)_\w+",
        "includes": ("/usr/include", "/usr/include/pipewire-0.3", "/usr/include/spa-0.2"),
        "structs": {
            "Hook": "struct spa_hook", "Pod": "struct spa_pod", "Chunk": "struct spa_chunk", "Data": "struct spa_data",
            "Meta": "struct spa_meta", "SpaBuffer": "struct spa_buffer", "MetaHeader": "struct spa_meta_header",
            "Buffer": "struct pw_buffer", "StreamEvents": "struct pw_stream_events", "Dict": "struct spa_dict",
            "DictItem": "struct spa_dict_item", "Interface": "struct spa_interface",
            "RegistryEvents": "struct pw_registry_events", "CoreMethods": "struct pw_core_methods",
            "RegistryMethods": "struct pw_registry_methods", "NodeInfo": "struct pw_node_info",
            "NodeEvents": "struct pw_node_events", "NodeMethods": "struct pw_node_methods",
        },
    },
}


def plain(type_text):
    """A C type without qualifiers, tags and deprecation macros, single-spaced."""
    return " ".join(re.sub(r"\b(const|volatile|struct|enum|OSSL_DEPRECATEDIN_[0-9_]+\w*)\b", " ", type_text).split())


def kind(type_text):
    """'void', 'pointer' or the size in bytes of a C type as written in a declaration or in the table."""
    text = plain(type_text)
    # A callback typedef (SSL_verify_cb) is a function pointer.
    if "*" in text or text.endswith("]") or re.fullmatch(r"\w+_cb", text):
        return "pointer"
    if text == "void":
        return "void"
    if text in SCALARS:
        return SCALARS[text]
    # An unknown scalar or typedef: stated, never guessed.
    raise ValueError("cannot classify the type '%s'" % type_text)


def library_kind(enums, callbacks=None):
    """kind() with a library's callback typedefs as pointers and its enumeration typedefs as int-sized."""
    def kind_of(type_text):
        text = plain(type_text)
        if callbacks and re.fullmatch(callbacks, text):
            return "pointer"
        if "*" not in text and text not in SCALARS and re.fullmatch(enums, text):
            return 4
        return kind(text)
    return kind_of


def split_arguments(text):
    """Top-level comma separated parameters of a parameter list, without the parentheses."""
    parts, depth, current = [], 0, ""
    for character in text:
        if character in "([":
            depth += 1
        elif character in ")]":
            depth -= 1
        if character == "," and depth == 0:
            parts.append(current.strip())
            current = ""
        else:
            current += character
    if current.strip():
        parts.append(current.strip())
    return [] if parts == ["void"] else parts


def parameter_type(parameter):
    """A parameter without its name: 'const unsigned char *tbs' becomes 'const unsigned char *'."""
    parameter = parameter.strip()
    if parameter.endswith("]"):  # OSSL_PARAM params[]
        return re.sub(r"\s*\w+\s*\[[^\]]*\]$", " *", parameter)
    match = re.match(r"^(.*?[\s\*])(\w+)$", parameter)
    if match and not re.match(r"^(void|int|long|unsigned|char|size_t|short)$", parameter):
        return match.group(1)
    return parameter


def compiler_argument(description):
    """The C compiler of the usual command line, --compiler CC (default: cc)."""
    parser = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--compiler", default="cc")
    return parser.parse_args().compiler


def preprocess(compiler, includes, headers, defines=()):
    """The preprocessed text of the headers."""
    with tempfile.TemporaryDirectory() as directory:
        source = os.path.join(directory, "check.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("".join("#include <%s>\n" % header for header in headers))
        command = [compiler, "-E", "-P"] + list(defines) + ["-I" + d for d in includes] + [source]
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode:
            raise SystemExit("preprocessing failed (are the development headers installed?):\n" + result.stderr)
        return result.stdout


def find_declaration(text, name):
    """The (return type, [parameter types]) of the first declaration of `name`, or None."""
    for match in re.finditer(r"(?P<ret>[^;{}()]*?)\b%s\s*\(" % re.escape(name), text):
        start = match.end()
        depth, index = 1, start
        while index < len(text) and depth:
            depth += {"(": 1, ")": -1}.get(text[index], 0)
            index += 1
        if depth:
            continue
        following = text[index:index + 64].lstrip()
        if not following.startswith((";", "__attribute__", "OSSL_")):
            continue
        ret = match["ret"].strip().split(";")[-1].strip()
        ret = re.sub(r"\b(extern|static|inline|__inline__|__attribute__\(\(.*?\)\)|OSSL_DEPRECATEDIN_[0-9_]+\w*)\b", " ", ret).strip()
        return ret, [parameter_type(p) for p in split_arguments(text[start:index - 1])]
    return None


def check_constants(compiler, includes, headers, constants, layouts=(), defines=()):
    """Compiles a _Static_assert per (macro, value) and per layout condition against the real headers: 0 or 1."""
    with tempfile.TemporaryDirectory() as directory:
        source = os.path.join(directory, "constants.c")
        with open(source, "w", encoding="utf-8") as handle:
            handle.write("#include <stddef.h>\n#include <stdint.h>\n")
            handle.write("".join("#include <%s>\n" % header for header in headers))
            for macro, value in constants:
                handle.write("_Static_assert((unsigned long long)(%s) == (unsigned long long)(%s), \"%s\");\n"
                             % (macro, value, macro))
            for layout in layouts:
                handle.write("_Static_assert(%s, \"%s\");\n" % (layout, layout))
        command = [compiler, "-fsyntax-only"] + list(defines) + ["-I" + d for d in includes] + [source]
        result = subprocess.run(command, capture_output=True, text=True)
        if result.returncode:
            print(result.stderr)
            return 1
    return 0


def compare_function(text, name, ret, arguments, kind_of):
    """The problem with the table's declaration of `name` against the preprocessed headers, or None."""
    declared = find_declaration(text, name)
    if not declared:
        return "%s: not declared by the headers" % name
    declared_ret, declared_arguments = declared
    problems = []
    try:
        if len(declared_arguments) != len(arguments):
            problems.append("%d arguments declared, %d in the table" % (len(declared_arguments), len(arguments)))
        elif kind_of(declared_ret) != kind_of(ret):
            problems.append("returns %s, the table says %s" % (declared_ret, ret))
        else:
            for index, (theirs, ours) in enumerate(zip(declared_arguments, arguments)):
                if kind_of(theirs) != kind_of(ours):
                    problems.append("argument %d is '%s', the table says '%s'" % (index + 1, theirs, ours))
    except ValueError as error:
        problems = [str(error)]
    return "%s: %s" % (name, "; ".join(problems)) if problems else None


def check_functions(text, functions, kind_of):
    """Prints the problem of every (name, return type, arguments) row that differs from the headers; their number."""
    failures = 0
    for name, ret, arguments in functions:
        problem = compare_function(text, name, ret, arguments, kind_of)
        if problem:
            failures += 1
            print(problem)
    return failures


def summary(what, includes, failures):
    print("%s checked against %s: %s" % (what, ", ".join(includes), "FAILED" if failures else "ok"))
    return 1 if failures else 0


def check_openssl(compiler):
    """openssl.hpp: its two X-macro tables and every constant whose comment names a macro."""
    includes = ["/usr/include", "/usr/include/x86_64-linux-gnu"]
    text = open(OPENSSL_HEADER, encoding="utf-8").read()
    functions = [(match["name"], match["ret"].strip(), split_arguments(match["args"])) for match in
                 re.finditer(r"^\s*F\((?P<ret>[^,]+),\s*(?P<name>\w+),\s*\((?P<args>[^)]*)\)\)", text, re.M)]
    constants = [(match["macro"], re.sub(r"(?<=[0-9a-fA-F])(ull|ULL)\b", "ULL", match["value"].strip())) for match in
                 re.finditer(r"inline constexpr (?P<type>[\w ]+?) k\w+ = (?P<value>[^;]+);\s*//\s*"
                             r"(?P<macro>[A-Z][A-Za-z0-9_]+)\b", text)]
    if not functions or not constants:
        raise SystemExit("found no table in " + OPENSSL_HEADER)
    defines = ["-DOPENSSL_API_COMPAT=0x30000000L"]
    failures = check_constants(compiler, includes, OPENSSL_INCLUDES, constants, defines=defines)
    failures += check_functions(preprocess(compiler, includes, OPENSSL_INCLUDES, defines), functions, kind)
    return summary("%d functions and %d constants" % (len(functions), len(constants)), includes, failures)


def check_library(compiler, library):
    """An abi.hpp whose `#define <table>` lists F(ret, name, (arguments)) rows, whose constants carry a comment naming a
    `<macros>...` macro or enumerator and, with `structs`, whose static_asserts pin sizeof and offsetof numbers."""
    path = os.path.join(ROOT, "include", "maicord", "platform", *library["path"].split("/"))
    SCALARS.update(library["scalars"])
    kind_of = library_kind(library["enums"], library.get("callbacks"))
    includes, structs = library.get("includes", ("/usr/include",)), library.get("structs")
    text = open(path, encoding="utf-8").read()
    rows = text[text.index("#define " + library["table"]):text.index("struct Api")].replace("\\\n", " ")
    functions = [(match["name"], match["ret"].strip(), [parameter_type(p) for p in split_arguments(match["args"])])
                 for match in re.finditer(r"F\((?P<ret>[^,]+),\s*(?P<name>\w+),\s*\((?P<args>.*?)\)\)", rows, re.S)]
    constants = [(match["macro"], match["value"].strip()) for match in re.finditer(
        r"inline constexpr (?P<type>[\w ]+?) k\w+ = (?P<value>[^;]+);\s*//\s*(?P<macro>%s[A-Za-z0-9_]+)"
        % library["macros"], text)]
    layouts = []
    if structs:
        layouts = ["sizeof(%s) == %s" % (structs[match["type"]], match["size"])
                   for match in re.finditer(r"sizeof\((?P<type>\w+)\) == (?P<size>\d+)", text)]
        layouts += ["offsetof(%s, %s) == %s" % (structs[match["type"]], match["field"], match["offset"]) for match in
                    re.finditer(r"__builtin_offsetof\((?P<type>\w+), (?P<field>\w+)\) == (?P<offset>\d+)", text)]
    if not functions or not constants or (structs and not layouts):
        raise SystemExit("found no table in " + path)
    failures = check_constants(compiler, includes, library["headers"], constants, layouts)
    failures += check_functions(preprocess(compiler, includes, library["headers"]), functions, kind_of)
    what = "%d functions, %d constants and %d layouts" % (len(functions), len(constants), len(layouts)) if structs else \
        "%d functions and %d constants" % (len(functions), len(constants))
    return summary(what, includes, failures)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("library", choices=["openssl"] + list(LIBRARIES))
    parser.add_argument("--compiler", default="cc")
    arguments = parser.parse_args()
    if arguments.library == "openssl":
        return check_openssl(arguments.compiler)
    return check_library(arguments.compiler, LIBRARIES[arguments.library])


if __name__ == "__main__":
    sys.exit(main())
