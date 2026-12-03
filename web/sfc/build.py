"""Build a single-threaded Super Famicom player with emcc and em++ on PATH."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import argparse
import shutil
import subprocess
from clocked_dsp import prepare_dsp

here = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
ares = here.parents[1]
parser.add_argument('out', type=Path)
parser.add_argument('--reference', action='store_true', help='Use ares’ original DSP fibers for comparison')
args = parser.parse_args()
out = args.out.resolve()
public = out / 'public'
public.mkdir(parents=True, exist_ok=True)


def write(name, value):
    """Write generated files under the build directory, keeping the checkout read-only."""
    path = out / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(value)


def overlay(source, name, replacements):
    """Adapt only the build copy and fail loudly if the fork changes under the patch."""
    body = (ares / source).read_text()
    for before, after in replacements:
        if body.count(before) != 1:
            raise ValueError(f"Unexpected {source}: {before}")
        body = body.replace(before, after)
    write(name, body)


def byte_array(name, file):
    """Embed a source asset as a fixed-size array for ares's span-based interfaces."""
    return f'inline constexpr unsigned char {name}[] = {{' + ','.join(map(str, file.read_bytes())) + '};\n'


system = ares / 'ares/System/Super Famicom'
write('resources.hpp', byte_array('ipl', system/'ipl.rom') + byte_array('boards', system/'boards.bml'))
# Desktop builds generate the full resource catalog using native sourcery. This frontend only needs the three crosshairs.
sprites = ares/'ares/ares/resource/sprite/sfc'
write('ares/resource/resource.hpp', '#pragma once\nnamespace Resource::Sprite::SuperFamicom {\n' +
      ''.join(byte_array('Crosshair'+color.title(), sprites/f'crosshair-{color}.png') for color in ('blue', 'green', 'red')) + '}\n')
overlay('ares/ares/ares.cpp.in', 'core.cpp', [
    ('#include <ares/resource/resource.cpp>', '#include <ares/resource/resource.hpp>'),
    ('@ARES_NAME@', 'ares'), ('@ARES_VERSION@', 'SNES WebAssembly'),
    ('@ARES_LEGAL_COPYRIGHT_SHORT@', 'ares contributors'),
    ('"@ARES_WEBSITE@"', '"ares-emu.net"'), ('"https://@ARES_WEBSITE@/"', '"https://ares-emu.net/"'),
])

includes = [out, ares, ares/'ares', ares/'nall', ares/'thirdparty']
if not args.reference:
    includes.insert(0, prepare_dsp(ares, out/'clocked'))

flags = ['-O3', '-flto', '-DNDEBUG', '-DCORE_SFC', '-fwrapv', '-fno-strict-aliasing',
         *['-I' + str(path) for path in includes]]
sources = [here/'fibers.c', here/'host.cpp', out/'core.cpp', ares/'nall/nall/nall.cpp', ares/'ares/sfc/sfc.cpp']
for cpu in ('wdc65816', 'spc700', 'gsu', 'arm7tdmi', 'hg51b', 'upd96050'):
    sources.append(ares/f'ares/component/processor/{cpu}/{cpu}.cpp')

def compile_object(args):
    """Compile C and C++ with their respective drivers, for the interpreter and its worker host."""
    index, source = args
    target = out / f'{index}-{source.stem}.o'
    compiler = ['emcc'] if source.suffix == '.c' else ['em++', '-std=c++20', '-fno-char8_t']
    subprocess.run([*compiler, *flags, '-c', source, '-o', target], check=True)
    return target


with ThreadPoolExecutor(max_workers=4) as pool:
    objects = list(pool.map(compile_object, enumerate(sources)))

subprocess.run(['em++', '-O3', '-Wl,--lto-O3', '-sASYNCIFY', '-sMODULARIZE', '-sEXPORT_ES6',
                '-sENVIRONMENT=worker', '-sALLOW_MEMORY_GROWTH', '-sSTACK_SIZE=1048576',
                '-sEXPORTED_FUNCTIONS=_malloc,_free', '-sEXPORTED_RUNTIME_METHODS=HEAPU8',
                *objects, '-o', public/'ares.mjs'], check=True)
for filename in ('index.html', 'player.js', 'worker.js'):
    shutil.copy2(here / filename, public / filename)
