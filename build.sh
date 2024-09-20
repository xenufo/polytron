#!/bin/sh

set -xe

CFLAGS="-Wall -Wextra -Wshadow -std=c11 -pedantic -ggdb `pkg-config --cflags sdl2`"
LIBS="`pkg-config --libs sdl2` -lm"

gcc $CFLAGS -o synth main.c $LIBS
