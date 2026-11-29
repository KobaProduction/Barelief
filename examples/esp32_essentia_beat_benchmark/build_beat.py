#!/usr/bin/env python3
"""Build an isolated ESP-IDF 6.1 research configuration; no flash or shared build."""
from __future__ import annotations
import argparse
import os
from pathlib import Path
import subprocess
import sys

def main() -> int:
    cli=argparse.ArgumentParser()
    cli.add_argument("variant",choices=["full","compact","compact-notes"])
    cli.add_argument("--dsp-source",type=Path,default=None)
    cli.add_argument("--bdsp-source",type=Path,default=None)
    cli.add_argument("--flux-mode",choices=["generic","minimal"],default="generic")
    a=cli.parse_args()
    source=Path(__file__).resolve().parent
    repo=source.parents[1]
    home=Path.home()
    idf=home/"CLionProjects/esp-idf"
    venv=home/".espressif/python_env/idf6.1_py3.14_env"
    xtensa=home/".platformio/tools/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin"
    dsp=a.dsp_source or (home/".codex/worktrees/standalone-spectrum/barelief/cmake-build-release/article-spectrum-deps/esp-dsp")
    if a.bdsp_source is None:
        sys.path.insert(0,str(repo/"scripts"))
        from project_environment import resolve
        configured=resolve(repo).get("BDSP_SOURCE_DIR")
        if not configured:
            cli.error("Set BDSP_SOURCE_DIR in .env.local or pass --bdsp-source")
        a.bdsp_source=Path(configured)
    bdsp=a.bdsp_source.resolve()
    build=repo/"cmake-build-release"/(
        "esp32-beat-"+("minimal-" if a.flux_mode=="minimal" else "")+a.variant)
    evidence=repo/".agent-workspace/esp32-beat-20261106"
    evidence.mkdir(exist_ok=True,parents=True)
    py=venv/"Scripts/python.exe"
    for path in (idf/"tools/idf.py",py,xtensa/"xtensa-esp32-elf-g++.exe",dsp/"CMakeLists.txt",bdsp/"include/BDSP/types.h"):
        if not path.is_file():
            raise FileNotFoundError(path)
    pinned="a53a0756833c045311ea1d79a2badf495cdfde4c"
    actual=subprocess.run(["git","-C",str(dsp),"rev-parse","HEAD"],capture_output=True,text=True,check=True).stdout.strip()
    if actual!=pinned:raise RuntimeError(f"Wrong esp-dsp revision: {actual}, required {pinned}")
    pinned_bdsp="2c68056dfaeffba2f34fc64eee9bc9e331e83c7c"
    actual_bdsp=subprocess.check_output(["git","-C",str(bdsp),"rev-parse","HEAD"],text=True).strip()
    if actual_bdsp!=pinned_bdsp:
        raise RuntimeError(f"Wrong BDSP revision: {actual_bdsp}, required {pinned_bdsp}")
    env=os.environ.copy()
    env.update(IDF_PATH=str(idf),IDF_PYTHON_ENV_PATH=str(venv),
               IDF_TOOLS_PATH=str(home/".espressif"),ESP_IDF_VERSION="6.1",
               PYTHONUTF8="1")
    env["PATH"]=os.pathsep.join([
        str(venv/"Scripts"),str(xtensa),r"C:\Qt\Tools\CMake_64\bin",
        r"C:\Qt\Tools\Ninja",env.get("PATH","")
    ])
    flags=[
        "-DIDF_TARGET=esp32",
        f"-DBEAT_COMPACT={int(a.variant!='full')}",
        f"-DBEAT_NOTES={int(a.variant=='compact-notes')}",
        f"-DBEAT_MINIMAL_FLUX={int(a.flux_mode=='minimal')}",
        f"-DESP_DSP_SOURCE_DIR={dsp.as_posix()}",
        f"-DBDSP_SOURCE_DIR={bdsp.as_posix()}",
        f"-DSDKCONFIG={build/'sdkconfig'}",
        f"-DSDKCONFIG_DEFAULTS={source/'sdkconfig.defaults.240.flash80'}",
    ]
    cmd=[str(py),str(idf/"tools/idf.py"),"-C",str(source),"-B",str(build),*flags,"build"]
    log=evidence/("build-"+a.variant+("-minimal" if a.flux_mode=="minimal" else "")+".log")
    if log.exists():
        for attempt in range(1,100):
            candidate=evidence/("build-"+a.variant+("-minimal" if a.flux_mode=="minimal" else "")+f"-retry-{attempt}.log")
            if not candidate.exists():
                log=candidate
                break
        else:raise FileExistsError("No unused evidence log name")
    print("BUILD_BEGIN",a.variant,"source",source,"build",build,flush=True)
    with log.open("w",encoding="utf-8",errors="replace") as f:
        run=subprocess.run(cmd,env=env,stdout=f,stderr=subprocess.STDOUT,check=False)
    lines=log.read_text(encoding="utf8",errors="replace").splitlines()
    for line in lines[-70:]:print(line)
    print("BUILD_END",a.variant,run.returncode,flush=True)
    return run.returncode

if __name__=="__main__":
    sys.exit(main())
