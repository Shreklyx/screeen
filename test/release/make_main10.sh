#!/usr/bin/env bash
set -euo pipefail
# Synthetic 10-bit transport/metadata fixture; not a calibrated HDR picture.
pix=yuv420p10le; tags=":colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc"
if [[ "${2:-}" == "sdr" ]]; then pix=yuv420p; tags=":colorprim=bt709:transfer=bt709:colormatrix=bt709"; fi
ffmpeg -v error -f lavfi -i testsrc2=size=320x180:rate=30 -t 1 -pix_fmt "$pix" -c:v libx265 -threads 2 -x265-params "pools=1:frame-threads=1:repeat-headers=1:aud=1:keyint=30:bframes=0:log-level=error$tags" -f hevc "$1" -y
ffprobe -v error -show_entries stream=codec_name,profile,pix_fmt,color_space,color_transfer,color_primaries -of json "$1"
