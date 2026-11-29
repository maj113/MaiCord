#!/usr/bin/env python3
"""Writes the AAC fixtures of tests/fixtures/aac: tests/platform/decode/aac.cpp decodes each one with the in-house
decoder (src/media/audio/aac.cpp) and compares with the reference decoder's output stored beside the bitstream.

AAC-LC cases: a short synthetic signal (several bitrates, mono and stereo, transients that force short blocks, and the
coder options that switch on M/S, intensity stereo, noise substitution and TNS) encoded with libavcodec's native `aac`
encoder. HE-AAC cases (SBR, and SBR with PS): the same kind of signal encoded with the FDK encoder's example program
(`aac-enc` of https://github.com/mstorsjo/fdk-aac, built with -DBUILD_PROGRAMS=ON), whose ADTS frames carry SBR and PS
in their fill elements whatever the signalling; each case gives the frames an explicit (object type 5 or 29) or an
implicit (plain AAC-LC) AudioSpecificConfig. The oracle is libavcodec's native `aac` decoder over the frames with that
configuration, rounded to 16 bits; for an implicit configuration below 25 kHz without SBR data it is the same decoder
told the stream is HE-AAC (object type 5), which then upsamples the core through the QMF banks as the in-house decoder
does. The stereo 44.1 kHz LC case also gets an MP4 file (libavformat's muxer) and an ADTS stream, for the demuxer and
framing paths the platform decoder is fed through.

Needs Python 3 with PyAV (`pip install av numpy`) and, for the HE-AAC cases, the path of aac-enc:

    python tools/generate_aac_fixtures.py --fdk-aac-enc PATH [CASE ...]

With case names, only those are written. File layout of aac_<name>.bin, all little endian: u32 'MAAC', u32 output
sample rate, u32 output channels, u32 ASC bytes, u32 frame count, the ASC padded to 4 bytes, then per frame u32 size
and the raw AAC frame padded to 4 bytes, then frame count * frames per packet (1024, or 2048 with SBR) * channels int16
interleaved reference samples.
"""

import argparse
import math
import os
import random
import struct
import subprocess
import sys
import tempfile
import wave

import av
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUTPUT = os.path.join(ROOT, "tests", "fixtures", "aac")

# name, encoder, input rate, channels, bit rate, signal, frames, options or signalling
#   lc: libavcodec's encoder, options are its private options.
#   he / ps: aac-enc with object type 5 / 29; the signalling is "explicit" (object type 5 or 29 in the ASC) or
#   "implicit" (the AAC-LC ASC of the core).
CASES = [
    ("stereo44_128k", "lc", 44100, 2, 128000, "tonal", 5, {}),
    ("mono44_64k", "lc", 44100, 1, 64000, "tonal", 5, {}),
    ("stereo48_64k", "lc", 48000, 2, 64000, "loud", 5, {}),
    ("mono48_24k_noise", "lc", 48000, 1, 24000, "noisy", 5, {"aac_pns": 1}),
    ("stereo44_128k_transient", "lc", 44100, 2, 128000, "transient", 8, {"aac_tns": 1}),
    ("stereo44_40k_joint", "lc", 44100, 2, 40000, "correlated", 5, {"aac_is": 1, "aac_pns": 1, "aac_ms": 1, "aac_tns": 1}),
    ("stereo44_256k_loud", "lc", 44100, 2, 256000, "loud", 5, {}),
    ("mono22_32k", "lc", 22050, 1, 32000, "tonal", 5, {}),
    ("he_stereo44_48k", "he", 44100, 2, 48000, "tonal", 6, "explicit"),
    ("he_stereo48_32k_implicit", "he", 48000, 2, 32000, "transient", 6, "implicit"),
    ("ps_stereo44_24k", "ps", 44100, 2, 24000, "correlated", 6, "explicit"),
    ("ps_stereo32_16k_implicit", "ps", 32000, 2, 16000, "tonal", 6, "implicit"),
]
CONTAINER_CASE = "stereo44_128k"
RATES = [96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350]


class Noise:
    def __init__(self):
        self.state = 12345

    def next(self):
        self.state = (self.state * 1664525 + 1013904223) & 0xFFFFFFFF
        value = self.state - (1 << 32) if self.state >= 1 << 31 else self.state
        return value / 2147483648.0


