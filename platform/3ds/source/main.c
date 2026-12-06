#include <3ds.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "quickjs.h"
#include "quickjs_points.h"
#include "physics.h"
#include "renderer.h"

#define SAVE_DIRECTORY "sdmc:/3ds/n-gon"
#define SAVE_FILE SAVE_DIRECTORY "/save.json"
#define TEMP_SAVE SAVE_DIRECTORY "/save.tmp"
#define CHECKPOINT_FILE SAVE_DIRECTORY "/checkpoint.json"
#define TEMP_CHECKPOINT SAVE_DIRECTORY "/checkpoint.tmp"
#define LOCAL_LEVEL_FILE SAVE_DIRECTORY "/level.json"
#define SCRIPT_LIMIT (12 * 1024 * 1024)
#define SAVE_LIMIT (2 * 1024 * 1024)

u32 __stacksize__ = 1024 * 1024;
static u64 clock_start;

static char *read_file(const char *path, size_t limit, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    char *contents = NULL;
    if (fseek(file, 0, SEEK_END) == 0) {
        long end = ftell(file);
        if (end >= 0 && (unsigned long)end <= limit && fseek(file, 0, SEEK_SET) == 0) {
            contents = malloc((size_t)end + 1);
            if (contents && fread(contents, 1, (size_t)end, file) == (size_t)end) {
                *length = (size_t)end;
                contents[*length] = '\0';
            } else {
                free(contents);
                contents = NULL;
            }
        }
    }
    fclose(file);
    return contents;
}

static JSValue run_script(JSContext *ctx, const char *filename)
{
    char path[256];
    int count = snprintf(path, sizeof(path), "romfs:/%s", filename);
    if (count < 0 || (size_t)count >= sizeof(path)) return JS_ThrowRangeError(ctx, "script name too long");
    size_t length;
    char *contents = read_file(path, SCRIPT_LIMIT, &length);
    if (!contents) return JS_ThrowReferenceError(ctx, "could not read %s", filename);
    JSValue result = JS_Eval(ctx, contents, length, filename, JS_EVAL_TYPE_GLOBAL);
    free(contents);
    return result;
}

static JSValue load_script(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (!argc) return JS_ThrowTypeError(ctx, "missing script path");
    const char *filename = JS_ToCString(ctx, args[0]);
    if (!filename) return JS_EXCEPTION;
    bool from_romfs = (!strncmp(filename, "js/", 3) || !strncmp(filename, "lib/", 4))
        && !strstr(filename, "..") && !strchr(filename, ':') && !strchr(filename, '\\');
    JSValue result = from_romfs ? run_script(ctx, filename)
        : JS_ThrowReferenceError(ctx, "script is outside the game's ROMFS: %s", filename);
    JS_FreeCString(ctx, filename);
    return result;
}

static JSValue clock_ms(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self; (void)argc; (void)args;
    return JS_NewFloat64(ctx, (double)(svcGetSystemTick() - clock_start) * (1000.0 / SYSCLOCK_ARM11));
}

static JSValue read_storage(JSContext *ctx, const char *path)
{
    size_t length;
    char *contents = read_file(path, SAVE_LIMIT, &length);
    if (!contents) return JS_NULL;
    JSValue value = JS_NewStringLen(ctx, contents, length);
    free(contents);
    return value;
}

static bool write_storage_file(const char *data, size_t length, const char *path, const char *temp_path)
{
    if (length > SAVE_LIMIT) return false;
    mkdir("sdmc:/3ds", 0777);
    mkdir(SAVE_DIRECTORY, 0777);
    FILE *file = fopen(temp_path, "wb");
    bool ok = false;
    if (file) {
        ok = fwrite(data, 1, length, file) == length;
        if (fclose(file) != 0) ok = false;
        if (ok) ok = rename(temp_path, path) == 0;
        if (!ok) remove(temp_path);
    }
    return ok;
}

static JSValue read_saves(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args, int checkpoint)
{
    (void)self; (void)argc; (void)args;
    return read_storage(ctx, checkpoint ? CHECKPOINT_FILE : SAVE_FILE);
}

static JSValue read_level(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self; (void)argc; (void)args;
    return read_storage(ctx, LOCAL_LEVEL_FILE);
}

static JSValue write_saves(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args, int checkpoint)
{
    (void)self;
    if (!argc) return JS_FALSE;
    size_t length;
    const char *data = JS_ToCStringLen(ctx, &length, args[0]);
    if (!data) return JS_EXCEPTION;
    const bool ok = write_storage_file(data, length, checkpoint ? CHECKPOINT_FILE : SAVE_FILE,
        checkpoint ? TEMP_CHECKPOINT : TEMP_SAVE);
    JS_FreeCString(ctx, data);
    return JS_NewBool(ctx, ok);
}

