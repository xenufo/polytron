sdl_path=/opt/homebrew/include/SDL2
lib=/opt/homebrew/lib

all: main.c
	 cc -o monotron main.c fft.c -I$(sdl_path) -L$(lib) -lsdl2

run: all
	./monotron
