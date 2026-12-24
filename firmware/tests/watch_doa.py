"""Show only DOA, wake, VAD and playback markers. No raw logs saved."""
import argparse
import re
import sys
import time

marker = re.compile(
    r"(?:audio_hardware: (?:recv detect wakeup|recv doa report: \d+|vad (?:start|end)|START|FINISH|CMD_PLAYER_STOP|FORCE STOP|SKIP END)"
    r"|doa: (?:VAD #\d+ (?:start|\+\d+ ms angle=\d+ (?:queued|ignored during playback)"
    r"|applied angle=\d+ pulse=\d+ same_anchor=\d|no angle within \d+ ms|ignored: (?:hold|motor lock/power))"
    r"|DOA focus pulse=\d+ move_ms=\d+ hold_ms=\d+|VAD wait expired without angle)"
    r"|QMSD-MAIN: (?:Power off ING|Entering wakeup mode|Playing welcome audio)"
    r"|audio_hardware: recv keepalive: [0-9, ]+"
    r"|chat: (?:single chat start|single chat end|continuous chat start|continuous chat end)"
    r"|DOA fade failed)"
)


def show(raw):
    line = raw.decode("utf8", errors="ignore")
    event = marker.search(line)
    if event:
        stamp = re.search(r"\((\d+)\)", line)
        print(stamp[1] if stamp else "-", event[0], flush=True)
    return bool(event)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="COM4", help="use - for stdin")
    parser.add_argument("--seconds", type=int, default=90)
    args = parser.parse_args()
    if args.port == "-":
        for row in sys.stdin.buffer:
            show(row)
    else:
        import serial
        with serial.Serial(port=None, baudrate=115200, timeout=.25) as port:
            port.dtr = port.rts = False
            port.port = args.port
            port.open()
            end = time.monotonic() + args.seconds
            report = time.monotonic() + 10
            count = events = 0
            tags = set()
            while time.monotonic() < end:
                data = port.readline(1024)
                count += len(data)
                tag = re.search(rb"\(\d+\) ([\w.-]{1,32}):", data)
                if tag and tag[1] in (b"QMSD-MAIN", b"BATTERY", b"doa", b"chat",
                                      b"audio_hardware", b"motor", b"wifi", b"power"):
                    tags.add(tag[1].decode())
                events += show(data)
                if time.monotonic() >= report:
                    print(f"serial bytes={count} matched={events} tags={sorted(tags)}", flush=True)
                    report += 10
            print(f"total bytes={count} matched={events}", flush=True)
