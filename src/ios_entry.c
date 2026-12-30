/* A program's entry on iOS. retropp_add_program names retropp_ios_entry the link's entry point, so the loader
 * starts the program here, and the game's own main() stays main (SDL_MAIN_HANDLED). SDL_RunApp hands the process
 * to UIKit; SDL's application delegate makes the app's bundle the working directory and, once the app has
 * launched, calls callMain on the main thread. callMain runs main, flushes stdout and stderr, logs
 * "main returned <N>" and ends the process with N: UIKit keeps an app's process alive after the function it was
 * handed returns. What the program prints reaches the console that devicectl and simctl attach to it. The
 * platform compiles this file on iOS only, and retropp_add_program links it into every program there. */
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_main.h>

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char** argv);

static int callMain(int argc, char** argv) {
    const int status = main(argc, argv);
    fflush(stdout);
    fflush(stderr);
    SDL_Log("main returned %d", status);
    exit(status);
}

int retropp_ios_entry(int argc, char** argv) { return SDL_RunApp(argc, argv, callMain, NULL); }