typedef struct {
    size_t length;
    char data[];
} SaveJob;

static Thread save_thread;

static void save_worker(void *data)
{
    SaveJob *job = data;
    const bool ok = write_storage_file(job->data, job->length, SAVE_FILE, TEMP_SAVE);
    free(job);
    threadExit(ok ? 1 : -1);
}

static int finish_background_save(bool wait)
{
    if (!save_thread) return 1;
    // A polling timeout is a nonzero status even when R_FAILED is false.
    if (threadJoin(save_thread, wait ? U64_MAX : 0) != 0) return 0;
    const int result = threadGetExitCode(save_thread);
    threadFree(save_thread);
    save_thread = NULL;
    return result;
}

static JSValue poll_save(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    return JS_NewInt32(ctx, finish_background_save(argc && JS_ToBool(ctx, args[0])));
}

static JSValue queue_save(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (!argc || save_thread) return JS_FALSE;
    size_t length;
    const char *data = JS_ToCStringLen(ctx, &length, args[0]);
    if (!data) return JS_EXCEPTION;
    SaveJob *job = length <= SAVE_LIMIT ? malloc(sizeof(*job) + length) : NULL;
    if (job) {
        job->length = length;
        memcpy(job->data, data, length);
    }
    JS_FreeCString(ctx, data);
    if (!job) return JS_FALSE;
    s32 priority = 0x30;
    svcGetThreadPriority(&priority, CUR_THREAD_HANDLE);
    if (priority < 0x3f) ++priority;
    save_thread = threadCreate(save_worker, job, 32 * 1024, priority, 0, false);
    if (!save_thread) free(job);
    return JS_NewBool(ctx, save_thread != NULL);
}

static JSValue input_text(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc < 2) return JS_NULL;
    const char *hint = JS_ToCString(ctx, args[0]);
    const char *initial = JS_ToCString(ctx, args[1]);
    SwkbdButton result = SWKBD_BUTTON_NONE;
    char text[257] = {0};
    if (hint && initial) {
        SwkbdState keyboard;
        swkbdInit(&keyboard, SWKBD_TYPE_NORMAL, 2, 64);
        swkbdSetHintText(&keyboard, hint);
        swkbdSetInitialText(&keyboard, initial);
        result = swkbdInputText(&keyboard, text, sizeof(text));
    }
    JS_FreeCString(ctx, hint);
    JS_FreeCString(ctx, initial);
    return result == SWKBD_BUTTON_CONFIRM ? JS_NewString(ctx, text) : JS_NULL;
}

static JSValue show_hud(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc) {
        const char *text = JS_ToCString(ctx, args[0]);
        if (!text) return JS_EXCEPTION;
        renderer_set_hud(text);
        JS_FreeCString(ctx, text);
    }
    return JS_UNDEFINED;
}

static void print_value(JSContext *ctx, JSValueConst value)
{
    const char *text = JS_ToCString(ctx, value);
    if (text) {
        printf("%s\n", text);
        JS_FreeCString(ctx, text);
    }
}

static JSValue quiet_log(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)ctx; (void)self; (void)argc; (void)args;
    return JS_UNDEFINED;
}

static JSValue log_error(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self;
    if (argc) print_value(ctx, args[0]);
    return JS_UNDEFINED;
}

static bool report_result(JSContext *ctx, JSValue value)
{
    bool success = !JS_IsException(value);
    if (!success) {
        JSValue error = JS_GetException(ctx);
        JSValue stack = JS_GetPropertyStr(ctx, error, "stack");
        consoleClear();
        print_value(ctx, error);
        if (JS_IsString(stack)) print_value(ctx, stack);
        JS_FreeValue(ctx, stack);
        JS_FreeValue(ctx, error);
    }
    JS_FreeValue(ctx, value);
    return success;
}

static bool run_jobs(JSRuntime *runtime)
{
    JSContext *ctx;
    int result;
    while ((result = JS_ExecutePendingJob(runtime, &ctx)) > 0) {}
    return result >= 0 || report_result(ctx, JS_EXCEPTION);
}

static void add_function(JSContext *ctx, JSValueConst object, const char *name,
    JSCFunction *function, int parameters)
{
    JS_SetPropertyStr(ctx, object, name, JS_NewCFunction(ctx, function, name, parameters));
}

static JSValue cpu_status(JSContext *ctx, JSValueConst self, int argc, JSValueConst *args)
{
    (void)self; (void)argc; (void)args;
    // Luma's read-only New 3DS clock and cache queries. Stock firmware and
    // emulators may return no information for these selectors.
    s64 mhz = 0, cache = 0;
    if (R_FAILED(svcGetSystemInfo(&mhz, 0x10001, 0)) || (mhz != 268 && mhz != 536 && mhz != 804)) {
        return JS_UNDEFINED;
    }
    char status[40];
    if (R_SUCCEEDED(svcGetSystemInfo(&cache, 0x10001, 2))) {
        snprintf(status, sizeof(status), "CPU %ld MHz   L2 cache %s", (long)mhz, cache ? "on" : "off");
    } else snprintf(status, sizeof(status), "CPU %ld MHz", (long)mhz);
    return JS_NewString(ctx, status);
}

