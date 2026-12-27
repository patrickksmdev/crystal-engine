#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cpu.h"

#if defined(_WIN32)
#define ECHO_GAMELIB_NAME "prism_game.dll"
#define ECHO_GAMELIB_EXPORT __declspec(dllexport)
#else
#define ECHO_GAMELIB_NAME "libprism_game.so"
#define ECHO_GAMELIB_EXPORT __attribute__((visibility("default")))
#endif

#define ECHO_GAMELIB_ABI 1
#define ECHO_GAMELIB_ENTRY "echo_game_tables"

typedef struct {
    uint32_t abi;
    const uint64_t *subsdk0_addrs;
    const GuestFn *subsdk0_fns;
    const uint64_t *subsdk0_count;
    const uint64_t *main_addrs;
    const GuestFn *main_fns;
    const uint64_t *main_count;
} EchoGameLibTables;

typedef const EchoGameLibTables *(*EchoGameLibEntry)(void);

#ifdef __cplusplus
extern "C" {
#endif

/* Find the path to a usable libprism_game.so without loading it.
 * Checks: $PRISM_GAME_LIB, $ECHO_GAME_LIB, <exe_dir>/libprism_game.so,
 *         $PRISM_DATA/libprism_game.so, $NIER_DATA/libprism_game.so, <game_dir>/libprism_game.so.
 * Returns true and writes the path into out (if non-NULL). */
bool gamelib_find(const char *game_dir, char *out, size_t out_size);

/* True if libprism_game.so exists in one of the search locations. */
bool gamelib_present(const char *game_dir);

/* Load libprism_game.so via dlopen (once). On failure, writes a reason into why. */
bool gamelib_load(const char *game_dir, char *why, size_t why_size);

/* Returns the loaded tables (NULL before gamelib_load succeeds). */
const EchoGameLibTables *gamelib_tables(void);

/* Returns the dlopen handle for libprism_game.so (NULL before gamelib_load succeeds). */
void *gamelib_handle(void);

#ifdef __cplusplus
}
#endif
