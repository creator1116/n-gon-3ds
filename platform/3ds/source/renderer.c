#include "renderer.h"

#include <math.h>
#include <stddef.h>
#include <string.h>
#include <plutovg.h>

static plutovg_surface_t *surface;
static plutovg_canvas_t *canvas;
static plutovg_font_face_t *font;
static plutovg_surface_t *hud_surface;
static plutovg_canvas_t *hud_canvas;
static bool top_dirty;
static bool hud_cached;
static int hud_dirty_top, hud_dirty_bottom;
static uint16_t *hud_last_framebuffer;
static bool unscoped_clip;
static unsigned save_depth;
static JSClassID path_class;
static JSClassID paint_class;

enum { FULL_RASTER = 0, NORMAL_RASTER, FAST_RASTER, HALF_RASTER, COMBAT_RASTER, RASTER_COUNT };
static const int raster_numerators[RASTER_COUNT] = {10, 8, 6, 5, 4};
static plutovg_surface_t *raster_surfaces[RASTER_COUNT];
static plutovg_canvas_t *raster_canvases[RASTER_COUNT];
static unsigned active_raster, requested_raster;
static int raster_height;
static float raster_scale;

static void select_raster(unsigned index)
{
    active_raster = index;
    surface = raster_surfaces[index];
    canvas = raster_canvases[index];
    raster_height = GAME_HEIGHT * raster_numerators[index] / 10;
    raster_scale = raster_numerators[index] / 10.0f;
}

bool renderer_init(const char *font_path)
{
    hud_cached = false;
    hud_dirty_top = GAME_HEIGHT;
    hud_dirty_bottom = 0;
    hud_last_framebuffer = NULL;
    // Both LCDs store columns from bottom to top, so the surfaces are rotated.
    for (unsigned i = 0; i < RASTER_COUNT; ++i) {
        const int scale = raster_numerators[i];
        raster_surfaces[i] = plutovg_surface_create(GAME_HEIGHT * scale / 10, GAME_WIDTH * scale / 10);
        if (!raster_surfaces[i]) return false;
        raster_canvases[i] = plutovg_canvas_create(raster_surfaces[i]);
        if (!raster_canvases[i]) return false;
    }
    requested_raster = FULL_RASTER;
    select_raster(FULL_RASTER);
    font = plutovg_font_face_load_from_file(font_path, 0);
    hud_surface = plutovg_surface_create(GAME_HEIGHT, HUD_WIDTH);
    if (hud_surface) hud_canvas = plutovg_canvas_create(hud_surface);
    if (hud_canvas) {
        plutovg_matrix_t rotation;
        plutovg_matrix_init(&rotation, 0, 1, -1, 0, GAME_HEIGHT, 0);
        plutovg_canvas_set_matrix(hud_canvas, &rotation);
    }
    return canvas && font && hud_canvas;
}

void renderer_destroy(void)
{
    if (font) plutovg_font_face_destroy(font);
    for (unsigned i = 0; i < RASTER_COUNT; ++i) {
        if (raster_canvases[i]) plutovg_canvas_destroy(raster_canvases[i]);
        if (raster_surfaces[i]) plutovg_surface_destroy(raster_surfaces[i]);
    }
    if (hud_canvas) plutovg_canvas_destroy(hud_canvas);
    if (hud_surface) plutovg_surface_destroy(hud_surface);
}

static uint16_t rgb565(uint32_t rgba)
{
    return ((rgba >> 8) & 0xf800u) | ((rgba >> 5) & 0x07e0u) | ((rgba >> 3) & 0x001fu);
}

static void convert_rgb565(const uint32_t *pixels, uint16_t *framebuffer, size_t pixel_count)
{
    for (size_t i = 0; i < pixel_count; ++i) framebuffer[i] = rgb565(pixels[i]);
}

static void copy_rgb565(plutovg_surface_t *source, uint16_t *framebuffer, size_t pixel_count)
{
    convert_rgb565((const uint32_t *)plutovg_surface_get_data(source), framebuffer, pixel_count);
}