def signal(kind, channels, frames, rate, frame_samples):
    """The synthetic signal, (channels, samples) float32: a few tones shaped by the kind."""
    noise = Noise()
    total = frames * frame_samples
    out = np.zeros((channels, total), dtype=np.float32)
    for n in range(total):
        t = n / rate
        left = 0.22 * math.sin(2 * math.pi * 440.0 * t) + 0.12 * math.sin(2 * math.pi * 1830.0 * t) + 0.05 * math.sin(
            2 * math.pi * 7210.0 * t)
        right = 0.2 * math.sin(2 * math.pi * 554.0 * t) + 0.1 * math.sin(2 * math.pi * 2210.0 * t) + 0.04 * math.sin(
            2 * math.pi * 9100.0 * t)
        for c in range(channels):
            tone = right if c else left
            if kind == "tonal":
                v = tone + 0.01 * noise.next()
            elif kind == "loud":
                v = tone * 2.2 + 0.2 * math.sin(2 * math.pi * 120.0 * t) * (0.5 if c else 1.0) + 0.05 * noise.next()
                v = max(-0.6, min(0.6, v))
            elif kind == "noisy":
                v = 0.12 * noise.next() + 0.08 * tone
            elif kind == "correlated":
                if c == 0:
                    common = 0.2 * noise.next() + 0.2 * math.sin(2 * math.pi * 660.0 * t) + 0.08 * math.sin(
                        2 * math.pi * 5300.0 * t)
                v = common * 0.7 + 0.01 * noise.next() if c else common
            else:  # transient: a quiet tone with clicks and noise bursts after the encoder's first two frames
                frame, within = divmod(n, 1024)
                v = 0.02 * math.sin(2 * math.pi * 440.0 * t)
                if frame in (2, 3) and 300 < within < 700:
                    v += (0.5 if c else 0.6) * noise.next() * math.exp(-(within - 300) / 60.0)
                if frame == 3 and within % 256 < 6:
                    v += 0.7 * (1 if within % 256 < 3 else -1)
            out[c, n] = v
    return out


def encode_lc(rate, channels, bitrate, samples, options):
    """libavcodec's AAC-LC encoder: (ASC, raw frames)."""
    encoder = av.CodecContext.create("aac", "w")
    encoder.sample_rate = rate
    encoder.layout = "stereo" if channels == 2 else "mono"
    encoder.format = "fltp"
    encoder.bit_rate = bitrate
    encoder.flags |= av.codec.context.Flags.global_header
    encoder.options = dict({"aac_coder": "twoloop"}, **{k: str(v) for k, v in options.items()})
    encoder.open()
    packets = []
    for at in range(0, samples.shape[1], 1024):
        frame = av.AudioFrame.from_ndarray(np.ascontiguousarray(samples[:, at:at + 1024]), format="fltp",
                                           layout=encoder.layout)
        frame.sample_rate = rate
        frame.pts = at
        packets += [bytes(p) for p in encoder.encode(frame)]
    packets += [bytes(p) for p in encoder.encode(None)]
    return bytes(encoder.extradata), packets


def encode_fdk(tool, aot, rate, channels, bitrate, samples):
    """The FDK encoder over a WAV: (core frequency index, core channels, raw frames of its ADTS stream)."""
    with tempfile.TemporaryDirectory() as directory:
        source, target = os.path.join(directory, "in.wav"), os.path.join(directory, "out.aac")
        with wave.open(source, "wb") as w:
            w.setnchannels(channels)
            w.setsampwidth(2)
            w.setframerate(rate)
            w.writeframes((np.clip(samples.T, -1, 32767 / 32768) * 32768).astype("<i2").tobytes())
        subprocess.run([tool, "-r", str(bitrate), "-t", str(aot), source, target], check=True)
        data = open(target, "rb").read()
    frames, at, index, core_channels = [], 0, 0, 0
    while at + 7 <= len(data):
        header = data[at:at + 9]
        length = ((header[3] & 3) << 11) | (header[4] << 3) | (header[5] >> 5)
        index = (header[2] >> 2) & 15
        core_channels = ((header[2] & 1) << 2) | (header[3] >> 6)
        size = 7 if header[1] & 1 else 9
        frames.append(data[at + size:at + length])
        at += length
    return index, core_channels, frames


def bits_to_bytes(fields):
    bits = "".join(format(value, "0%db" % width) for value, width in fields)
    bits += "0" * (-len(bits) % 8)
    return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))


