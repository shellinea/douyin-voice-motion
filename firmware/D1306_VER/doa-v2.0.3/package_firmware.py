"""Build the lab image from the verified 2.0.2 layout and merged 2.0.3 code."""
import binascii
import hashlib
import json
import struct
from pathlib import Path

out = Path(__file__).resolve().parent
old = (out.parent / "doa-v2.0.2/D1306_doa_V2.0.2.bin").read_bytes()
work = out.parents[1] / "build-d203"
code = (work / "user_code/user_code.bin").read_bytes()
cpu = (work / "cpu.bin").read_bytes()
sha = lambda data: hashlib.sha256(data).hexdigest()
assert sha(old) == "56da4e4a9464f53e8965847da97e7ade7328ff586bc297abab8d5229383a3366"
assert sha(cpu) == "c2a62b33318256e43a3277f827eef46080f1324360258d63269353d4f0e9bdfe"
assert code.count(cpu) == 1
dsp = (work / "user_code/[1]code.bin").read_bytes()
assert len(dsp) == 121024 and code.count(dsp) == 1 and old.count(dsp) == 2
assert len(code) == len(cpu) + len(dsp) + 36
table = bytearray(old[0x6000:0x6000+278])
assert old[0x8000:0x8000+278] == table
assert struct.unpack_from("<I",table,144)[0] == 0x20002
struct.pack_into("<I",table,144,0x20003)
image = bytearray(old)
parts = []
for i,name in enumerate(["code1","code2","asr","dnn","voice","user_file"]):
    pos = 166+17*i
    version,start,size,crc,status = struct.unpack_from("<IIIIB",table,pos)
    limit = struct.unpack_from("<I",table,pos+21 if i<5 else 268)[0]
    assert binascii.crc_hqx(old[start:start+size],0) == crc
    if i<2:
        assert version == 102 and size <= len(code) <= limit-start
        version += 1
        size = len(code)
        crc = binascii.crc_hqx(code,0)
        image[start:start+size] = code
        struct.pack_into("<IIIIB",table,pos,version,start,size,crc,status)
    assert start+size <= limit
    parts.append(dict(name=name,offset=start,size=size,version=version,crc16=crc))
checksum = sum(table[:276]) & 65535
struct.pack_into("<H",table,276,checksum)
for start in (0x6000,0x8000):
    image[start:start+278] = table
assert image[:0x6000] == old[:0x6000]
assert image[parts[2]["offset"]:] == old[parts[2]["offset"]:]
assert len(image) == len(old)
path = out / "D1306_doa_V2.0.3.bin"
path.write_bytes(image)
data = path.read_bytes()
for start in (0x6000,0x8000):
    t = data[start:start+278]
    assert t == table and sum(t[:276]) & 65535 == struct.unpack_from("<H",t,276)[0]
    for i in range(6):
        v,p,n,c,_ = struct.unpack_from("<IIIIB",t,166+17*i)
        assert binascii.crc_hqx(data[p:p+n],0) == c
        if i<2:
            assert data[p:p+n] == code
manifest = dict(file=path.name, size=len(data), sha256=sha(data), baseline_sha256=sha(old),
                software_version=0x20003, partition_table_checksum=checksum,
                partitions=parts, hardware_tested=False, server_published=False,
                release_status="lab only; not for ESP32-S3")
(out/"manifest.json").write_text(json.dumps(manifest,indent=2),encoding="utf8")
print(sha(data),len(data),checksum,parts[0])