bool renderer_copy_to_screen(uint16_t *framebuffer)
{
    if (!top_dirty) return false;
    if (active_raster == FULL_RASTER) {
        copy_rgb565(surface, framebuffer, GAME_WIDTH * GAME_HEIGHT);
        top_dirty = false;
        return true;
    }
    const uint32_t *pixels = (const uint32_t *)plutovg_surface_get_data(surface);
    const int numerator = raster_numerators[active_raster];
    int previous = -1;
    for (int column = 0; column < GAME_WIDTH; ++column) {
        // Convert each source pixel once and copy repeated columns together.
        const int source = (numerator * column + numerator / 2) / 10;
        if (source == previous) {
            memcpy(framebuffer, framebuffer - GAME_HEIGHT, GAME_HEIGHT * sizeof(*framebuffer));
        } else {
            const uint32_t *input = pixels + source * raster_height;
            uint16_t *output = framebuffer;
            if (active_raster == COMBAT_RASTER) {
                for (int row = 0; row < raster_height; row += 2) {
                    output[0] = output[1] = rgb565(input[0]);
                    output[2] = output[3] = output[4] = rgb565(input[1]);
                    input += 2;
                    output += 5;
                }
            } else if (active_raster == HALF_RASTER) {
                for (int row = 0; row < raster_height; ++row) {
                    output[0] = output[1] = rgb565(*input++);
                    output += 2;
                }
            } else if (active_raster == FAST_RASTER) {
                for (int row = 0; row < raster_height; row += 3) {
                    output[0] = output[1] = rgb565(input[0]);
                    output[2] = rgb565(input[1]);
                    output[3] = output[4] = rgb565(input[2]);
                    input += 3;
                    output += 5;
                }
            } else {
                for (int row = 0; row < raster_height; row += 4) {
                    output[0] = rgb565(input[0]);
                    output[1] = rgb565(input[1]);
                    output[2] = output[3] = rgb565(input[2]);
                    output[4] = rgb565(input[3]);
                    input += 4;
                    output += 5;
                }
            }
        }
        previous = source;
        framebuffer += GAME_HEIGHT;
    }
    top_dirty = false;
    return true;
}

enum { HUD_ROWS = 14, HUD_LINE_BYTES = 192 };
typedef struct {
    const char *text;
    size_t length;
    int top, bottom;
} HudLine;

static HudLine previous_hud[HUD_ROWS];
static char previous_hud_text[HUD_ROWS][HUD_LINE_BYTES];

static float hud_baseline(unsigned row)
{
    return 20 + row * 16;
}

static void measure_hud_line(HudLine *line, unsigned row)
{
    line->top = GAME_HEIGHT;
    line->bottom = 0;
    if (!line->length) return;
    const float y = hud_baseline(row);
    const bool highlight = line->text[0] == '>';
    plutovg_rect_t bounds;
    plutovg_canvas_set_font(hud_canvas, font, row == 0 ? 18 : 14);
    plutovg_canvas_text_extents(hud_canvas, line->text, line->length, PLUTOVG_TEXT_ENCODING_UTF8, &bounds);
    float top = y + bounds.y - 1;
    float bottom = y + bounds.y + bounds.h + 1;
    if (highlight) {
        top = fminf(top, y - 13);
        bottom = fmaxf(bottom, y + 3);
    }
    line->top = (int)fmaxf(0, floorf(top));
    line->bottom = (int)fminf(GAME_HEIGHT, ceilf(bottom));
}

