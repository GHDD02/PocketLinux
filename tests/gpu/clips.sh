#!/usr/bin/env bash
# Eight silent full-frame patterns. No external media or network access.
set -euo pipefail
out=${1:?output directory}
mkdir -p "$out"
generate() {
    local name=$1
    shift
    ffmpeg -loglevel error -nostdin -y -f lavfi -i "color=black:s=1280x720:r=30" \
      -vf "drawbox=color=white:t=fill:enable='gte(n,4)'" -frames:v 8 -pix_fmt yuv420p -threads 2 \
      "$@" -map_metadata -1 "$out/$name"
}
generate avc.mp4 -c:v libx264 -preset ultrafast -crf 12
generate hevc.mp4 -c:v libx265 -preset ultrafast -x265-params 'pools=1:log-level=error:bframes=0'
generate vp9.webm -c:v libvpx-vp9 -deadline realtime -cpu-used 8
generate av1.mp4 -c:v libaom-av1 -cpu-used 8 -usage realtime
# Long enough for a screenshot of the Android video surface and a Back gesture.
ffmpeg -loglevel error -nostdin -y -f lavfi -i "color=cyan:s=640x360:r=10" -t 18 \
  -threads 2 -c:v libx264 -preset ultrafast -pix_fmt yuv420p -map_metadata -1 "$out/play.mp4"
