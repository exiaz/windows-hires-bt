"""Check changing LDAC rates against the PCM timeline, optionally after decoding."""

import math
import subprocess
import sys
import tempfile
import wave
from array import array
from pathlib import Path

from p1_offline import parse_stream


def check_audio(decoder, work, raw, rate, source, frame_samples, count):
    encoded = work / "stream.ldac"
    decoded = work / "decoded.wav"
    encoded.write_bytes(raw)
    subprocess.run([decoder, encoded, decoded], check=True, timeout=30, stdout=subprocess.DEVNULL)
    with wave.open(str(decoded)) as wav:
        assert (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()) == (rate, 2, 4)
        assert wav.getnframes() == count * frame_samples
        pcm = array("i", wav.readframes(wav.getnframes()))
    # libldac has one frame of delay. Do not realign after a bitrate change.
    assert len(pcm) >= len(source) + frame_samples * 2
    minimum = 1.0
    for channel in range(2):
        expected = source[channel::2]
        actual = pcm[2 * frame_samples + channel::2]
        for start in range(0, len(expected) - 255, 256):
            x = expected[start:start + 256]
            y = actual[start:start + 256]
            scale = math.sqrt(sum(a*a for a in x) * sum(b*b for b in y))
            score = sum(a*b for a, b in zip(x, y)) / scale if scale else 0
            assert score > 0.99, (rate, channel, start, score)
            minimum = min(minimum, score)
    return minimum


def run(exe, decoder, work, rate, mode):
    # Nonrepeating chirps expose replay and gaps that a periodic tone could hide.
    duration = 4 if mode == "switch" else 40
    samples = rate * duration + 7
    source = array("h")
    for i in range(samples):
        t = i / rate
        source.append(round(2000 * math.sin(math.tau * (337*t + 31*t*t))))
        source.append(round(2000 * math.sin(math.tau * (3750*t - 28*t*t))))
    wav = work / "chirp.wav"
    out = work / f"{mode}-{rate}.bin"
    with wave.open(str(wav), "wb") as writer:
        writer.setparams((2, 2, rate, 0, "NONE", ""))
        writer.writeframes(source)
    subprocess.run([exe, wav, "--quality", mode, "--mtu", "679", "--packets", out],
                   check=True, timeout=30)
    frames, ticks, _ = parse_stream(out.read_bytes(), rate, samples)
    step = 256 if rate > 48000 else 128
    assert ticks == {step}, (rate, ticks)
    sizes = [len(frame) for frame in frames]
    if mode == "switch":
        for second, length in enumerate((330, 220, 110, 330)):
            mid = (second * rate + rate // 2) // step
            assert sizes[mid] == length, (second, sizes[mid])
    else:
        assert sizes[0] == 330 and min(sizes) < 330 and sizes[-1] == 330, (rate, min(sizes), sizes[-1])
    score = check_audio(decoder, work, b"".join(frames), rate, source, step, len(frames)) if decoder else None
    print(rate, mode, len(frames), "frames, min waveform similarity", score if decoder else "NOT RUN")


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run without -O so packet assertions are enabled.")
    with tempfile.TemporaryDirectory() as directory:
        for rate in (44100, 48000, 88200, 96000):
            for mode in ("switch", "abr"):
                run(sys.argv[1], sys.argv[2], Path(directory), rate, mode)
