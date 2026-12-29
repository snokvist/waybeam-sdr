#!/bin/sh
# build.sh FPVNOW [ELRS-POCKET]: the bench programs, against ../build (cmake), a checkout of fpvNOW for its ExpressLRS code and, for send, one of elrs-pocket
set -e
F=$(cd "$1" && pwd); K=$(cd "${2:-$1/../elrs-pocket}" && pwd); cd "$(dirname "$0")"; mkdir -p build
I="-I../src -I../build/fw -I../external/devourer/src -I../external/devourer/examples/common -I../external/devourer/include -I$F/third_party/wsdr-studio -I$F/src"
L="$(find ../build -name 'libwsdrcore.a') $(find ../build -name 'libiqdsp.a') $(find ../build -name 'libdevourer.a')"
[ build/elrs.o -nt "$F/third_party/wsdr-studio/elrs.cpp" ] || g++ -O3 -fcx-limited-range -std=c++20 $I -c "$F/third_party/wsdr-studio/elrs.cpp" -o build/elrs.o
[ build/elrs_follow.o -nt "$F/src/elrs_follow.cpp" ] || g++ -O3 -fcx-limited-range -std=c++20 $I -c "$F/src/elrs_follow.cpp" -o build/elrs_follow.o
for p in ${P:-rx tx probe demod turn hops follow send}; do g++ -O2 -Wall -std=c++20 $I $p.cpp $([ $p = hops -o $p = follow ] && echo ../src/hop_rx.cpp) $([ $p != send ] || echo -I$K/src/radio $K/src/radio/packet.cpp $K/src/radio/crsf.cpp) $([ $p = probe -o $p = turn -o $p = hops ] || echo build/elrs.o build/elrs_follow.o) $L -o build/$p -lfftw3f $(pkg-config --cflags --libs libusb-1.0) -lpthread; done