void renderer_set_hud(const char *text)
{
    const plutovg_color_t background = {0.06f, 0.08f, 0.11f, 1};
    HudLine lines[HUD_ROWS];
    int top = hud_cached ? GAME_HEIGHT : 0;
    int bottom = hud_cached ? 0 : GAME_HEIGHT;
    bool cacheable = true;
    for (unsigned row = 0; row < HUD_ROWS; ++row) {
        const char *end = strchr(text, '\n');
        if (!end) end = text + strlen(text);
        HudLine *line = &lines[row];
        const HudLine *previous = &previous_hud[row];
        const size_t length = end - text;
        *line = (HudLine){.text = text, .length = length};
        if (length >= HUD_LINE_BYTES) cacheable = false;
        if (hud_cached && length == previous->length && memcmp(text, previous->text, length) == 0) {
            line->top = previous->top;
            line->bottom = previous->bottom;
        } else {
            measure_hud_line(line, row);
            if (line->top < top) top = line->top;
            if (line->bottom > bottom) bottom = line->bottom;
            if (hud_cached && previous->top < top) top = previous->top;
            if (hud_cached && previous->bottom > bottom) bottom = previous->bottom;
        }
        text = *end ? end + 1 : end;
    }
    if (top >= bottom) return;
    const bool partial = top != 0 || bottom != GAME_HEIGHT;
    if (partial) {
        // Redraw the intersecting lines in their original order. Keep a clip
        // because glyphs and selected-row highlights can cross line boundaries.
        plutovg_canvas_save(hud_canvas);
        plutovg_canvas_clip_rect(hud_canvas, 0, top, HUD_WIDTH, bottom - top);
        plutovg_canvas_set_operator(hud_canvas, PLUTOVG_OPERATOR_SRC);
        plutovg_canvas_set_color(hud_canvas, &background);
        plutovg_canvas_fill_rect(hud_canvas, 0, top, HUD_WIDTH, bottom - top);
        plutovg_canvas_set_operator(hud_canvas, PLUTOVG_OPERATOR_SRC_OVER);
    } else plutovg_surface_clear(hud_surface, &background);

    for (unsigned row = 0; row < HUD_ROWS; ++row) {
        const HudLine *line = &lines[row];
        if (!line->length || line->top >= bottom || line->bottom <= top) continue;
        const float y = hud_baseline(row);
        if (line->text[0] == '>') {
            plutovg_canvas_set_rgb(hud_canvas, 0.16f, 0.25f, 0.32f);
            plutovg_canvas_fill_rect(hud_canvas, 8, y - 13, 304, 16);
        }
        plutovg_canvas_set_font(hud_canvas, font, row == 0 ? 18 : 14);
        plutovg_canvas_set_rgb(hud_canvas, 0.92f, 0.95f, 0.97f);
        plutovg_canvas_fill_text(hud_canvas, line->text, line->length, PLUTOVG_TEXT_ENCODING_UTF8, 13, y);
    }
    if (partial) plutovg_canvas_restore(hud_canvas);
    hud_cached = cacheable;
    if (hud_cached) {
        for (unsigned row = 0; row < HUD_ROWS; ++row) {
            previous_hud[row] = lines[row];
            memcpy(previous_hud_text[row], lines[row].text, lines[row].length);
            previous_hud[row].text = previous_hud_text[row];
        }
    }
    if (top < hud_dirty_top) hud_dirty_top = top;
    if (bottom > hud_dirty_bottom) hud_dirty_bottom = bottom;
}

bool renderer_copy_hud(uint16_t *framebuffer)
{
    if (hud_dirty_top >= hud_dirty_bottom) return false;
    const int count = hud_dirty_bottom - hud_dirty_top;
    if (framebuffer != hud_last_framebuffer || count == GAME_HEIGHT) {
        copy_rgb565(hud_surface, framebuffer, HUD_WIDTH * GAME_HEIGHT);
    } else {
        // Both surfaces store LCD columns in reverse Y order.
        const int start = GAME_HEIGHT - hud_dirty_bottom;
        const uint32_t *pixels = (const uint32_t *)plutovg_surface_get_data(hud_surface);
        for (int x = 0; x < HUD_WIDTH; ++x) {
            const int offset = x * GAME_HEIGHT + start;
            convert_rgb565(pixels + offset, framebuffer + offset, count);
        }
    }
    hud_last_framebuffer = framebuffer;
    hud_dirty_top = GAME_HEIGHT;
    hud_dirty_bottom = 0;
    return true;
}

static float number(JSContext *ctx, JSValueConst arg)
{
    double value;
    return JS_ToFloat64(ctx, &value, arg) == 0 && isfinite(value) ? (float)value : 0;
}

static float number_at(JSContext *ctx, JSValueConst array, uint32_t index)
{
    JSValue value = JS_GetPropertyUint32(ctx, array, index);
    float result = number(ctx, value);
    JS_FreeValue(ctx, value);
    return result;
}

static unsigned array_length(JSContext *ctx, JSValueConst array, unsigned limit)
{
    JSValue value = JS_GetPropertyStr(ctx, array, "length");
    uint32_t size = 0;
    JS_ToUint32(ctx, &size, value);
    JS_FreeValue(ctx, value);
    return size < limit ? size : limit;
}