static bool setup_game(JSContext *ctx, JSValueConst global)
{
    physics_install(ctx, global);
    add_function(ctx, global, "__clock", clock_ms, 0);
    add_function(ctx, global, "__cpuStatus", cpu_status, 0);
    add_function(ctx, global, "__loadScript", load_script, 1);
    JS_SetPropertyStr(ctx, global, "__readSave", JS_NewCFunctionMagic(ctx, read_saves, "__readSave", 0, JS_CFUNC_generic_magic, 0));
    JS_SetPropertyStr(ctx, global, "__writeSave", JS_NewCFunctionMagic(ctx, write_saves, "__writeSave", 1, JS_CFUNC_generic_magic, 0));
    add_function(ctx, global, "__queueSave", queue_save, 1);
    add_function(ctx, global, "__pollSave", poll_save, 1);
    JS_SetPropertyStr(ctx, global, "__readCheckpoint", JS_NewCFunctionMagic(ctx, read_saves, "__readCheckpoint", 0, JS_CFUNC_generic_magic, 1));
    JS_SetPropertyStr(ctx, global, "__writeCheckpoint", JS_NewCFunctionMagic(ctx, write_saves, "__writeCheckpoint", 1, JS_CFUNC_generic_magic, 1));
    add_function(ctx, global, "__readLocalLevel", read_level, 0);
    add_function(ctx, global, "__inputText", input_text, 2);
    add_function(ctx, global, "__drawing", renderer_draw, 0);
    add_function(ctx, global, "__hud", show_hud, 1);
    JSValue console = JS_NewObject(ctx);
    add_function(ctx, console, "log", quiet_log, 1);
    add_function(ctx, console, "info", quiet_log, 1);
    add_function(ctx, console, "warn", quiet_log, 1);
    add_function(ctx, console, "error", log_error, 1);
    JS_SetPropertyStr(ctx, global, "console", console);

    const char *scripts[] = {"runtime/browser.js", "runtime/canvas.js", "runtime/physics.js",
        "runtime/menu.js", "runtime/game.js"};
    for (unsigned i = 0; i < sizeof(scripts) / sizeof(scripts[0]); ++i) {
        if (!report_result(ctx, run_script(ctx, scripts[i]))) return false;
    }

    size_t length;
    char *html = read_file("romfs:/index.html", SCRIPT_LIMIT, &length);
    if (!html) { puts("Could not open index.html in ROMFS."); return false; }
    JSValue arg = JS_NewStringLen(ctx, html, length);
    free(html);
    JSValue boot = JS_GetPropertyStr(ctx, global, "bootGame");
    bool success = report_result(ctx, JS_Call(ctx, boot, JS_UNDEFINED, 1, &arg));
    JS_FreeValue(ctx, boot);
    JS_FreeValue(ctx, arg);
    return success;
}

static unsigned game_buttons(u32 hardware)
{
    static const u32 keys[] = {KEY_A, KEY_B, KEY_X, KEY_Y, KEY_START, KEY_SELECT, KEY_L,
        KEY_R, KEY_ZL, KEY_ZR, KEY_DUP, KEY_DDOWN, KEY_DLEFT, KEY_DRIGHT};
    unsigned result = 0;
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        if (hardware & keys[i]) result |= 1u << i;
    }
    return result;
}

