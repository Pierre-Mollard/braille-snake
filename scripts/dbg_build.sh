#!/usr/bin/env bash

cmake -S . -B build-debug -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_FLAGS="-Wall -Wextra -Wstrict-prototypes -Werror -fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build build-debug
