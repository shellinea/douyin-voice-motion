"""Read a saved log on this PC. Print only numeric jaw_lab events, never transcript data."""
from collections import Counter
from pathlib import Path
import re
import sys

def summarize(lines):
    sessions = []
    counters = Counter()
    current = None
    for line in lines:
        if "jaw_lab:" not in line:
            continue
        event = line.split("jaw_lab:", 1)[1].strip()
        fields = dict(re.findall(r"(\w+)=(\d+)", event))
        if event.startswith("manual_raw="):
            state = event[11:].split()[0]
            if state in ("start", "segment", "end"):
                counters[state] += 1
        if event.startswith("pcm_start_us="):
            current = Counter()
            sessions.append(current)
        if current is None:
            continue
        if "target_ms" in fields:
            current["targets"] += 1
            current["overflow"] += fields.get("queued")=="0"
            current["open"] += fields.get("pose")=="2"
        if event.startswith("blocked "):
            current["blocked"] += 1
        if "pulse" in fields and "t" in fields:
            name = {"0":"close", "1":"relax", "2":"applied"}.get(fields.get("pose"))
            if name:
                current[name] += 1
        if event.startswith("rebase "):
            current["rebase"] += 1
        if event.startswith(("pcm_end ", "cancel ")):
            current["bytes"] = int(fields.get("bytes",0))
            current["cancel"] += event.startswith("cancel ")
    return counters, sessions

def main():
    if len(sys.argv)!=2:
        raise SystemExit("python lab/summary.py serial.log")
    with Path(sys.argv[1]).open(encoding="utf-8",errors="replace") as f:
        c,sessions=summarize(f)
    print("RAW start/segment/end:", c["start"],c["segment"],c["end"])
    print("stream ms open_targets open_commands relax close blocked rebase overflow cancel")
    for i,s in enumerate(sessions,1):
        print(i, s["bytes"]//32 if s["bytes"] else "-", *(s[k] for k in
              ("open","applied","relax","close","blocked","rebase","overflow","cancel")))
    if not sessions:
        print("No PCM markers. Check lab firmware, INFO logging and 16 kHz mono S16 audio.")
    print("Software requests only. No physical servo feedback.")

if __name__=="__main__":
    main()