int main(void)
{
    gfxInit(GSP_RGB565_OES, GSP_RGB565_OES, false);
    consoleInit(GFX_BOTTOM, NULL);
    clock_start = svcGetSystemTick();
    bool new_model = false;
    APT_CheckNew3DS(&new_model);
    if (!new_model && R_SUCCEEDED(ptmSysmInit())) {
        PTMSYSM_CheckNew3DS(&new_model);
        ptmSysmExit();
    }
    if (new_model) osSetSpeedupEnable(true);
    bool extended_input = new_model && R_SUCCEEDED(irrstInit());
    bool romfs_ready = R_SUCCEEDED(romfsInit());
    bool graphics_ready = romfs_ready && renderer_init("romfs:/Abel-Regular.ttf");
    JSRuntime *runtime = graphics_ready ? JS_NewRuntime() : NULL;
    if (runtime) {
        JS_SetMaxStackSize(runtime, 768 * 1024);
        JS_SetMemoryLimit(runtime, 56 * 1024 * 1024);
    }
    JSContext *ctx = runtime ? JS_NewContext(runtime) : NULL;
    JSValue global = ctx ? JS_GetGlobalObject(ctx) : JS_UNDEFINED;
    puts("Loading n-gon...");
    if (!romfs_ready) puts("Could not mount game ROMFS.");
    else if (!graphics_ready) puts("Could not initialize the 2D renderer and font.");
    else if (!ctx) puts("Could not initialize QuickJS.");
    bool playing = ctx && setup_game(ctx, global) && run_jobs(runtime);
    JSValue frame = playing ? JS_GetPropertyStr(ctx, global, "gameFrame") : JS_UNDEFINED;
    if (!playing) puts("START + SELECT to exit.");

    const u32 exit_keys = KEY_START | KEY_SELECT;
    bool show_console = true;
    bool presented = false;
    const size_t collection_growth = 1536 * 1024;
    size_t gc_threshold = runtime ? JS_GetGCThreshold(runtime) : 0;
    size_t soft_gc_limit = runtime ? ngon_quickjs_heap_size(runtime) + collection_growth : 0;
    while (aptMainLoop()) {
        const u64 work_begin = svcGetSystemTick();
        hidScanInput();
        u32 held = hidKeysHeld();
        u32 pressed = hidKeysDown();
        if ((held & exit_keys) == exit_keys) break;
        if (playing) {
            circlePosition circle = {0}, stick = {0};
            touchPosition touch = {0};
            hidCircleRead(&circle);
            if (extended_input) hidCstickRead(&stick);
            if (pressed & KEY_TOUCH) hidTouchRead(&touch);
            JSValue args[] = {JS_NewInt32(ctx, game_buttons(held)),
                JS_NewInt32(ctx, game_buttons(pressed)), JS_NewInt32(ctx, circle.dx),
                JS_NewInt32(ctx, circle.dy), JS_NewInt32(ctx, stick.dx), JS_NewInt32(ctx, stick.dy),
                JS_NewInt32(ctx, pressed & KEY_TOUCH ? touch.py : -1), JS_NewBool(ctx, presented)};
            playing = report_result(ctx, JS_Call(ctx, frame, JS_UNDEFINED, 8, args)) && run_jobs(runtime);
            if (!playing) { puts("START + SELECT to exit."); show_console = true; }
        }
        uint16_t *top = (uint16_t *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL);
        // Submit a new buffer as soon as GSP has consumed the previous one.
        // The simulation controls draw cadence even if a late draw finishes
        // shortly after its predecessor was submitted.
        presented = graphics_ready && !gspIsPresentPending(GFX_TOP) && renderer_copy_to_screen(top);
        if (presented) {
            GSPGPU_FlushDataCache(top, GAME_WIDTH * GAME_HEIGHT * sizeof(*top));
            gfxScreenSwapBuffers(GFX_TOP, false);
        }
        uint16_t *bottom = (uint16_t *)gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        if ((playing && renderer_copy_hud(bottom)) || show_console) {
            GSPGPU_FlushDataCache(bottom, HUD_WIDTH * GAME_HEIGHT * sizeof(*bottom));
            show_console = false;
        }
        if (playing) {
            const size_t heap = ngon_quickjs_heap_size(runtime);
            const size_t threshold = JS_GetGCThreshold(runtime);
            if (threshold != gc_threshold) {
                gc_threshold = threshold;
                soft_gc_limit = heap + collection_growth;
            }
            // Collect after handing off a frame so the renderer does not wait
            // on collection. QuickJS keeps its automatic threshold as a fallback.
            if (presented && heap >= soft_gc_limit && (heap - soft_gc_limit >= collection_growth / 2 ||
                svcGetSystemTick() - work_begin < SYSCLOCK_ARM11 * 24ull / 1000)) {
                JS_RunGC(runtime);
                const size_t live = ngon_quickjs_heap_size(runtime);
                soft_gc_limit = live + collection_growth;
                gc_threshold = live + (live >> 1);
                JS_SetGCThreshold(runtime, gc_threshold);
            }
        }
        // Consume a VBlank that occurred during a long simulation frame.
        // Forcing a fresh VBlank here would add another display interval.
        gspWaitForEvent(GSPGPU_EVENT_VBlank0, false);
    }

    if (ctx) {
        JSValue flush = JS_GetPropertyStr(ctx, global, "flushSave");
        if (JS_IsFunction(ctx, flush)) report_result(ctx, JS_Call(ctx, flush, JS_UNDEFINED, 0, NULL));
        JS_FreeValue(ctx, flush);
        JS_FreeValue(ctx, frame);
        JS_FreeValue(ctx, global);
        physics_destroy(ctx);
        JS_FreeContext(ctx);
    }
    if (runtime) JS_FreeRuntime(runtime);
    finish_background_save(true);
    renderer_destroy();
    if (romfs_ready) romfsExit();
    if (extended_input) irrstExit();
    gfxExit();
    return 0;
}
