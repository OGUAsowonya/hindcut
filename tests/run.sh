#!/bin/sh
# Builds and runs the automatic tests on Linux.
set -e
cd "$(dirname "$0")"; T=$(mktemp -d)
if grep -n "\.Attach(" ../recorder/*.h ../recorder/*.cpp | grep -v "Do NOT use"; then echo "Use adopt() instead of ComPtr::Attach, it leaks memory with mingw-w64"; exit 1; fi
g++ -std=c++20 -O1 -g -fsanitize=address,undefined -Wall -Wextra test_core.cpp -o $T/t
ffmpeg -v error -f lavfi -i testsrc=s=640x360:r=60:d=6 -c:v libx264 -profile:v high -bf 0 -g 60 -sc_threshold 0 -x264-params aud=1 -pix_fmt yuv420p -f h264 $T/v.h264
ffmpeg -v error -f lavfi -i sine=f=440:r=48000:d=6 -ac 2 -c:a aac -f adts $T/a.aac
$T/t $T/v.h264 $T/a.aac $T/out.mp4
ffprobe -v error -show_entries stream=codec_name,profile,width,height,nb_frames,duration,avg_frame_rate,color_space:format=duration -of compact $T/out.mp4
E=$(ffmpeg -v error -xerror -i $T/out.mp4 -f null - 2>&1); [ -z "$E" ] && echo "MP4 decodes cleanly" || { echo "$E"; exit 1; }
rm -rf $T
