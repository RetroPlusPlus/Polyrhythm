/* A program's entry on Android. SDL's activity loads the program's shared library, looks SDL_main up in it
 * by name and calls it on its own thread. The game writes a plain main(), which SDL_MAIN_HANDLED keeps as
 * main, so SDL_main forwards to it with the arguments the activity passes. Around that call it does four
 * things:
 *   - the program's stdout and stderr are written to the system log, a line at a time, under the tags
 *     "stdout" and "stderr" (adb logcat -s stdout:* stderr:*), since an Android process has no terminal;
 *   - TMPDIR names the app's cache directory, so std::filesystem::temp_directory_path(), tmpfile and
 *     mkstemp reach a directory that exists and belongs to the program;
 *   - once main returns, both streams are flushed and their last lines written, then "main returned <N>" is
 *     logged under the tag "retropp";
 *   - N is returned to SDL.
 * The platform compiles this file on Android only, and retropp_add_program links it into every program
 * there. */
#include <SDL3/SDL_system.h>

#include <android/log.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv);

/* One stream carried to the log: the read end of the pipe that stands in for the stream's descriptor, the
 * tag its lines are written under, the reader thread, and the descriptor the stream had before. */
typedef struct LogStream {
    int fd;
    int readEnd;
    int saved;
    const char* tag;
    pthread_t reader;
    int running;
} LogStream;

/* Writes each complete line the pipe carries as one log entry; a last line with no newline is written when
 * the pipe closes. A line longer than the buffer is written in pieces of the buffer's size, which stays
 * under the largest entry the log keeps whole. */
static void* readLines(void* arg) {
    LogStream* stream = (LogStream*)arg;
    char line[4000];
    size_t held = 0;
    for (;;) {
        const ssize_t got = read(stream->readEnd, line + held, sizeof line - 1 - held);
        if (got <= 0) {
            break;
        }
        held += (size_t)got;
        size_t start = 0;
        for (size_t i = 0; i < held; ++i) {
            if (line[i] == '\n') {
                line[i] = '\0';
                __android_log_write(ANDROID_LOG_INFO, stream->tag, line + start);
                start = i + 1;
            }
        }
        memmove(line, line + start, held - start);
        held -= start;
        if (held == sizeof line - 1) {
            line[held] = '\0';
            __android_log_write(ANDROID_LOG_INFO, stream->tag, line);
            held = 0;
        }
    }
    if (held > 0) {
        line[held] = '\0';
        __android_log_write(ANDROID_LOG_INFO, stream->tag, line);
    }
    close(stream->readEnd);
    return NULL;
}

/* Puts a pipe in place of the stream's descriptor and starts its reader. A stream whose pipe or thread
 * cannot be made keeps its descriptor. */
static void carryToLog(LogStream* stream) {
    int ends[2];
    stream->running = 0;
    stream->saved = dup(stream->fd);
    if (stream->saved < 0 || pipe(ends) != 0) {
        return;
    }
    if (dup2(ends[1], stream->fd) < 0) {
        close(ends[0]);
        close(ends[1]);
        return;
    }
    close(ends[1]);
    stream->readEnd = ends[0];
    if (pthread_create(&stream->reader, NULL, readLines, stream) != 0) {
        dup2(stream->saved, stream->fd);
        close(ends[0]);
        return;
    }
    stream->running = 1;
}

/* Gives the stream its descriptor back, which closes the pipe's only write end, and waits for the reader
 * to write the last of it. */
static void finishLog(LogStream* stream) {
    if (stream->saved >= 0) {
        dup2(stream->saved, stream->fd);
        close(stream->saved);
    }
    if (stream->running) {
        pthread_join(stream->reader, NULL);
    }
}

__attribute__((visibility("default"))) int SDL_main(int argc, char** argv) {
    LogStream out = {.fd = STDOUT_FILENO, .readEnd = -1, .saved = -1, .tag = "stdout"};
    LogStream err = {.fd = STDERR_FILENO, .readEnd = -1, .saved = -1, .tag = "stderr"};
    fflush(stdout);
    fflush(stderr);
    carryToLog(&out);
    carryToLog(&err);
    setvbuf(stdout, NULL, _IOLBF, 0);

    const char* cache = SDL_GetAndroidCachePath();
    if (cache != NULL) {
        setenv("TMPDIR", cache, 1);
    }

    const int status = main(argc, argv);

    fflush(stdout);
    fflush(stderr);
    finishLog(&out);
    finishLog(&err);
    __android_log_print(ANDROID_LOG_INFO, "retropp", "main returned %d", status);
    return status;
}
