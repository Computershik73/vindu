// Between the NT layer and what shows it: a test's file or Android's Surface.
#pragma once
#include "nt.h"

struct HostInput { u32 kind, id; i32 x, y; u32 time, flags; };  // VINDU_INPUT of guest/vindu.h
struct NetAddresses { u32 flags; u8 four[4], six[16]; u32 count; };  // VINDU_NET of guest/vindu.h
NetAddresses netAddresses();
void networkIs(u32 state);  // told by who shows the program
struct Host {
    u32 width = 720, height = 1280, dpi = 192;
    u32 network = 4;    // link.cpp, kind 12
    bool away = false;  // nobody sees the program: nothing is to move by itself
    void (*present)(const u8* bgra, u32 stride, u32 width, u32 height) = nullptr;
};
extern Host g_host;
void hostInput(const HostInput& i);
void composeAgain();        // dcomp.cpp: another picture, though the program has changed nothing
void linkTo(int fd);        // link.cpp: the program is shown by who has the other end
void linkEnded(u32 code);
bool linkResolve(const char* name, u32 family, std::vector<u8>* addresses);
enum { SEAL_NOBODY = -1, SEAL_CANNOT = 0, SEAL_DONE = 1 };
int linkSeal(bool seal, const std::vector<u8>& in, std::vector<u8>* out);  // sealed, or opened again, by whoever shows the program
void linkTell(u32 kind, u32 a, u32 b);
bool linkSound(int fd, u32 rate, u32 room);  // the memory of the sound (sound.cpp); false: there is nobody to play it
