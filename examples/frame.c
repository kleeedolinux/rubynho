/* Precompile a scene once, then run it in a fresh state with a bounded
 * per-frame budget. Only the present callback can change the display. */
#include "rubynho.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char scene[] =
    "class Sprite\n"
    "  attr_reader :x, :y\n"
    "  def initialize; @x=0; @y=0; end\n"
    "  def move(dx, dy); @x+=dx; @y+=dy; end\n"
    "end\n"
    "class Scene\n"
    "  def initialize; @sprite=Sprite.new; end\n"
    "  def frame(display)\n"
    "    sprite=@sprite; i=0\n"
    "    while i<128; sprite.move(1,2); i+=1; end\n"
    "    present(display, sprite.x, sprite.y)\n"
    "  end\n"
    "end\n"
    "Scene.new";

typedef struct { unsigned char data[4096]; size_t used; } Image;

static bool save(void *context, const void *data, size_t n)
{
    Image *image = context;
    if (n > sizeof image->data - image->used) return false;
    if (n) memcpy(image->data + image->used, data, n);
    image->used += n;
    return true;
}

static bool compile_scene(Image *image)
{
    rn_State *L = rn_open();
    if (!L) return false;
    bool ok = rn_loadbuffer(L, scene, sizeof scene - 1, "scene.rb") == RN_OK &&
              rn_dump(L, -1, save, image);
    if (!ok) fprintf(stderr, "%s\n", rn_lasterror(L));
    rn_close(L);
    return ok;
}

typedef struct { int64_t x, y; unsigned *released; } Display;
static void release_display(void *data, size_t size)
{
    Display *display = data;
    if (size == sizeof *display && display->released) ++*display->released;
}
static const rn_UserType display_type = {"Display", release_display};

static int present(rn_State *L)
{
    void *data;
    int64_t x, y;
    if (rn_gettop(L) != 3) return rn_error(L, "present expects a display and two coordinates");
    if (!rn_checkuserdata(L, 1, &display_type, &data) ||
        !rn_checkinteger(L, 2, &x) || !rn_checkinteger(L, 3, &y)) return -1;
    if (rn_userdatasize(L, 1) != sizeof(Display)) return rn_error(L, "bad display size");
    if (x < 0 || x > 32767 || y < 0 || y > 32767) return rn_error(L, "out of bounds");
    Display *display = data;
    display->x = x;
    display->y = y;
    return 0;
}

int main(void)
{
    Image image = {0};
    if (!compile_scene(&image)) return 1;

    rn_Config cfg = rn_default_config();
    cfg.memory_limit = 512 * 1024;
    cfg.instruction_limit = 10000;
    cfg.gc_step = 32;
    rn_State *L = rn_newstate(&cfg);
    if (!L) return 1;

    unsigned released = 0;
    /* Keep the display in slot 1, the scene in slot 2 and :frame in slot 3. */
    Display *display = rn_newuserdata(L, sizeof *display, &display_type);
    if (display) *display = (Display){.released = &released};
    bool ok = display && rn_register(L, "present", present) &&
              rn_loadbytecode(L, image.data, image.used) == RN_OK &&
              rn_pcall(L, 0) == RN_OK && rn_pushsymbol(L, "frame");
    for (int i = 1; ok && i <= 120; ++i) {
        ok = rn_pushvalue(L, 2) && rn_pushvalue(L, 1) &&
             rn_callmethodat(L, 3, 1) == RN_OK && rn_pop(L, 1) &&
             rn_gettop(L) == 3 && display->x == i * 128 && display->y == i * 256;
        if (ok) (void)rn_gcstep(L, 128);
    }
    if (ok) printf("frame 120, x=%" PRId64 ", y=%" PRId64 "\n", display->x, display->y);
    else fprintf(stderr, "frame failed (%s)\n", rn_lasterror(L));
    rn_close(L);
    return ok && released == 1 ? 0 : 1;
}
