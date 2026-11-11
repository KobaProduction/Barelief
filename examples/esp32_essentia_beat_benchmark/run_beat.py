#!/usr/bin/env python3
"""Hardware research run with mandatory verified full-flash restore.

This is NOT a production bootloader updater. The whole 4MiB original flash
image must be safely read and hashed before invoking this script.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import time

import serial
from serial.tools import list_ports

def digest(path:Path)->str:
    h=hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda:f.read(1024*1024),b""):
            h.update(block)
    return h.hexdigest()

def run(command:list[str],timeout:int,log:Path)->str:
    outcome=subprocess.run(command,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,
                           text=True,encoding="utf8",errors="replace",timeout=timeout)
    if log.exists():raise FileExistsError(log)
    log.write_text(outcome.stdout,encoding="utf8")
    if outcome.returncode:
        raise RuntimeError(f"Command failed ({outcome.returncode}): {command[0:7]} / {log}")
    return outcome.stdout

def assert_board(port:str,mac:str,evidence:Path)->None:
    matches=[p for p in list_ports.comports()
             if p.device.upper()==port.upper() and p.vid==0x1A86 and p.pid==0x7523]
    if len(matches)!=1:raise RuntimeError("Expected exactly one CH340 serial device")
    reply=run([sys.executable,"-m","esptool","--chip","esp32","--port",port,"chip-id"],60,
              evidence/"chip-id.log")
    if mac.lower() not in reply.lower() or "ESP32-D0WD-V3" not in reply:
        raise RuntimeError("Board identity mismatch: refusing flash")
    print("CHIP_CHECKED ESP32-D0WD-V3",flush=True)

def images(repo:Path,variant:str,flux_mode:str)->list[str]:
    suffix=("-minimal-" if flux_mode=="minimal" else "-")+variant
    base=repo/"cmake-build-release"/("esp32-beat"+suffix)
    files=[base/"bootloader/bootloader.bin",
           base/"partition_table/partition-table.bin",
           base/"esp32_essentia_beat_benchmark.bin"]
    if not all(p.is_file() and p.stat().st_size>0 for p in files):
        raise FileNotFoundError(str(files))
    return list(map(str,files))

def flash(port:str,repo:Path,variant:str,evidence:Path,flux_mode:str)->None:
    boot,part,app=images(repo,variant,flux_mode)
    cmd=[sys.executable,"-m","esptool","--chip","esp32","--port",port,
         "--baud","230400","--before","default-reset","--after","hard-reset",
         "write-flash","--flash-mode","dio","--flash-freq","80m",
         "--flash-size","4MB","0x1000",boot,"0x8000",part,"0x10000",app]
    reply=run(cmd,240,evidence/f"flash-{variant}.log")
    if reply.count("Hash of data verified")!=3:
        raise RuntimeError("App/bootloader/partition verification incomplete")
    print("FLASH_IMAGE_VERIFIED",variant,flush=True)

def capture(port:str,variant:str,evidence:Path)->dict:
    all_lines=[]
    with serial.Serial(port,115200,timeout=.5,dsrdtr=False,rtscts=False) as io:
        io.dtr=False
        io.rts=True
        time.sleep(.15)
        io.rts=False
        limit=time.monotonic()+180
        while time.monotonic()<limit:
            raw=io.readline()
            if raw:
                line=raw.decode("utf8",errors="replace").strip()
                if line:all_lines.append(line)
                if line.startswith(("BEAT_BENCH_END ","BEAT_BENCH_FAIL ")):break
    logfile=evidence/f"uart-{variant}.log"
    if logfile.exists():raise FileExistsError(logfile)
    logfile.write_text("\n".join(all_lines)+"\n",encoding="utf8")
    print("UART_CAPTURE",variant,len(all_lines),"lines",flush=True)
    for x in all_lines:
        if x.startswith(("BEAT_BENCH_START ","BAND_LAYOUT ","MEMORY ","BEAT_RESULT ",
                          "STAGE ","BEAT_BENCH_END ","BEAT_BENCH_FAIL ")):
            print(x,flush=True)
    if not any(x.startswith("BEAT_BENCH_END ") for x in all_lines):
        raise RuntimeError("No successful benchmark completion; see "+str(logfile))
    if sum(x.startswith("BEAT_RESULT ") for x in all_lines)!=3:
        raise RuntimeError("Not all three Degara blocks produced results")
    metrics=[x for x in all_lines if x.startswith("BEAT_BENCH_END ")]
    if "frames=1440" not in metrics[0] or "blocks=3" not in metrics[0]:
        raise RuntimeError("Unexpected frame/block count")
    return {"variant":variant,"finish":metrics[0],
            "uart_file":str(logfile),"lines":len(all_lines)}

def restore(port:str,backup:Path,sha:str,evidence:Path)->None:
    if digest(backup)!=sha:raise RuntimeError("Backup changed, cannot restore")
    print("RESTORE_BEGIN",flush=True)
    cmd=[sys.executable,"-m","esptool","--chip","esp32","--port",port,
         "--baud","230400","--before","default-reset","--after","hard-reset",
         "write-flash","--flash-mode","keep","--flash-freq","keep",
         "--flash-size","4MB","0x0",str(backup)]
    reply=run(cmd,900,evidence/"restore-write.log")
    if "Hash of data verified" not in reply:
        raise RuntimeError("Restore flash write verification incomplete")
    check=evidence/"restored-4mb-readback.bin"
    if check.exists():raise FileExistsError(check)
    run([sys.executable,"-m","esptool","--chip","esp32","--port",port,
         "--baud","230400","read-flash","0x0","0x400000",str(check)],
        500,evidence/"restore-readback.log")
    actual=digest(check)
    if actual!=sha:
        raise RuntimeError("CRITICAL: restored flash checksum mismatch; original backup preserved")
    print("RESTORE_VERIFIED",actual,flush=True)

def main()->int:
    cli=argparse.ArgumentParser()
    cli.add_argument("--port",required=True)
    cli.add_argument("--expected-mac",required=True)
    cli.add_argument("--backup",type=Path,required=True)
    cli.add_argument("--sha256",required=True)
    cli.add_argument("--flux-mode",choices=["generic","minimal"],default="generic")
    cli.add_argument("--evidence",type=Path,default=None,
                     help="New run-specific output directory, never overwrite evidence")
    a=cli.parse_args()
    if not re.fullmatch(r"[a-fA-F0-9]{64}",a.sha256):
        raise ValueError("Expected exact 64-digit backup SHA256")
    sha=a.sha256.lower()
    if not a.backup.is_file() or a.backup.stat().st_size!=4194304 or digest(a.backup)!=sha:
        raise RuntimeError("Full original flash image not verified; refusing any flash")
    source=Path(__file__).resolve().parent
    repo=source.parents[1]
    evidence=a.evidence or repo/".agent-workspace/esp32-beat-20261106"
    evidence.mkdir(parents=True,exist_ok=True)
    for name in ("full","compact"):images(repo,name,a.flux_mode)
    for name in ("chip-id.log","restore-write.log","restore-readback.log",
                 "restored-4mb-readback.bin","flash-full.log","flash-compact.log",
                 "uart-full.log","uart-compact.log"):
        if (evidence/name).exists():raise FileExistsError(evidence/name)
    assert_board(a.port,a.expected_mac,evidence)
    results=[]
    restore_needed=False
    try:
        for variant in ("full","compact"):
            # Mark recovery required BEFORE starting any write command.
            restore_needed=True
            flash(a.port,repo,variant,evidence,a.flux_mode)
            try:
                results.append(capture(a.port,variant,evidence))
            except RuntimeError as error:
                print("HARDWARE_VARIANT_FAILED",variant,str(error),flush=True)
                results.append({"variant":variant,"error":str(error)})
    finally:
        if restore_needed:restore(a.port,a.backup,sha,evidence)
    manifest={"status":"hardware_profiles_tested_original_flash_restored",
              "flux_mode":a.flux_mode,
              "board":"ESP32-D0WD-V3","backup_sha256":sha,"modes":results,
              "limitations":["Generated 120-BPM PCM only; not MIDI-annotated music",
                             "80s spectral storage figures are theoretical; on-device history is 512 rows",
                             "Serial feed does not model I2S or Bluetooth"]}
    result=evidence/"hardware-results.json"
    if result.exists():raise FileExistsError(result)
    result.write_text(json.dumps(manifest,ensure_ascii=False,indent=2)+"\n",encoding="utf8")
    print("HARDWARE_COMPARE_COMPLETE",result,flush=True)
    return 0

if __name__=="__main__":
    try:sys.exit(main())
    except Exception as error:
        print("HARDWARE_COMPARE_FAILED",type(error).__name__,str(error),flush=True)
        raise
