#!/usr/bin/env python3
"""Keeps the hand-written GLSL of the Linux client in step with the HLSL of the Windows client.

Every src/render/shaders/<x>.hlsl the shader pack builds (`set packed` and the fxc commands of rules/generated.txt) has
a twin src/render/shaders/gles/<x>.glsl, and the first line of the twin records which
HLSL it was written against:

    // twin: src/render/shaders/<x>.hlsl <the first 16 hex digits of the SHA-256 of the HLSL, line ends as LF>

An HLSL file that changes without its twin's line changing fails this check, naming the twin. The remedy is to port the
change to the GLSL (src/render/shaders/gles/README.md says how), review the pair side by side, then record the new hash:

    python tools/check_shader_twins.py --stamp <x>      (one twin at a time: stamping is the statement "this twin matches")

Every build runs the check through tools/check_source_rules.py, again whenever a shader or a twin changes.
"""
import hashlib
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SHADER_RULES = ROOT / 'rules' / 'generated.txt'
SHADER_DIRECTORY = 'src/render/shaders'
GLSL_DIRECTORY = ROOT / 'src' / 'render' / 'shaders' / 'gles'
HEADER = re.compile(r'^// twin: (\S+) ([0-9a-f]{16})$')


def packed_shaders():
    """(name, profile, entry, source path, defines) of every shader of the Windows shader pack, in pack order: the
    `set packed NAME=HEADER...` list of rules/generated.txt and the fxc command that makes each header there."""
    statements = []
    for line in SHADER_RULES.read_text().splitlines():
        if not line.strip() or line.lstrip().startswith('#'):
            continue
        if line[0] in ' \t':
            statements[-1] += line.split()
        else:
            statements.append(line.split())
    headers, packed = {}, []
    for words in statements:
        if words[:2] == ['set', 'packed']:
            packed = [word.split('=', 1) for word in words[2:]]
        elif words[0] == 'generate' and 'RUN' in words and words[words.index('RUN') + 1] == 'fxc':
            run = words[words.index('RUN') + 1:]
            source = words[words.index('FROM') + 1].replace('${shaders}', SHADER_DIRECTORY)
            headers[words[1]] = (run[run.index('/T') + 1], run[run.index('/E') + 1], source,
                                 [run[at + 1] for at, word in enumerate(run) if word == '/D'])
    return [(name,) + headers[header] for name, header in packed]


def packed_sources():
    """The HLSL files (repository-relative, POSIX) of the client shader directory the shader pack builds (the Go Live
    encoder's, elsewhere, are Windows only)."""
    sources = []
    for shader in packed_shaders():
        if shader[3].startswith(SHADER_DIRECTORY + '/') and shader[3] not in sources:
            sources.append(shader[3])
    return sources


def digest(hlsl):
    data = (ROOT / hlsl).read_bytes().replace(b'\r\n', b'\n')
    return hashlib.sha256(data).hexdigest()[:16]


def twin_of(hlsl):
    return GLSL_DIRECTORY / (pathlib.PurePosixPath(hlsl).stem + '.glsl')


def recorded(twin):
    """(HLSL path, hash) of the first line of a twin, or None."""
    first = twin.read_text().split('\n', 1)[0].rstrip('\r')
    match = HEADER.match(first)
    return match.groups() if match else None


def check():
    problems = []
    sources = packed_sources()
    for hlsl in sources:
        twin = twin_of(hlsl)
        name = twin.relative_to(ROOT).as_posix()
        if not twin.is_file():
            problems.append('%s has no GLSL twin: write %s (src/render/shaders/gles/README.md)' % (hlsl, name))
            continue
        header = recorded(twin)
        if not header:
            problems.append('%s: the first line must be "// twin: %s <hash>"' % (name, hlsl))
        elif header[0] != hlsl:
            problems.append('%s names %s as its twin, but it is the twin of %s' % (name, header[0], hlsl))
        elif header[1] != digest(hlsl):
            problems.append('%s changed since its GLSL twin %s was written against it (recorded %s, now %s): port the '
                            'change, review the pair, then run: python tools/check_shader_twins.py --stamp %s' % (
                                hlsl, name, header[1], digest(hlsl), twin.stem))
    for twin in sorted(GLSL_DIRECTORY.glob('*.glsl')):
        if not any(twin_of(hlsl) == twin for hlsl in sources):
            problems.append('%s is the twin of no packed HLSL file' % twin.relative_to(ROOT).as_posix())
    return problems


def stamp(name):
    for hlsl in packed_sources():
        twin = twin_of(hlsl)
        if twin.stem == name:
            lines = twin.read_text().split('\n')
            lines[0] = '// twin: %s %s' % (hlsl, digest(hlsl))
            twin.write_text('\n'.join(lines), newline='\n')
            print('%s now records %s %s' % (twin.relative_to(ROOT).as_posix(), hlsl, digest(hlsl)))
            return 0
    print('error: no twin named %s (one of: %s)' % (name, ', '.join(twin_of(h).stem for h in packed_sources())))
    return 1


def main(arguments):
    if arguments[:1] == ['--stamp'] and len(arguments) == 2:
        return stamp(arguments[1])
    if arguments:
        print(__doc__)
        return 2
    problems = check()
    for problem in problems:
        print('error: ' + problem)
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
