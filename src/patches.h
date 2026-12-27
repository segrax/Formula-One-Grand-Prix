// Optional changes taken from the Amiga patches and editors. Each is off
// by default, so the port plays as the original unless a flag is given:
//
//   --season <file>   load an F1GP-Ed datafile over the f1gp program
//   --fix-bugs        fix bugs of the original game
#pragma once

#include <stdbool.h>

typedef struct Patches {
    const char *season;     // F1GP-Ed datafile, or NULL for the original data
    bool fix_bugs;
} Patches;

extern Patches patches;

// Reads the flags above from a command line. On failure, returns false and
// sets *error to a message.
bool patches_parse(const char *command_line, const char **error);
