"""Run the pinned rush05 Windows build through bank generation only."""
from pathlib import Path
import os,sys,shutil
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
scope={'__file__' :str(path),'__name__':'upstream'}
exec(compile(source,str(path),'exec'),scope)
scope['ARCHIVES'].pop('sdl')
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
del data
sys.argv=[str(path),'--rom',str(rom),'--archives',str(deps),'--rush-config-dir',str(configs),
          '--toml-header',str(deps/'toml.hpp'),'--toolchain',str(Path(shutil.which('cmake')).absolute().parent.parent),
          '--work-dir',str(work),'--jobs',os.environ.get('RUSH_JOBS','10'),'--experimental-arm7-coverage','--experimental-arm9-coverage']
sys.exit(scope['main']())
