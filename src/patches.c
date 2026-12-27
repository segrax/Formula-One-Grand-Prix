// Command line flags for the optional patches.
#include "patches.h"
#include <stdlib.h>
#include <string.h>

Patches patches;

enum { MOST_FLAGS = 16, LONGEST = 520 };

static char words[MOST_FLAGS][LONGEST], season[LONGEST];

// Splits the command line at spaces. Double quotes keep spaces in a word.
static int split(const char *line) {
    int count = 0;
    while (*line && count < MOST_FLAGS) {
        while (*line == ' ' || *line == '\t')
            line++;
        if (!*line)
            break;
        size_t n = 0;
        bool quoted = false;
        while (*line && (quoted || (*line != ' ' && *line != '\t'))) {
            if (*line == '"')
                quoted = !quoted;
            else if (n + 1 < LONGEST)
                words[count][n++] = *line;
            line++;
        }
        words[count++][n] = 0;
    }
    return count;
}

bool patches_parse(const char *command_line, const char **error) {
    patches = (Patches){0};
    int count = split(command_line ? command_line : "");
    for (int i = 0; i < count; i++) {
        const char *flag = words[i];
        if (!strcmp(flag, "--season")) {
            if (++i == count) {
                *error = "--season needs an F1GP-Ed datafile.";
                return false;
            }
            // The game changes to its own directory after reading the flags.
            if (!_fullpath(season, words[i], sizeof season)) {
                *error = "The --season path is too long.";
                return false;
            }
            patches.season = season;
        } else if (!strcmp(flag, "--fix-bugs")) {
            patches.fix_bugs = true;
        } else {
            *error = "Unknown option. Use --season <file> or --fix-bugs.";
            return false;
        }
    }
    return true;
}
