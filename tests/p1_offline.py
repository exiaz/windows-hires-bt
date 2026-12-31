"""Verify project or upstream LDAC packets without playback or a driver."""

import argparse
import math
import re
import struct
import subprocess
import tempfile
import time
import wave
from pathlib import Path


def fixture(path, rate, bits, samples, silence=False):
    width = bits // 8
    level = 0 if silence else 1 << (bits - 6)
    cycle = b"".join(
        round(level * math.sin(2 * math.pi * 440 * i / rate)).to_bytes(
            width, "little", signed=True
        ) * 2
        for i in range(rate)
    )
    with wave.open(str(path), "wb") as wav:
        wav.setparams((2, width, rate, 0, "NONE", ""))
        wav.writeframes((cycle * (samples // rate + 1))[:samples * width * 2])


def parse_stream(data, rate, samples, mtu=679):
    offset = count = 0
    frames = []
    stream_id = None
    frame_samples = 256 if rate > 48000 else 128
    ticks = set()
    while offset < len(data):
        size, = struct.unpack_from("<H", data, offset)
        offset += 2
        packet = data[offset:offset + size]
        offset += size
        assert 13 < size <= mtu and len(packet) == size
        version, pt, seq, ts, ssrc, n = struct.unpack_from(">BBHIIB", packet)
        if stream_id is None:
            stream_id = ssrc
        assert ssrc == stream_id
        assert (version, pt, seq) == (0x80, 96, count % 65536)
        assert 1 <= n <= 15
        if frames:
            assert ts % len(frames) == 0
            ticks.add(ts // len(frames))
        else:
            assert ts == 0
        pos = 13
        for _ in range(n):
            assert packet[pos] == 0xAA
            header, = struct.unpack_from(">H", packet, pos + 1)
            assert header >> 13 == (44100, 48000, 88200, 96000).index(rate)
            length = ((header >> 2) & 511) + 4
            assert pos + length <= size
            frames.append(packet[pos:pos + length])
            pos += length
        assert pos == size
        count += 1
    # The CLI pads the final input block and flushes the encoder delay.
    assert math.ceil(samples / frame_samples) <= len(frames) <= math.ceil(samples / frame_samples) + 1
    assert ticks in ({frame_samples}, {128})
    return frames, ticks, count


def audit(exe, folder, project):
    wav = folder / "input.wav"
    mismatches = 0
    for rate in (48000, 44100, 88200, 96000):
        for bits in (16, 24):
            tone = None
            for quality in ("sq", "mq", "hq", "silence"):
                packets = folder / f"{rate}-{bits}-{quality}.bin"
                mode = "sq" if quality == "silence" else quality
                samples = rate + 7 if quality == "hq" else rate
                fixture(wav, rate, bits, samples, quality == "silence")
                start = time.perf_counter()
                subprocess.run([exe, wav, "--quality", mode, "--mtu", "679",
                                "--packets", packets], check=True, timeout=10, stdout=subprocess.DEVNULL)
                elapsed = time.perf_counter() - start
                data = packets.read_bytes()
                if quality == "sq":
                    tone = data
                elif quality == "silence":
                    assert tone is not None and data != tone
                frames, ticks, count = parse_stream(data, rate, samples)
                assert {len(f) for f in frames} == {{"mq": 110, "sq": 220, "hq": 330}[mode]}
                payload = sum(map(len, frames))
                mismatch = ticks != {256 if rate > 48000 else 128}
                mismatches += mismatch
                print(rate, bits, quality, f"{samples} samples/ch, {count} packets, {len(frames)} frames, "
                      f"{payload} bytes, {elapsed:.3f}s", "RTP CLOCK DIFFERENCE" if mismatch else "OK")
                assert elapsed < samples / rate, "Slower than real time including process startup"
    bad = subprocess.run([exe, wav, "--mtu", "678", "--packets", folder / "bad.bin"],
                         capture_output=True, timeout=10)
    if project:
        assert bad.returncode == 1 and b"mtu" in bad.stderr.lower()
        print(f"{mismatches}/32 streams differ from the AOSP RTP sample clock")
        return mismatches
    assert bad.returncode == 1 and b"ldacBT_init_handle_encode failed" in bad.stderr
    fixture(wav, 48000, 16, 48000 * 20, silence=True)
    link = subprocess.run([exe, wav, "--quality", "abr", "--link", "0:0,2:2000"],
                          capture_output=True, text=True, check=True, timeout=20)
    queue = re.search(r"max depth (\d+) packets, dropped (\d+)", link.stdout)
    assert queue and int(queue[1]) == 64 and int(queue[2]) > 0, link.stdout
    print(queue[0], f"| {mismatches}/32 streams differ from the AOSP RTP sample clock")
    return mismatches


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ldacenc", type=Path)
    parser.add_argument("--project", action="store_true", help="Test the Windows Audio Control encoder.")
    parser.add_argument("--strict-rtp", action="store_true", help="Fail on any sample-clock difference.")
    args = parser.parse_args()
    if not __debug__:
        parser.error("Run without -O so packet assertions are enabled.")
    with tempfile.TemporaryDirectory() as directory:
        differences = audit(args.ldacenc.resolve(strict=True), Path(directory), args.project)
    if differences and (args.strict_rtp or args.project):
        raise SystemExit("RTP timestamps differ from AOSP.")