static bool string_is(JSContext *ctx, JSValueConst value, const char *expected)
{
    const char *text = JS_ToCString(ctx, value);
    bool equal = text && strcmp(text, expected) == 0;
    if (text) JS_FreeCString(ctx, text);
    return equal;
}

static plutovg_color_t color(JSContext *ctx, JSValueConst value)
{
    if (JS_IsNumber(value)) {
        uint32_t packed = 0;
        JS_ToUint32(ctx, &packed, value);
        const float scale = 1.0f / 255.0f;
        return (plutovg_color_t){(packed >> 24) * scale, ((packed >> 16) & 255) * scale,
            ((packed >> 8) & 255) * scale, (packed & 255) * scale};
    }
    const char *text = JS_ToCString(ctx, value);
    plutovg_color_t result = {0, 0, 0, 1};
    if (text) {
        plutovg_color_parse(&result, text, -1);
        JS_FreeCString(ctx, text);
    }
    return result;
}

static plutovg_paint_t *gradient_paint(JSContext *ctx, JSValueConst paint)
{
    JSValue kind = JS_GetPropertyStr(ctx, paint, "type");
    JSValue points = JS_GetPropertyStr(ctx, paint, "points");
    JSValue entries = JS_GetPropertyStr(ctx, paint, "stops");
    plutovg_gradient_stop_t stops[32];
    unsigned count = array_length(ctx, entries, 32);
    for (unsigned i = 0; i < count; ++i) {
        JSValue entry = JS_GetPropertyUint32(ctx, entries, i);
        JSValue entry_color = JS_GetPropertyUint32(ctx, entry, 1);
        stops[i].offset = number_at(ctx, entry, 0);
        stops[i].color = color(ctx, entry_color);
        JS_FreeValue(ctx, entry_color);
        JS_FreeValue(ctx, entry);
    }
    float xy[6];
    for (unsigned i = 0; i < 6; ++i) xy[i] = number_at(ctx, points, i);
    plutovg_paint_t *gradient;
    if (!count) gradient = plutovg_paint_create_rgba(0, 0, 0, 0);
    else if (number(ctx, kind) == 0) {
        gradient = plutovg_paint_create_linear_gradient(xy[0], xy[1], xy[2], xy[3],
            PLUTOVG_SPREAD_METHOD_PAD, stops, count, NULL);
    } else {
        gradient = plutovg_paint_create_radial_gradient(xy[3], xy[4], xy[5], xy[0], xy[1], xy[2],
            PLUTOVG_SPREAD_METHOD_PAD, stops, count, NULL);
    }
    JS_FreeValue(ctx, entries);
    JS_FreeValue(ctx, points);
    JS_FreeValue(ctx, kind);
    return gradient;
}

static void set_paint(JSContext *ctx, JSValueConst paint)
{
    if (JS_IsString(paint) || JS_IsNumber(paint)) {
        plutovg_color_t rgba = color(ctx, paint);
        plutovg_canvas_set_color(canvas, &rgba);
        return;
    }
    if (!JS_IsObject(paint)) {
        plutovg_canvas_set_rgb(canvas, 0, 0, 0);
        return;
    }
    plutovg_paint_t *retained = paint_class ? JS_GetOpaque(paint, paint_class) : NULL;
    if (retained) plutovg_canvas_set_paint(canvas, retained);
    else {
        plutovg_paint_t *temporary = gradient_paint(ctx, paint);
        plutovg_canvas_set_paint(canvas, temporary);
        plutovg_paint_destroy(temporary);
    }
}

