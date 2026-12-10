#pragma once

#if __has_include(<SDL2/SDL.h>)
#include <SDL2/SDL.h>
#else
// The SDL2 Linux ABI used when only the runtime library is installed.
#include <cstdint>
extern "C" {
struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
struct SDL_Rect { int x, y, w, h; };
int SDL_Init(uint32_t flags);
void SDL_Quit();
const char* SDL_GetError();
SDL_Window* SDL_CreateWindow(const char*, int, int, int, int, uint32_t);
void SDL_DestroyWindow(SDL_Window*);
SDL_Renderer* SDL_CreateRenderer(SDL_Window*, int, uint32_t);
void SDL_DestroyRenderer(SDL_Renderer*);
SDL_Texture* SDL_CreateTexture(SDL_Renderer*, uint32_t, int, int, int);
void SDL_DestroyTexture(SDL_Texture*);
int SDL_UpdateTexture(SDL_Texture*, const SDL_Rect*, const void*, int);
int SDL_RenderClear(SDL_Renderer*);
int SDL_RenderCopy(SDL_Renderer*, SDL_Texture*, const SDL_Rect*, const SDL_Rect*);
void SDL_RenderPresent(SDL_Renderer*);
int SDL_RenderReadPixels(SDL_Renderer*, const SDL_Rect*, uint32_t, void*, int);
uint32_t SDL_MasksToPixelFormatEnum(int, uint32_t, uint32_t, uint32_t, uint32_t);
void SDL_PumpEvents();
int SDL_HasEvent(uint32_t type);
void SDL_FlushEvents(uint32_t min_type, uint32_t max_type);
uint32_t SDL_GetMouseState(int*, int*);
const uint8_t* SDL_GetKeyboardState(int*);
}
constexpr uint32_t SDL_INIT_VIDEO = 0x20, SDL_QUIT = 0x100;
constexpr uint32_t SDL_RENDERER_SOFTWARE = 1, SDL_RENDERER_ACCELERATED = 2;
constexpr uint32_t SDL_FIRSTEVENT = 0, SDL_LASTEVENT = 0xffff;
constexpr int SDL_WINDOWPOS_CENTERED = 0x2fff0000;
constexpr int SDL_TEXTUREACCESS_STREAMING = 1;
enum { SDL_SCANCODE_L = 15, SDL_SCANCODE_R = 21, SDL_SCANCODE_T = 23, SDL_SCANCODE_0 = 39,
       SDL_SCANCODE_ESCAPE = 41, SDL_SCANCODE_MINUS = 45, SDL_SCANCODE_EQUALS = 46,
       SDL_SCANCODE_RIGHT = 79, SDL_SCANCODE_LEFT = 80, SDL_SCANCODE_DOWN = 81,
       SDL_SCANCODE_UP = 82, SDL_SCANCODE_KP_MINUS = 86, SDL_SCANCODE_KP_PLUS = 87 };
constexpr uint32_t SDL_BUTTON_LMASK = 1;
#endif
