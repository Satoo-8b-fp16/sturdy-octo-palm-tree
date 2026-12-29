#!/bin/bash
# Builds and runs the portable renderer test. Needs a C++17 compiler only.
set -e
cd "$(dirname "$0")"
CXX="${CXX:-c++}"
CC="${CC:-cc}"
BT=../lib/BTrack
"$CC" -O2 -c -o /tmp/sosci_kiss_fft.o $BT/libs/kiss_fft130/kiss_fft.c
"$CXX" -std=c++17 -O2 -pthread -Wall -Wextra -Wno-unused-parameter -DUSE_KISS_FFT \
    -isystem $BT/src -isystem $BT/libs/kiss_fft130 -o /tmp/sosci_core_test \
    core_test.cpp ../src/SosciCore.cpp ../src/BeatClock.cpp \
    $BT/src/BTrack.cpp $BT/src/OnsetDetectionFunction.cpp /tmp/sosci_kiss_fft.o
/tmp/sosci_core_test