static bool set_matrix(JSContext *ctx, JSValueConst array)
{
    float values[6];
    if (JS_IsArray(array)) {
        for (unsigned i = 0; i < 6; ++i) values[i] = number_at(ctx, array, i);
    } else {
        size_t offset, bytes, element_size, size;
        JSValue buffer = JS_GetTypedArrayBuffer(ctx, array, &offset, &bytes, &element_size);
        if (JS_IsException(buffer)) return false;
        const uint8_t *data = JS_GetArrayBuffer(ctx, &size, buffer);
        bool valid = data && offset <= size && bytes <= size - offset &&
            element_size == sizeof(double) && bytes >= 6 * sizeof(double);
        if (valid) {
            const double *packed = (const double *)(data + offset);
            for (unsigned i = 0; i < 6; ++i) values[i] = isfinite(packed[i]) ? (float)packed[i] : 0;
        }
        JS_FreeValue(ctx, buffer);
        if (!valid) { JS_ThrowTypeError(ctx, "invalid drawing matrix"); return false; }
    }
    plutovg_matrix_t matrix;
    plutovg_matrix_init(&matrix, -values[1] * raster_scale, values[0] * raster_scale,
        -values[3] * raster_scale, values[2] * raster_scale,
        raster_height - values[5] * raster_scale, values[4] * raster_scale);
    plutovg_canvas_set_matrix(canvas, &matrix);
    return true;
}

static uint32_t scale_argb(uint32_t color, unsigned alpha)
{
    uint32_t rb = (color & 0xff00ffu) * alpha;
    uint32_t ag = ((color >> 8) & 0xff00ffu) * alpha;
    rb = (rb + ((rb >> 8) & 0xff00ffu) + 0x800080u) >> 8;
    ag += ((ag >> 8) & 0xff00ffu) + 0x800080u;
    return (rb & 0xff00ffu) | (ag & 0xff00ff00u);
}

static void solid_span(uint32_t *pixel, unsigned count, uint32_t rgb, unsigned alpha)
{
    if (alpha == 255) {
        const uint32_t opaque = rgb | 0xff000000u;
        for (unsigned i = 0; i < count; ++i) pixel[i] = opaque;
    } else if (alpha) {
        const uint32_t source = scale_argb(rgb | 0xff000000u, alpha);
        const unsigned remaining = 255 - alpha;
        for (unsigned i = 0; i < count; ++i) pixel[i] = source + scale_argb(pixel[i], remaining);
    }
}

static bool fill_solid_rect(float x, float y, float width, float height, uint32_t rgba, float opacity)
{
    plutovg_matrix_t transform;
    plutovg_canvas_get_matrix(canvas, &transform);
    // The top surface is rotated for the LCD. Both axis-aligned orientations
    // still map a game rectangle to an axis-aligned rectangle in memory.
    if ((transform.a != 0 || transform.d != 0) && (transform.b != 0 || transform.c != 0)) return false;
    float x0, y0, x1, y1;
    plutovg_matrix_map(&transform, x, y, &x0, &y0);
    plutovg_matrix_map(&transform, x + width, y + height, &x1, &y1);
    if (!isfinite(x0) || !isfinite(y0) || !isfinite(x1) || !isfinite(y1)) return false;
    const float left = fmaxf(0, fminf(x0, x1));
    const float top = fmaxf(0, fminf(y0, y1));
    const float right = fminf(plutovg_surface_get_width(surface), fmaxf(x0, x1));
    const float bottom = fminf(plutovg_surface_get_height(surface), fmaxf(y0, y1));
    if (left >= right || top >= bottom || opacity <= 0) return true;

    const int first_x = (int)left, first_y = (int)top;
    const int last_x = (int)ceilf(right) - 1, last_y = (int)ceilf(bottom) - 1;
    const float first_coverage = fminf(first_x + 1, right) - left;
    const float last_coverage = right - last_x;
    const float top_coverage = fminf(first_y + 1, bottom) - top;
    const float bottom_coverage = bottom - last_y;
    const uint32_t rgb = rgba >> 8;
    const float alpha = (rgba & 255u) * fminf(opacity, 1);
    const int stride = plutovg_surface_get_stride(surface) / sizeof(uint32_t);
    uint32_t *pixels = (uint32_t *)plutovg_surface_get_data(surface);
    for (int row = first_y; row <= last_y; ++row) {
        uint32_t *pixel = pixels + row * stride + first_x;
        const float coverage = row == first_y ? top_coverage : row == last_y ? bottom_coverage : 1;
        const float row_alpha = coverage * alpha;
        solid_span(pixel, 1, rgb, (unsigned)(row_alpha * first_coverage + 0.5f));
        if (last_x > first_x) {
            solid_span(pixel + 1, last_x - first_x - 1, rgb, (unsigned)(row_alpha + 0.5f));
            solid_span(pixel + last_x - first_x, 1, rgb, (unsigned)(row_alpha * last_coverage + 0.5f));
        }
    }
    return true;
}

