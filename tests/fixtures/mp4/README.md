# MP4 fixtures

`mp4_fixtures.hpp` embeds these files. Each `<name>.mp4` is a movie. `<name>.ref` holds the pictures and the PCM that
FFmpeg's own decoders give for the movie. The tests compare the in-house demuxer and decoders with the `.ref` file.

The movies are 96×96 or larger (`h264_high_crop_pyramid` is 98×98 and is cropped from 112×112). Qualcomm's H.264 and
HEVC decoders (`c2.qti.avc.decoder`, `c2.qti.hevc.decoder`, Snapdragon 695) decode no picture smaller than 96×96;
MediaTek's (`c2.mtk.avc.decoder`) none smaller than 64×64. The generators' movies were 48×32 to 64×48. FFmpeg (build
N-128532) with libx264, libx265 and its AAC encoder made the movies:

```
ffmpeg -f lavfi -i testsrc2=size=96x96:rate=25
       -f lavfi -i "aevalsrc=0.4*sin(2*PI*440*t)+0.2*sin(2*PI*660*t)|0.4*sin(2*PI*550*t)+0.2*sin(2*PI*880*t):s=22050"
       -frames:v 25 -pix_fmt yuv420p -c:v libx264 -profile:v main
       -x264-params keyint=10:min-keyint=10:bframes=2:b-pyramid=none:weightp=0:ref=3:scenecut=0:threads=1:rc-lookahead=6:colorprim=bt709:transfer=bt709:colormatrix=bt709
       -t 1 -c:a aac -b:a 96k -movflags +faststart h264_aac_bframes.mp4
ffmpeg -f lavfi -i testsrc2=size=96x96:rate=20 -frames:v 20 -pix_fmt yuv420p -c:v libx264 -profile:v baseline
       -x264-params keyint=10:min-keyint=10:bframes=0:ref=2:scenecut=0:threads=1:colorprim=bt709:transfer=bt709:colormatrix=bt709
       h264_baseline_gops.mp4
ffmpeg -f lavfi -i testsrc2=size=98x98:rate=30 -frames:v 18 -pix_fmt yuv420p -c:v libx264 -profile:v high
       -x264-params keyint=9:min-keyint=9:bframes=3:b-pyramid=normal:weightb=1:ref=4:scenecut=0:threads=1:rc-lookahead=8:8x8dct=1:colorprim=bt709:transfer=bt709:colormatrix=bt709
       h264_high_crop_pyramid.mp4
ffmpeg -f lavfi -i testsrc2=size=96x96:rate=25 -f lavfi -i "aevalsrc=0.4*sin(2*PI*440*t)+0.2*sin(2*PI*660*t):s=22050"
       -frames:v 25 -pix_fmt yuv420p -c:v libx264 -profile:v main
       -x264-params keyint=10:min-keyint=10:bframes=2:b-pyramid=none:ref=3:scenecut=0:threads=1:rc-lookahead=6:colorprim=bt709:transfer=bt709:colormatrix=bt709
       -t 1 -c:a aac -b:a 96k -movflags frag_keyframe+empty_moov+default_base_moof+global_sidx h264_fragmented.mp4
ffmpeg -f lavfi -i testsrc2=size=96x96:rate=25
       -f lavfi -i "aevalsrc=0.4*sin(2*PI*440*t)+0.2*sin(2*PI*660*t)|0.4*sin(2*PI*550*t)+0.2*sin(2*PI*880*t):s=22050"
       -frames:v 25 -pix_fmt yuv420p -c:v libx265 -profile:v main
       -x265-params keyint=10:min-keyint=10:bframes=2:log-level=none:frame-threads=1:pools=none
       -t 1 -c:a aac -b:a 96k -movflags +faststart -tag:v hvc1 hevc_main_aac.mp4
```

`hevc_main_4k.mp4` is two grey 3840×2160 pictures, the size phones record. FFmpeg 9.0.2 (gyan.dev essentials build)
made it:

```
ffmpeg -f lavfi -i color=c=gray:size=3840x2160:rate=25 -frames:v 2 -pix_fmt yuv420p -c:v libx265 -profile:v main
       -x265-params keyint=2:min-keyint=2:bframes=0:log-level=none:frame-threads=1:pools=none
       -tag:v hvc1 -movflags +faststart hevc_main_4k.mp4
```

`hevc_main_aac.mp4` and `hevc_main_4k.mp4` have no `.ref` file.

## Layout of `<name>.ref`

All values are little endian:

1. u32 `'M2P4'`
2. u32 width, u32 height: the visible extent
3. u32 picture count
4. u32 audio sample rate (0: no audio), u32 audio channels, u32 audio samples per channel
5. Per picture, in output order:
   - i64 presentation time in microseconds, on the movie's timeline. The edit list is applied, so 0 is the start of
     the movie. A fragmented movie has no edit list, so its first time is the B picture delay.
   - u64 duration in microseconds: 1,000,000 / frame rate, rounded.
   - The picture: I420, width × height × 3 / 2 bytes.
6. The PCM: int16, interleaved. The edit list has already removed the encoder's priming samples.

FFmpeg gives each part of a `.ref` file:

```
ffmpeg -i <name>.mp4 -map 0:v -fps_mode passthrough -f rawvideo -pix_fmt yuv420p <name>.yuv
ffmpeg -i <name>.mp4 -map 0:v -vf showinfo -f null -
ffmpeg -i <name>.mp4 -map 0:a -f s16le -acodec pcm_s16le <name>.pcm
```

The first command gives the pictures. In the `showinfo` lines of the second command, `pts` × 1,000,000 / the stream's
time base denominator, rounded, is each presentation time. The third command gives the PCM. These commands give the
generator's `.ref` files of the old movies byte for byte.
