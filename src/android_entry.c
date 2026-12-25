/* A program's entry on Android. SDL's activity loads the program's shared library, looks SDL_main up in it
 * by name and calls it on its own thread. The game writes a plain main(), which SDL_MAIN_HANDLED keeps as
 * main, so SDL_main forwards to it with the arguments the activity passes. The platform compiles this file
 * on Android only, and retropp_add_program links it into every program there. */
int main(int argc, char** argv);

__attribute__((visibility("default"))) int SDL_main(int argc, char** argv) { return main(argc, argv); }
