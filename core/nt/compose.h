// What the compositor draws a frame of (dcomp.cpp makes the list, compose.cpp draws it).
#pragma once
#include <vector>

#include "nt.h"

struct Bits {  // a texture in memory
    const u8* data = nullptr;
    u32 width = 0, height = 0, format = 0, pitch = 0;  // format: DXGI_FORMAT
};
struct Mat {  // (u, v) goes to (u * a + v * c + x, u * b + v * d + y): Direct2D's order
    float a = 1, b = 0, c = 0, d = 1, x = 0, y = 0;
    Mat then(const Mat& n) const {
        return {a * n.a + b * n.c, a * n.b + b * n.d, c * n.a + d * n.c, c * n.b + d * n.d, x * n.a + y * n.c + n.x, x * n.b + y * n.d + n.y};
    }
    bool inverse(Mat* o) const {
        float k = a * d - b * c;
        if (k > -1e-9f && k < 1e-9f) return false;
        *o = {d / k, -b / k, -c / k, a / k, (c * y - d * x) / k, (b * x - a * y) / k};
        return true;
    }
};
struct Area { float left = 0, top = 0, right = 0, bottom = 0; };
struct Clip { Mat from; Area area; };      // the screen's points go by "from" to where the area is
struct Paint {                             // a picture and which of its points a point of the screen shows
    Bits bits;
    Mat from;
    Area area;                             // nothing is outside of it
    bool smooth = true;
    int spread = 0;                        // a gradient beyond its ends, left and right: 0 goes on as it ended, 1 begins again, 2 goes back
};
struct Item {
    std::vector<Clip> clips;               // the item's own rectangle is one of them
    float color[4] = {0, 0, 0, 0};         // red, green, blue, alpha; not multiplied. Without a picture, or with only a mask
    bool colored = false;
    Paint picture, mask;                   // bits.data null: none
    float opacity = 1;
};
struct Canvas { u32* pixels; u32 width, height; };  // BGRA
void drawAll(const Canvas& c, const std::vector<Item>& items);  // over black

// dxg.cpp
bool textureBits(u32 resource, Bits* b);   // under the lock
void texturesPinned(bool on);              // while a frame is drawn no texture's memory is given back
u64 graphicsMark();                        // all that was asked of the graphics' contexts so far
bool graphicsReached(u64 mark);            // whether it is done
