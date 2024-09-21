sdl_path=/opt/homebrew/include/SDL2
lib=/opt/homebrew/lib

all:
	 cc -o monotron main.c -I$(sdl_path) -L$(lib) -lsdl2

run: monotron
	./monotron