static bool load_path(JSContext *ctx, JSValueConst array, size_t limit, plutovg_path_t *output)
{
    size_t offset, bytes, element_size, size;
    JSValue buffer = JS_GetTypedArrayBuffer(ctx, array, &offset, &bytes, &element_size);
    if (JS_IsException(buffer)) return false;
    const uint8_t *data = JS_GetArrayBuffer(ctx, &size, buffer);
    if (!data || element_size != sizeof(double) || offset > size || bytes > size - offset) {
        JS_FreeValue(ctx, buffer);
        JS_ThrowTypeError(ctx, "invalid drawing path");
        return false;
    }
    plutovg_path_reset(output);
    const double *path = (const double *)(data + offset);
    const size_t capacity = bytes / sizeof(double);
    const size_t count = limit < capacity ? limit : capacity;
    static const size_t sizes[] = {2, 2, 4, 6, 0};
    for (size_t i = 0; i < count;) {
        double opcode = path[i++];
        if (!(opcode >= 0 && opcode <= 4)) break;
        unsigned op = (unsigned)opcode;
        if (sizes[op] > count - i) break;
        const double *p = path + i;
        switch (op) {
        case 0: plutovg_path_move_to(output, p[0], p[1]); break;
        case 1: plutovg_path_line_to(output, p[0], p[1]); break;
        case 2: plutovg_path_quad_to(output, p[0], p[1], p[2], p[3]); break;
        case 3: plutovg_path_cubic_to(output, p[0], p[1], p[2], p[3], p[4], p[5]); break;
        case 4: plutovg_path_close(output); break;
        }
        i += sizes[op];
    }
    JS_FreeValue(ctx, buffer);
    return true;
}

static void free_retained_path(JSRuntime *rt, JSValue value)
{
    (void)rt;
    plutovg_path_t *path = JS_GetOpaque(value, path_class);
    if (path) plutovg_path_destroy(path);
}

static JSValue retain_path(JSContext *ctx, JSValueConst commands)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    if (!path_class) JS_NewClassID(rt, &path_class);
    if (!JS_IsRegisteredClass(rt, path_class)) {
        const JSClassDef definition = {.class_name = "RetainedCanvasPath", .finalizer = free_retained_path};
        if (JS_NewClass(rt, path_class, &definition) < 0) return JS_ThrowOutOfMemory(ctx);
    }
    plutovg_path_t *path = plutovg_path_create();
    if (!path) return JS_ThrowOutOfMemory(ctx);
    if (!load_path(ctx, commands, SIZE_MAX, path)) { plutovg_path_destroy(path); return JS_EXCEPTION; }
    JSValue result = JS_NewObjectClass(ctx, path_class);
    if (JS_IsException(result)) plutovg_path_destroy(path);
    else JS_SetOpaque(result, path);
    return result;
}

static void free_retained_paint(JSRuntime *rt, JSValue value)
{
    (void)rt;
    plutovg_paint_t *paint = JS_GetOpaque(value, paint_class);
    if (paint) plutovg_paint_destroy(paint);
}

static JSValue retain_paint(JSContext *ctx, JSValueConst style)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    if (!paint_class) JS_NewClassID(rt, &paint_class);
    if (!JS_IsRegisteredClass(rt, paint_class)) {
        const JSClassDef definition = {.class_name = "RetainedCanvasPaint", .finalizer = free_retained_paint};
        if (JS_NewClass(rt, paint_class, &definition) < 0) return JS_ThrowOutOfMemory(ctx);
    }
    plutovg_paint_t *paint = gradient_paint(ctx, style);
    if (!paint) return JS_ThrowOutOfMemory(ctx);
    JSValue result = JS_NewObjectClass(ctx, paint_class);
    if (JS_IsException(result)) plutovg_paint_destroy(paint);
    else JS_SetOpaque(result, paint);
    return result;
}

