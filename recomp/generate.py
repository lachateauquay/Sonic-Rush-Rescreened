"""Prepare the pinned host, ARM7 banks and ARM9 function bundle."""
from pathlib import Path
import os,sys,shutil,json,subprocess,struct
# Keep the portable launcher's short drive alias for the MinGW linker.
project=Path(sys.argv[1]).absolute()
rom=Path(sys.argv[2]).absolute()
work=Path(sys.argv[3]).absolute()
deps=Path(os.environ.get('RUSH_DEPS',work.parent/'deps')).absolute()
path=project/'scripts/build_windows.py'
source=path.read_text(encoding='utf8')
if os.environ.get("RUSH_PORTABLE") == "1":
    for arg in ("options.toolchain", "options.work_dir", "options.toml_header"):
        source=source.replace(arg+".resolve()", arg+".absolute()")
source=source.replace('Use the pinned upstream rushrecomp ARM{cpu} config listed in README.md', 'Unexpected generated ARM{cpu} configuration')
# With these entry points the weighted partitioner fills only 31 of 32
# requested shards. Request 24 complete shards and retain strict validation.
source=source.replace('shards = 32 if cpu == 9 else 16', 'shards = 24 if cpu == 9 else 16')
start=source.index('    runner_build = workspace')
source=source[:start]+'    return\n'+source[source.index('def main():'):]
if os.name != "nt":
    # Only build the portable host translator. Never build the Windows SDL frontend.
    source=source[:source.index('    if os.name != "nt":')] + source[source.index("    if options.jobs < 1:"):]
    source=source.replace('compiler_path / "cmake.exe"', 'Path(shutil.which("cmake")).absolute()').replace('"MinGW Makefiles"', '"Ninja"')
    source=source.replace('"nds_recompile.exe"', '"nds_recompile"')
# The pinned build driver also names the September archives and its runner
# patch series. Use the reviewed rebase against this manifest's engine.
start=source.index("    patches = (")
end=source.index("    for checkout, name in patches:", start)
source=source[:start]+"""    for filename in ("frontend.cpp", "frontend.h"):
        frontend = nds / "runner/src" / filename
        frontend.write_bytes(frontend.read_bytes().replace(bytes((13,10)), bytes((10,))))
    patches = ((nds, RUNNER_PATCH), (ui, "recomp-ui.patch"))
"""+source[end:]
# The function provider consumes the complete ARM9 images. Static banks
# remain the ARM7 path, including the three work RAM configurations.
start=source.index("        title_bank = ")
end=source.index('        run(str(recompile), "--config", str(nds / f"bios/',start)
source=source[:start]+"        if cpu == 7:\n"+''.join("    "+line for line in source[start:end].splitlines(True))+source[end:]
start=source.index("    if options.experimental_arm9_coverage:",source.index("    checked_banks ="))
end=source.index("    registration +=",start)
source=source[:start]+'    registration = ["sonic_arm7_main"]\n'+source[end:]
source=source[:source.index("    patched_jump_checks =")]+"    return\n"+source[source.index("def main():"):]
scope={'RUNNER_PATCH':Path(__file__).absolute().with_name("rush05.patch"),'__file__'  :str(path),'__name__':'upstream'}
exec(compile(source,str(path),'exec'),scope)
scope['ARCHIVES'].pop('sdl')
downloads=json.loads(Path(__file__).with_name('windows').joinpath('downloads.json').read_text())
for key, component in (('nds','ndsrecomp'), ('nds/external/arm-recomp-core','arm-recomp-core')):
    archive, = [Path(k).name for k in downloads if k.startswith('deps/'+component+'-')]
    scope['ARCHIVES'][key]=archive
for service in ('audio','diagnostics','input','mod','persistence','presentation'):
    component=f'recomp-{service}-core'
    archive, = [Path(k).name for k in downloads if k.startswith('deps/'+component+'-')]
    scope['ARCHIVES']['nds/external/'+component]=archive
# Generate outside the translator workspace, which is recreated on each run.
from arm_config import config
configs = work.parent / 'cpu-configs'
configs.mkdir(exist_ok=True, parents=True)
scope['RUSH_CONFIG_HASHES'] = {
    7: '950b3d812d4f1cb0c3e96723efaf5f14eb61eda6804f6175bd38051f60151f75',
    9: 'd8e95b57ffc788213aa91d34ef31b560688ddbb09399c90cd102fa6caea01dfa',
}
data = rom.read_bytes()
for cpu in (7, 9):
    (configs / f'arm{cpu}.toml').write_bytes(config(data, cpu).encode('ascii'))
overlay_at, overlay_size = struct.unpack_from('<II',data,0x50)
if overlay_size != 64:
    raise ValueError("Expected two USA ARM9 overlays")
overlays = []
for n in range(2):
    index, base, size, bss, start, end, _, _ = struct.unpack_from('<8I',data,overlay_at+32*n)
    if index != n or base != 0x022c5c80:
        raise ValueError("Unexpected USA overlay table")
    template = "arm9-overlay-coverage" if not n else "arm9-replay-overlay1"
    config_file = configs / f"overlay{n}.toml"
    text = (project / "config" / (template + ".toml")).read_text(encoding="utf8")
    config_file.write_text(text.split("[[function]]")[0] +
        f"\n[overlay]\nstatic_init_start = {start}\nstatic_init_end = {end}\n",encoding="utf8")
    overlays.extend(["--program",config_file,work/"images"/f"arm9-overlay{n}.bin"])
del data
sys.argv=[str(path),'--rom',str(rom),'--archives',str(deps),'--rush-config-dir',str(configs),
          '--toml-header',str(deps/'toml.hpp'),'--toolchain',str(Path(shutil.which('cmake')).absolute().parent.parent),
          '--work-dir',str(work),'--jobs',os.environ.get('RUSH_JOBS','10'),'--experimental-arm7-coverage','--experimental-arm9-coverage']
if scope['main']():
    sys.exit(1)
functions = work / 'functions'
functions.mkdir(exist_ok=True)
from bank_hooks import site_table
guards = site_table((work/'images/arm9.bin').read_bytes(),
                    (work/'images/arm9-overlay0.bin').read_bytes())
(functions/'rush_sites.inc').write_bytes(guards.encode('ascii'))
exe = work / 'recompiler-build' / ('nds_recompile.exe' if os.name == 'nt' else 'nds_recompile')
subprocess.run([exe, '--discover', functions/'arm9.map.json', '--emit-functions', functions,
                '--prefix','fn9','--nds-timing','--program',configs/'arm9.toml',work/'images/arm9.bin',
                *overlays,'--program',work/'nds/bios/freebios9.toml',work/'images/freebios9.bin'],check=True)
