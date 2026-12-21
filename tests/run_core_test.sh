#!/bin/bash
# Builds and runs the portable renderer test. Needs a C++17 compiler only.
set -e
cd "$(dirname "$0")"
CXX="${CXX:-c++}"
"$CXX" -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter -o /tmp/sosci_core_test core_test.cpp ../src/SosciCore.cpp
/tmp/sosci_core_test