static void stroke_style(JSContext *ctx, JSValueConst *args, unsigned options)
{
    unsigned join = (options >> 2) & 3u, cap = (options >> 4) & 3u;
    plutovg_canvas_set_line_width(canvas, number(ctx, args[6]));
    plutovg_canvas_set_line_join(canvas, join == 1 ? PLUTOVG_LINE_JOIN_ROUND
        : join == 2 ? PLUTOVG_LINE_JOIN_BEVEL : PLUTOVG_LINE_JOIN_MITER);
    plutovg_canvas_set_line_cap(canvas, cap == 1 ? PLUTOVG_LINE_CAP_ROUND
        : cap == 2 ? PLUTOVG_LINE_CAP_SQUARE : PLUTOVG_LINE_CAP_BUTT);
    plutovg_canvas_set_miter_limit(canvas, number(ctx, args[7]));
    float dashes[32];
    unsigned count = array_length(ctx, args[8], 32);
    for (unsigned i = 0; i < count; ++i) dashes[i] = number_at(ctx, args[8], i);
    plutovg_canvas_set_dash(canvas, number(ctx, args[9]), dashes, count);
}

static JSValue draw_text(JSContext *ctx, int op, JSValueConst *args)
{
    const char *text = JS_ToCString(ctx, args[1]);
    if (!text) return JS_EXCEPTION;
    float size = number(ctx, args[op == 9 ? 2 : 4]);
    plutovg_canvas_set_font(canvas, font, size);
    float width = plutovg_canvas_text_extents(canvas, text, -1, PLUTOVG_TEXT_ENCODING_UTF8, NULL);
    if (op != 9 && size > 0) {
        top_dirty = true;
        float x = number(ctx, args[2]), y = number(ctx, args[3]);
        if (string_is(ctx, args[5], "center")) x -= width / 2;
        if (string_is(ctx, args[5], "end") || string_is(ctx, args[5], "right")) x -= width;
        if (string_is(ctx, args[6], "middle")) y += size * 0.35f;
        if (string_is(ctx, args[6], "top")) y += size * 0.8f;
        if (!set_matrix(ctx, args[7])) { JS_FreeCString(ctx, text); return JS_EXCEPTION; }
        set_paint(ctx, args[8]);
        plutovg_canvas_set_opacity(canvas, number(ctx, args[9]));
        plutovg_canvas_set_operator(canvas, PLUTOVG_OPERATOR_SRC_OVER);
        if (op == 7) plutovg_canvas_fill_text(canvas, text, -1, PLUTOVG_TEXT_ENCODING_UTF8, x, y);
        else {
            plutovg_canvas_set_line_width(canvas, number(ctx, args[10]));
            plutovg_canvas_stroke_text(canvas, text, -1, PLUTOVG_TEXT_ENCODING_UTF8, x, y);
        }
    }
    JS_FreeCString(ctx, text);
    return JS_NewFloat64(ctx, width);
}

