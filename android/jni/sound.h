#pragma once
#include <stdint.h>
typedef struct Sound Sound;
Sound *soundOpen(int fd, uint32_t room, int quiet);  /* the ring's memory; quiet: nobody is to hear it now */
void soundWanted(Sound *s, int on);                  /* the program has something to play, or no more */
void soundQuiet(Sound *s, int on);
void soundClose(Sound *s);