def decode(asc, frames, channels):
    """libavcodec's output per frame, int16 interleaved."""
    decoder = av.CodecContext.create("aac", "r")
    decoder.extradata = asc
    out = []
    for frame in frames:
        for decoded in decoder.decode(av.Packet(frame)):
            planes = decoded.to_ndarray()
            if planes.shape[0] != channels:
                raise SystemExit("the oracle gave %d channels" % planes.shape[0])
            out.append(planes.T)
    pcm = np.concatenate(out) * 32768.0
    if np.any(np.abs(np.rint(pcm)) > 32767):
        raise SystemExit("clipped: lower the level")
    return np.rint(pcm).astype("<i2"), [len(o) for o in out]


def write_bin(name, rate, channels, asc, frames, pcm):
    def padded(data):
        return data + b"\0" * (-len(data) % 4)

    blob = struct.pack("<5I", 0x4341414D, rate, channels, len(asc), len(frames)) + padded(asc)
    for frame in frames:
        blob += struct.pack("<I", len(frame)) + padded(frame)
    blob += pcm.tobytes()
    with open(os.path.join(OUTPUT, "aac_%s.bin" % name), "wb") as f:
        f.write(blob)


def write_containers(name, rate, channels, asc, frames):
    index = RATES.index(rate)
    with open(os.path.join(OUTPUT, "aac_%s.adts" % name), "wb") as f:
        for frame in frames:
            length = len(frame) + 7
            f.write(bytes([0xFF, 0xF1, (1 << 6) | (index << 2) | (channels >> 2),
                           ((channels & 3) << 6) | (length >> 11), (length >> 3) & 0xFF, ((length & 7) << 5) | 0x1F,
                           0xFC]) + frame)
    with av.open(os.path.join(OUTPUT, "aac_%s.mp4" % name), "w", options={"movflags": "+faststart"}) as out:
        stream = out.add_stream("aac", rate=rate)
        stream.codec_context.extradata = asc
        stream.codec_context.layout = "stereo" if channels == 2 else "mono"
        for i, frame in enumerate(frames):
            packet = av.Packet(frame)
            packet.stream = stream
            packet.pts = packet.dts = i * 1024
            packet.time_base = stream.time_base = __import__("fractions").Fraction(1, rate)
            out.mux(packet)


def main():
    global OUTPUT
    parser = argparse.ArgumentParser()
    parser.add_argument("--fdk-aac-enc", help="the FDK example encoder, for the HE-AAC cases")
    parser.add_argument("--output", default=OUTPUT, help="the directory to write (default tests/fixtures/aac)")
    parser.add_argument("cases", nargs="*")
    args = parser.parse_args()
    OUTPUT = args.output
    os.makedirs(OUTPUT, exist_ok=True)
    for name, encoder, rate, channels, bitrate, kind, frames, extra in CASES:
        if args.cases and name not in args.cases:
            continue
        if encoder == "lc":
            asc, packets = encode_lc(rate, channels, bitrate, signal(kind, channels, frames + 3, rate, 1024), extra)
            packets = packets[:frames]
            oracle_asc, out_rate, out_channels = asc, rate, channels
            if rate <= 24000:
                # A plain AAC-LC configuration (without the encoder's "SBR absent" extension) is implicit HE-AAC: the
                # oracle upsamples the core through the QMF banks.
                index = RATES.index(rate)
                asc = asc[:2]
                oracle_asc = bits_to_bytes([(5, 5), (index, 4), (channels, 4), (index - 3, 4), (2, 5), (0, 3)])
                out_rate, out_channels = 2 * rate, 2
        else:
            if not args.fdk_aac_enc:
                raise SystemExit("%s needs --fdk-aac-enc" % name)
            index, core, packets = encode_fdk(args.fdk_aac_enc, 5 if encoder == "he" else 29, rate, channels, bitrate,
                                              signal(kind, channels, frames + 4, rate, 2048))
            packets = packets[:frames]
            if extra == "implicit":
                asc = bits_to_bytes([(2, 5), (index, 4), (core, 4), (0, 3)])
            else:
                asc = bits_to_bytes([(5 if encoder == "he" else 29, 5), (index, 4), (core, 4), (index - 3, 4), (2, 5),
                                     (0, 3)])
            oracle_asc, out_rate, out_channels = asc, rate, 2
        pcm, lengths = decode(oracle_asc, packets, out_channels)
        write_bin(name, out_rate, out_channels, asc, packets, pcm)
        print("%s: %d frames of %s samples, ASC %s" % (name, len(packets), sorted(set(lengths)), asc.hex()))
        if name == CONTAINER_CASE:
            write_containers(name, rate, channels, asc, packets)
    return 0


if __name__ == "__main__":
    sys.exit(main())
