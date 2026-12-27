// Game data files, read from the data directory or straight from the
// original AmigaDOS floppy images.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Reads a whole game file into a new buffer, which the caller frees.
// If the host file is missing, the file is looked up by name in the root
// directory of any .adf image in the same directory, in ../Orig, or in ..
uint8_t *read_data_file(const char *path, size_t *size);
// With --season, reading f1gp also writes the F1GP-Ed datafile into it, as
// F1GP-Ed's "Save to F1GP binary" does, and gives NULL if the datafile is bad.

// Checks the --season datafile: NULL if there is none or it is good, else a
// message saying what is wrong with it.
const char *season_check(void);

// Copies up to capacity bytes of a game file into buffer. *copied gets the
// number of bytes copied and *total the size of the file.
bool read_data_file_into(const char *path, void *buffer, size_t capacity,
                         size_t *copied, size_t *total);
