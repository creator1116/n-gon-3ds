#ifndef NGON_RENDERER_H
#define NGON_RENDERER_H

#include <stdbool.h>
#include <stdint.h>
#include "quickjs.h"

enum { GAME_WIDTH = 400, HUD_WIDTH = 320, GAME_HEIGHT = 240 };

bool renderer_init(const char *font_path);
void renderer_destroy(void);
bool renderer_copy_to_screen(uint16_t *framebuffer);
bool renderer_copy_hud(uint16_t *framebuffer);
void renderer_set_hud(const char *text);
JSValue renderer_draw(JSContext *ctx, JSValueConst this_value, int argc, JSValueConst *args);

#endif
