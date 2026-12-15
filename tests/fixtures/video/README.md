# Video fixtures

`video_fixtures.hpp` embeds these files; `video_fixture_parse` reads them.

## Layout of `<name>.bin`

All values are little endian:

1. u32 `'MVID'`
2. u32 codec: 0 H.264, 1 HEVC, 2 AV1
3. u32 width, u32 height: the visible extent
4. u32 packet count, u32 picture count (0: no reference pictures)
5. Per packet: u32 size, u32 flags (bit 0: keyframe), then the packet, padded to 4 bytes. The packets are Annex B
   access units (AV1: temporal units of OBUs), in decoding order.
6. The reference pictures: picture count × width × height × 3 / 2 bytes, I420, in output order.

## Origin

All files except `h264_baseline_96.bin` came from `tools/generate_video_fixtures.py` (removed in 5d2c32982).

`h264_baseline_96.bin` is the H.264 fixture of the live stream test (`tests/platform/decode/video_stream_software.cpp`)
for Android. 96×96 is the smallest picture that Qualcomm's H.264 decoders (`c2.qti.avc.decoder`, `media_codecs.xml`
of the Snapdragon 695) decode. MediaTek's (`c2.mtk.avc.decoder`) need 64×64. Each outputs no picture of a stream
below its minimum. FFmpeg (build N-128532) with libx264 made the fixture:

```
ffmpeg -f lavfi -i testsrc2=size=96x96:rate=30 -frames:v 8 -pix_fmt yuv420p -colorspace bt709 -c:v libx264
       -profile:v baseline -preset veryfast -crf 34 -x264-params keyint=8:bframes=0:scenecut=0:threads=1:ref=2
       -f h264 b96.h264
ffmpeg -i b96.h264 -f rawvideo -pix_fmt yuv420p b96.yuv
```

Each access unit of `b96.h264` (it starts at an SPS or SEI, or at a slice after a slice) is one packet, with the
keyframe flag on the first. The 8 pictures of `b96.yuv` are the reference pictures.
