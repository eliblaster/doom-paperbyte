// Paperbyte port of doomgeneric: the platform layer, and the plugin ABI that
// src/core/plugins/plugin_runtime.hpp documents.
//
// Copyright (C) 2026 the Paperbyte authors
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the Free
// Software Foundation; either version 2 of the License, or (at your option)
// any later version.
//
// One game runs per module. Every view, whatever its family, shows the same
// game; only the focused view gets input, because the host sends input to
// that view only. The game reads its IWAD from /data/wads and keeps its
// config and saves in /data.

#include <ctype.h>
#include <dirent.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "doomgeneric.h"
#include "doomkeys.h"

#define IMPORT(name) \
  __attribute__((import_module("paperbyte"), import_name(#name)))
#define EXPORT(name) __attribute__((export_name(#name)))

IMPORT(pb_register) void pb_register(int family, const char *type, int len);
IMPORT(pb_present)
void pb_present(int view, int width, int height, const void *rgba, int len);
IMPORT(pb_time_ms) int64_t pb_time_ms(void);
IMPORT(pb_log) void pb_log(const char *text, int len);

enum
{
  kWidth = DOOMGENERIC_RESX,
  kHeight = DOOMGENERIC_RESY,
  kMaxViews = 64,
  kFamilies = 4,
  kWadRescanMs = 2000,
};

static const char kType[] = "doom";

// Doom's own IWAD names, in the order it prefers them.
static const char *const kIwads[] = {"doom2.wad", "plutonia.wad", "tnt.wad",
    "doom.wad", "doom1.wad", "chex.wad", "hacx.wad", "freedm.wad",
    "freedoom2.wad", "freedoom1.wad"};

static enum
{
  Idle,
  NoWad,
  Running
} s_game = Idle;

static int64_t s_lastScan = 0;
static int s_lastTic = -1;

static uint8_t s_frame[kWidth * kHeight * 4];
static unsigned s_frameNumber = 0;

static struct
{
  int id;
  unsigned frameNumber;
} s_views[kMaxViews];

static uint16_t s_keys[64];
static unsigned s_keyRead = 0;
static unsigned s_keyWrite = 0;
// Keys held down, so focus loss can release them.
static uint8_t s_held[256];

static void logText(const char *text)
{
  pb_log(text, (int)strlen(text));
}

// --- No-WAD screen ---------------------------------------------------------

// 3x5 glyphs for the letters the message uses.
static const char kGlyphChars[] = "ADEFGILMNOPSTUW/";

static uint16_t glyph(char c)
{
  // Rows top to bottom, each 3 bits with the leftmost pixel highest.
  static const uint16_t rows[][5] = {
      {2, 5, 7, 5, 5},  // A
      {6, 5, 5, 5, 6},  // D
      {7, 4, 6, 4, 7},  // E
      {7, 4, 6, 4, 4},  // F
      {3, 4, 5, 5, 3},  // G
      {7, 2, 2, 2, 7},  // I
      {4, 4, 4, 4, 7},  // L
      {5, 7, 7, 5, 5},  // M
      {6, 5, 5, 5, 5},  // N
      {2, 5, 5, 5, 2},  // O
      {6, 5, 6, 4, 4},  // P
      {3, 4, 2, 1, 6},  // S
      {7, 2, 2, 2, 2},  // T
      {5, 5, 5, 5, 7},  // U
      {5, 5, 7, 7, 5},  // W
      {1, 1, 2, 4, 4},  // /
  };
  const char *found = strchr(kGlyphChars, c);
  if (c == ' ' || found == NULL)
  {
    return 0;
  }
  const uint16_t *r = rows[found - kGlyphChars];
  return (uint16_t)(r[0] << 12 | r[1] << 9 | r[2] << 6 | r[3] << 3 | r[4]);
}

static void drawText(const char *text, int row, int scale)
{
  const int width = (int)strlen(text) * 4 * scale - scale;
  int x0 = (kWidth - width) / 2;
  const int y0 = row;
  for (; *text != '\0'; ++text, x0 += 4 * scale)
  {
    const uint16_t bits = glyph(*text);
    for (int y = 0; y < 5 * scale; ++y)
    {
      for (int x = 0; x < 3 * scale; ++x)
      {
        if ((bits >> (14 - (y / scale) * 3 - x / scale)) & 1)
        {
          uint8_t *p = s_frame + ((y0 + y) * kWidth + x0 + x) * 4;
          p[0] = 0xf0;
          p[1] = 0xd8;
          p[2] = 0xa0;
        }
      }
    }
  }
}

static void drawNoWad(void)
{
  for (int i = 0; i < kWidth * kHeight; ++i)
  {
    s_frame[i * 4] = 0x30;
    s_frame[i * 4 + 1] = 0x08;
    s_frame[i * 4 + 2] = 0x08;
    s_frame[i * 4 + 3] = 0xff;
  }
  drawText("NO WAD", kHeight / 2 - 40, 4);
  drawText("ADD ONE TO", kHeight / 2 + 4, 2);
  drawText("PLUGINS/DOOM/DATA/WADS", kHeight / 2 + 24, 2);
  ++s_frameNumber;
}

// --- Game ------------------------------------------------------------------

// The first IWAD in /data/wads, as a path relative to /data, or NULL.
static char *findIwad(void)
{
  static char path[300];
  DIR *dir = opendir("/data/wads");
  if (dir == NULL)
  {
    return NULL;
  }
  int best = -1;
  struct dirent *entry;
  while ((entry = readdir(dir)) != NULL)
  {
    for (int i = 0; i < (int)(sizeof kIwads / sizeof *kIwads); ++i)
    {
      if ((best < 0 || i < best) && strlen(entry->d_name) < 64
          && strcasecmp(entry->d_name, kIwads[i]) == 0)
      {
        best = i;
        strcpy(path, "wads/");
        strcat(path, entry->d_name);
      }
    }
  }
  closedir(dir);
  return best < 0 ? NULL : path;
}

static void startGame(int64_t now)
{
  if (s_game == Running || (s_game == NoWad && now - s_lastScan < kWadRescanMs))
  {
    return;
  }
  s_lastScan = now;
  mkdir("/data/wads", 0755);
  char *iwad = findIwad();
  if (iwad == NULL)
  {
    if (s_game != NoWad)
    {
      logText("doom: no IWAD in /data/wads");
      s_game = NoWad;
      drawNoWad();
    }
    return;
  }
  // Config and saves go to the current directory.
  chdir("/data");
  static char *argv[] = {"doom", "-iwad", NULL, NULL};
  argv[2] = iwad;
  s_game = Running;
  doomgeneric_Create(3, argv);
}

// WASI has no shell; Doom only uses one to show error boxes with zenity.
int system(const char *command)
{
  (void)command;
  return -1;
}

void DG_Init(void)
{
}

void DG_DrawFrame(void)
{
  const uint32_t *in = DG_ScreenBuffer;
  uint8_t *out = s_frame;
  for (int i = 0; i < kWidth * kHeight; ++i, out += 4)
  {
    const uint32_t pixel = in[i];
    out[0] = (uint8_t)(pixel >> 16);
    out[1] = (uint8_t)(pixel >> 8);
    out[2] = (uint8_t)pixel;
    out[3] = 0xff;
  }
  ++s_frameNumber;
}

// The host can't block; Doom only sleeps while it waits for the next tic,
// and the game is ticked once a tic has passed.
void DG_SleepMs(uint32_t ms)
{
  (void)ms;
}

uint32_t DG_GetTicksMs(void)
{
  return (uint32_t)pb_time_ms();
}

int DG_GetKey(int *pressed, unsigned char *key)
{
  if (s_keyRead == s_keyWrite)
  {
    return 0;
  }
  const uint16_t data = s_keys[s_keyRead++ % 64];
  *pressed = data >> 8;
  *key = (unsigned char)data;
  return 1;
}

void DG_SetWindowTitle(const char *title)
{
  (void)title;
}

// --- Input -----------------------------------------------------------------

static void queueKey(int pressed, int key)
{
  // Repeats of a held key still matter in menus; releases need a press.
  if (key <= 0 || key > 255 || (!pressed && !s_held[key])
      || s_keyWrite - s_keyRead >= 64)
  {
    return;
  }
  s_held[key] = (uint8_t)pressed;
  s_keys[s_keyWrite++ % 64] = (uint16_t)(pressed << 8 | key);
}

// Qt::Key to a Doom key; 0 when Doom has no use for it.
static int doomKey(int key)
{
  switch (key)
  {
    case 0x01000000:
      return KEY_ESCAPE;
    case 0x01000001:
      return KEY_TAB;
    case 0x01000003:
      return KEY_BACKSPACE;
    case 0x01000004:
    case 0x01000005:
      return KEY_ENTER;
    case 0x01000008:
      return KEY_PAUSE;
    case 0x01000012:
      return KEY_LEFTARROW;
    case 0x01000013:
      return KEY_UPARROW;
    case 0x01000014:
      return KEY_RIGHTARROW;
    case 0x01000015:
      return KEY_DOWNARROW;
    case 0x01000020:
      return KEY_RSHIFT;
    case 0x01000021:
      return KEY_FIRE;
    case 0x01000023:
      return KEY_LALT;
    case 0x01000030:
      return KEY_F1;
    case 0x01000031:
      return KEY_F2;
    case 0x01000032:
      return KEY_F3;
    case 0x01000033:
      return KEY_F4;
    case 0x01000034:
      return KEY_F5;
    case 0x01000035:
      return KEY_F6;
    case 0x01000036:
      return KEY_F7;
    case 0x01000037:
      return KEY_F8;
    case 0x01000038:
      return KEY_F9;
    case 0x01000039:
      return KEY_F10;
    case 0x0100003a:
      return KEY_F11;
    case 0x0100003b:
      return KEY_F12;
    case ' ':
      return KEY_USE;
    case '+':
      return KEY_EQUALS;
    default:
      return key > ' ' && key < 0x7f ? tolower(key) : 0;
  }
}

// --- Plugin ABI ------------------------------------------------------------

EXPORT(pb_api_version) int pbApiVersion(void)
{
  return 1;
}

EXPORT(pb_alloc) void *pbAlloc(int size)
{
  return malloc((size_t)size);
}

EXPORT(pb_free) void pbFree(void *pointer)
{
  free(pointer);
}

EXPORT(pb_enable) void pbEnable(void)
{
  for (int family = 0; family < kFamilies; ++family)
  {
    pb_register(family, kType, (int)strlen(kType));
  }
}

EXPORT(pb_view_create)

int pbViewCreate(int view, int family, const char *type, int typeLength,
    const void *state, int stateLength, int width, int height)
{
  (void)family, (void)state, (void)stateLength, (void)width, (void)height;
  if (typeLength != (int)strlen(kType) || memcmp(type, kType, strlen(kType)))
  {
    return 0;
  }
  for (int i = 0; i < kMaxViews; ++i)
  {
    if (s_views[i].id == 0)
    {
      s_views[i].id = view;
      s_views[i].frameNumber = 0;
      return 1;
    }
  }
  return 0;
}

EXPORT(pb_view_destroy) void pbViewDestroy(int view)
{
  for (int i = 0; i < kMaxViews; ++i)
  {
    if (s_views[i].id == view)
    {
      s_views[i].id = 0;
    }
  }
}

EXPORT(pb_view_tick) void pbViewTick(int view)
{
  const int64_t now = pb_time_ms();
  startGame(now);
  // Several views tick the one game; it advances once per tic.
  const int tic = (int)(now * 35 / 1000);
  if (s_game == Running && tic != s_lastTic)
  {
    s_lastTic = tic;
    doomgeneric_Tick();
  }
  for (int i = 0; i < kMaxViews; ++i)
  {
    if (s_views[i].id == view && s_views[i].frameNumber != s_frameNumber
        && s_frameNumber != 0)
    {
      s_views[i].frameNumber = s_frameNumber;
      pb_present(view, kWidth, kHeight, s_frame, (int)sizeof s_frame);
    }
  }
}

EXPORT(pb_view_input)

void pbViewInput(
    int view, int type, int key, float x, float y, int buttons, int modifiers)
{
  (void)view, (void)x, (void)y, (void)modifiers;
  switch (type)
  {
    case 1:
    case 2:
      queueKey(type == 1, doomKey(key));
      break;
    case 3:
    case 4:
    case 5:
      queueKey((buttons & 1) != 0, KEY_FIRE);
      break;
    default:
      break;
  }
}

EXPORT(pb_view_focus) void pbViewFocus(int view, int focused)
{
  (void)view;
  if (!focused)
  {
    for (int key = 1; key < 256; ++key)
    {
      if (s_held[key])
      {
        queueKey(0, key);
      }
    }
  }
}

EXPORT(pb_view_resize) void pbViewResize(int view, int width, int height)
{
  (void)view, (void)width, (void)height;
}
