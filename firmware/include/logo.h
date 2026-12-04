/* Enaga's logo, a shima enaga (tools/logo.py writes this file: edit the art there). One hex digit a
 * pixel, a grey 0-F, '.' for none; drawn with gfx_art. */
#pragma once

#define LOGO_TINY_W 11
#define LOGO_TINY_H 9
static const char logo_tiny[9][12] = {
    ".....FFFF..",
    "...FFFFFFFF",
    "...FFF0FF0F",
    "..6FFFFF0FF",
    "..44BFFFFFE",
    "..44BFFFFED",
    ".A4BEEEDD..",
    "A4A..777777",
    "4A........."
};

#define LOGO_SMALL_W 15
#define LOGO_SMALL_H 14
static const char logo_small[14][16] = {
    ".......FFFFF...",
    ".....FFFFFFFFF.",
    "....FFFFFFFFFFF",
    "....FFFFF0FFF0F",
    "...FFFFFF0FFF0F",
    "...66FFFFFF0FFF",
    "...444BFFFFFFFE",
    "...444BFFFFFFED",
    "....44BFFFFFED.",
    "...A4BEEEEDDD..",
    "..A4A...8..8...",
    ".A4A..777777777",
    "A4A............",
    "4A............."
};

#define LOGO_LARGE_W 31
#define LOGO_LARGE_H 26
static const char logo_large[26][32] = {
    "..............FFFFFFF..........",
    "............FFFFFFFFFFF........",
    "..........FFFFFFFFFFFFFFF......",
    ".........FFFFFFFFFFFFFFFFF.....",
    ".........FFFFFFFFFFFFFFFFF.....",
    "........FFFFFFFFFFFFFFFFFFF....",
    "........FFFFFFFFFFF00FFFF0F....",
    ".......66FFFFFFFFFF00FFFF0FF...",
    ".......6666FFFFFFFFFFFFFFFFF...",
    ".......4444BFFFFFFFFFFF00FFF...",
    ".......4444BFFFFFFFFFFF0FFFF...",
    ".......4444BFFFFFFFFFFFFFFFE...",
    "........444BFFFFFFFFFFFFFEE....",
    "........444BFFFFFFFFFFFEEEE....",
    ".........44BFFFFFFFFFFEEEE.....",
    ".........4BFFFFFFFFFEEEEEE.....",
    ".........44BFFFFFFEEEEEEE......",
    "........44B.FFFFEEEEEEE........",
    "......A4A.....EEEEEEE..........",
    ".....A4A........8....8.........",
    "....A4A.....777777777777777777.",
    "...A4A........................7",
    "..A4A..........................",
    ".A4A...........................",
    "A4.............................",
    "A.............................."
};