JSValue renderer_draw(JSContext *ctx, JSValueConst this_value, int argc, JSValueConst *args)
{
    (void)this_value;
    int32_t op;
    if (!argc || JS_ToInt32(ctx, &op, args[0])) return JS_EXCEPTION;
    switch (op) {
    case 0: case 1: case 5: {
        const int length_arg = op == 1 ? 10 : 6;
        if (argc <= length_arg) return JS_ThrowTypeError(ctx, "invalid drawing arguments");
        plutovg_path_t *path = path_class ? JS_GetOpaque(args[1], path_class) : NULL;
        if (!path) {
            uint32_t length;
            if (JS_ToUint32(ctx, &length, args[length_arg]) < 0 ||
                !load_path(ctx, args[1], length, plutovg_canvas_get_path(canvas))) return JS_EXCEPTION;
        }
        unsigned options = (unsigned)number(ctx, args[5]);
        if (!set_matrix(ctx, args[2])) return JS_EXCEPTION;
        plutovg_canvas_set_fill_rule(canvas, (options & 1)
            ? PLUTOVG_FILL_RULE_EVEN_ODD : PLUTOVG_FILL_RULE_NON_ZERO);
        if (op == 5) {
            if (!save_depth) unscoped_clip = true;
            if (path) plutovg_canvas_clip_path(canvas, path);
            else plutovg_canvas_clip(canvas);
            break;
        }
        top_dirty = true;
        set_paint(ctx, args[3]);
        plutovg_canvas_set_opacity(canvas, number(ctx, args[4]));
        plutovg_canvas_set_operator(canvas, (options & 2)
            ? PLUTOVG_OPERATOR_DST_OUT : PLUTOVG_OPERATOR_SRC_OVER);
        if (op == 0) {
            if (path) plutovg_canvas_fill_path(canvas, path);
            else plutovg_canvas_fill(canvas);
        } else {
            stroke_style(ctx, args, options);
            if (path) plutovg_canvas_stroke_path(canvas, path);
            else plutovg_canvas_stroke(canvas);
        }
        break;
    }
    case 2:
        plutovg_canvas_save(canvas);
        ++save_depth;
        break;
    case 3:
        if (save_depth) { plutovg_canvas_restore(canvas); --save_depth; }
        break;
    case 4:
        while (save_depth) { plutovg_canvas_restore(canvas); --save_depth; }
        if (unscoped_clip) {
            plutovg_canvas_t *reset = plutovg_canvas_create(surface);
            if (!reset) return JS_ThrowOutOfMemory(ctx);
            plutovg_canvas_destroy(canvas);
            canvas = raster_canvases[active_raster] = reset;
            unscoped_clip = false;
        } else plutovg_canvas_new_path(canvas);
        break;
    case 6: {
        if (argc < 2) return JS_ThrowTypeError(ctx, "missing clear color");
        // Change surfaces only at a full-screen clear with no retained clip.
        if (!save_depth && !unscoped_clip && active_raster != requested_raster) select_raster(requested_raster);
        plutovg_color_t background = color(ctx, args[1]);
        plutovg_surface_clear(surface, &background);
        top_dirty = true;
        break;
    }
    case 7: case 8: case 9:
        if (argc < (op == 9 ? 3 : 11)) return JS_ThrowTypeError(ctx, "invalid text arguments");
        return draw_text(ctx, op, args);
    case 10: {
        if (argc < 9) return JS_ThrowTypeError(ctx, "invalid rectangle arguments");
        if (!set_matrix(ctx, args[5])) return JS_EXCEPTION;
        const float x = number(ctx, args[1]), y = number(ctx, args[2]);
        const float width = number(ctx, args[3]), height = number(ctx, args[4]);
        const float opacity = number(ctx, args[7]);
        const bool erase = number(ctx, args[8]) == 2;
        uint32_t rgba;
        top_dirty = true;
        if (!save_depth && !unscoped_clip && !erase && JS_IsNumber(args[6]) && JS_ToUint32(ctx, &rgba, args[6]) == 0 &&
            fill_solid_rect(x, y, width, height, rgba, opacity)) break;
        set_paint(ctx, args[6]);
        plutovg_canvas_set_opacity(canvas, opacity);
        plutovg_canvas_set_operator(canvas, erase ? PLUTOVG_OPERATOR_DST_OUT : PLUTOVG_OPERATOR_SRC_OVER);
        plutovg_canvas_fill_rect(canvas, x, y, width, height);
        break;
    }
    case 11: {
        if (argc < 2) return JS_ThrowTypeError(ctx, "invalid color argument");
        const plutovg_color_t rgba = color(ctx, args[1]);
        const uint32_t packed = (uint32_t)roundf(rgba.r * 255) << 24 | (uint32_t)roundf(rgba.g * 255) << 16
            | (uint32_t)roundf(rgba.b * 255) << 8 | (uint32_t)roundf(rgba.a * 255);
        return JS_NewUint32(ctx, packed);
    }
    case 12:
        if (argc < 2) return JS_ThrowTypeError(ctx, "missing path commands");
        return retain_path(ctx, args[1]);
    case 13:
        if (argc < 2) return JS_ThrowTypeError(ctx, "missing gradient");
        return retain_paint(ctx, args[1]);
    case 14: {
        if (argc < 2) return JS_ThrowTypeError(ctx, "missing raster budget");
        int32_t index;
        if (JS_ToInt32(ctx, &index, args[1])) return JS_EXCEPTION;
        if (index < 0 || index >= RASTER_COUNT) return JS_ThrowRangeError(ctx, "invalid raster budget");
        requested_raster = (unsigned)index;
        break;
    }
    }
    return JS_UNDEFINED;
}
