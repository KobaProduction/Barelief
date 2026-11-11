#!/usr/bin/env python3
"""Evaluate only the deterministic 120-BPM on-device signal.

Not a real-music beat accuracy experiment. Uses the fixed spectral window
center offset N/(2*Fout) without per-variant alignment optimization.
"""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import re

CENTER_OFFSET_S=4096/(2*36000)
TOLERANCE_S=.070
REFERENCE_BEATS=[i*.5 for i in range(1,49)]

def match_count(pred:list[float],ref:list[float],tol:float)->int:
    scores=[[0]*(len(ref)+1) for _ in range(len(pred)+1)]
    for i,a in enumerate(pred,1):
        for j,b in enumerate(ref,1):
            scores[i][j]=max(scores[i-1][j],scores[i][j-1])
            if abs(a-b)<=tol:
                scores[i][j]=max(scores[i][j],scores[i-1][j-1]+1)
    return scores[-1][-1]

def evaluate(path:Path)->dict:
    content=path.read_text(encoding="utf8",errors="replace").splitlines()
    ticks=[]
    bpm=[]
    for line in content:
        match=re.search(r"BEAT_TICK block=(\d+) local_s=([\d.]+)",line)
        if match:
            block=int(match.group(1))
            ticks.append(8*block+float(match.group(2))+CENTER_OFFSET_S)
        match=re.search(r"BEAT_RESULT block=(\d+) bpm=([\d.]+) ticks=(\d+)",line)
        if match:bpm.append([int(match.group(1)),float(match.group(2)),int(match.group(3))])
    if len(bpm)!=3 or sorted(x[0] for x in bpm)!=[0,1,2]:
        raise RuntimeError(f"Incomplete hardware result in {path}")
    if len(ticks)!=sum(x[2] for x in bpm):
        raise RuntimeError("Tick count mismatch")
    if not all(ticks[i]<ticks[i+1] for i in range(len(ticks)-1)):
        raise RuntimeError("Beat times are not increasing")
    true=match_count(ticks,REFERENCE_BEATS,TOLERANCE_S)
    precision=true/len(ticks) if ticks else 0
    recall=true/len(REFERENCE_BEATS)
    return {
        "source":"deterministic_ondevice_120bpm_synthetic_pcm",
        "decoder":"48kHz Q15 Speex to 36kHz, 4096 periodic Hann, hop600",
        "reference_beats":[REFERENCE_BEATS[0],REFERENCE_BEATS[-1]],
        "reference_beat_count":len(REFERENCE_BEATS),
        "first_full_rfft_warmup_beat_t0_excluded":True,
        "matching":"maximum cardinality ordered DP within ±70 ms",
        "spectral_center_correction_s":CENTER_OFFSET_S,
        "resampler_latency_correction_s":0.,
        "predicted_beat_count":len(ticks),
        "matches":true,
        "precision":precision,"recall":recall,
        "f1":2*precision*recall/(precision+recall) if precision+recall else 0,
        "bpms":[x[1] for x in bpm],
        "bpm_mae":sum(abs(x[1]-120.) for x in bpm)/len(bpm),
        "no_claims":["not human annotated music", "does not cover arbitrary tempo/music",
                     "one synthetic source only"],
    }

def main()->None:
    cli=argparse.ArgumentParser()
    cli.add_argument("evidence",type=Path)
    a=cli.parse_args()
    data={name:evaluate(a.evidence/f"uart-{name}.log") for name in ["full","compact"]}
    dest=a.evidence/"synthetic-beat-accuracy.json"
    if dest.exists():raise FileExistsError(dest)
    dest.write_text(json.dumps(data,ensure_ascii=False,indent=2)+"\n",encoding="utf8")
    for name,item in data.items():
        print("SYNTHETIC_BEAT",name,"tp",item["matches"],"pred",item["predicted_beat_count"],
              "ref",item["reference_beat_count"],"f1",round(item["f1"],5),
              "bpm_mae",round(item["bpm_mae"],5))
    print("EVAL_WRITTEN",dest)

if __name__=="__main__":main()
