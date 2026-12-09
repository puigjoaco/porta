/**
 * @file porta_latency_scene.c
 * @brief Private Wayland SHM response scene with exact receive/commit milestones.
 * Build with wayland-scanner xdg-shell protocol and libwayland-client (see README).
 */
#define _GNU_SOURCE
#include "xdg-shell.h"

#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

struct buffer {
  struct wl_buffer *object;
  uint32_t *pixels;
  size_t bytes;
  bool busy;
};

struct output {
  struct wl_output *object;
  struct output *next;
};
static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *shell;
static struct wl_surface *surface;
static struct xdg_surface *xdg_surface;
static struct xdg_toplevel *toplevel;
static struct wl_callback *frame_callback;
static struct wl_keyboard *keyboard;
static struct wl_pointer *pointer;
static struct output *outputs;
static struct buffer buffers[3];
static int width = 1280, height = 720;
static bool configured, selected, armed, running = true;
static unsigned sequence;
static uint64_t received;
static double pointer_y;

#include "porta_quality_scene.h"

/** @brief Read the host's monotonic clock; never compared with a client epoch. */
static uint64_t now_ns(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t) t.tv_sec * 1000000000 + t.tv_nsec;
}

static void draw(void);

/** @brief Reuse SHM storage only once KWin has released it. */
static void released(void *data, struct wl_buffer *object) {
  (void) object;
  ((struct buffer *) data)->busy = false;
  if (!frame_callback) {
    draw();
  }
}
static const struct wl_buffer_listener buffer_listener = {.release = released};

/** @brief Reallocate a released buffer for the negotiated fullscreen size. */
static void allocate(struct buffer *b) {
  size_t bytes = (size_t) width * height * 4;
  if (b->bytes == bytes) {
    return;
  }
  if (b->object) {
    wl_buffer_destroy(b->object);
    munmap(b->pixels, b->bytes);
  }
  int fd = memfd_create("porta-private-probe", MFD_CLOEXEC);
  if (fd < 0 || ftruncate(fd, bytes) != 0) {
    abort();
  }
  b->pixels = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (b->pixels == MAP_FAILED) {
    abort();
  }
  // Pay full-buffer initialization only during warmup, not for each input.
  for (size_t i = 0; i < (size_t) width * height; ++i) {
    b->pixels[i] = 0xff202020;
  }
  struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, bytes);
  b->object = wl_shm_pool_create_buffer(pool, 0, width, height, width * 4, WL_SHM_FORMAT_XRGB8888);
  wl_buffer_add_listener(b->object, &buffer_listener, b);
  wl_shm_pool_destroy(pool);
  close(fd);
  b->bytes = bytes;
}

/** @brief Keep the source producing fresh frames at the compositor cadence. */
static void frame_done(void *data, struct wl_callback *callback, uint32_t time) {
  (void) data;
  (void) time;
  wl_callback_destroy(callback);
  frame_callback = NULL;
  draw();
}
static const struct wl_callback_listener frame_listener = {.done = frame_done};

/** @brief Paint the sequence marker and log the actual wl_surface.commit return. */
static void draw(void) {
  if (!configured || !selected) {
    return;
  }
  struct buffer *b = NULL;
  for (unsigned i = 0; i < 3; ++i) {
    if (!buffers[i].busy) {
      b = &buffers[i];
      break;
    }
  }
  if (!b) {
    return;
  }
  allocate(b);
  quality_draw(b->pixels);
  uint32_t marker = 0xc35a0000 | sequence;
  for (int y = height / 2 - 64; y < height / 2 + 64; ++y) {
    for (int bit = 0; bit < 32; ++bit) {
      uint32_t v = marker & (1u << (31 - bit)) ? 224 : 32;
      for (int x = bit * width / 32; x < (bit + 1) * width / 32; ++x) {
        b->pixels[(size_t) y * width + x] = 0xff000000 | v * 0x010101;
      }
    }
  }
  // Tiny moving corner ensures even unchanged marker frames are produced.
  uint32_t corner = (now_ns() / 1000000 % 255) << 16;
  for (int y = 0; y < 32; ++y) {
    for (int x = 0; x < 32; ++x) {
      b->pixels[y * width + x] = corner;
    }
  }
  b->busy = true;
  wl_surface_attach(surface, b->object, 0, 0);
  wl_surface_damage_buffer(surface, 0, 0, width, height);
  if (!frame_callback) {
    frame_callback = wl_surface_frame(surface);
    wl_callback_add_listener(frame_callback, &frame_listener, NULL);
  }
  uint64_t before = now_ns();
  wl_surface_commit(surface);
  uint64_t after = now_ns();
  if (received) {
    printf("PROBE_COMMIT event=%u receive_ns=%llu commit_ns=%llu commit_return_ns=%llu\n", sequence, (unsigned long long) received, (unsigned long long) before, (unsigned long long) after);
    received = 0;
  }
  wl_display_flush(display);
}

/** @brief Commit an input response immediately rather than waiting for a timer. */
static void flip(const char *variant) {
  received = now_ns();
  ++sequence;
  printf("PROBE_INPUT event=%u variant=%s receive_ns=%llu\n", sequence, variant, (unsigned long long) received);
  draw();
}

static void keymap(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t size) {
  (void) d;
  (void) k;
  (void) f;
  (void) size;
  close(fd);
}

static void key_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *v, struct wl_array *a) {
  (void) d;
  (void) k;
  (void) s;
  (void) v;
  (void) a;
}

static void key_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *v) {
  (void) d;
  (void) k;
  (void) s;
  (void) v;
}

static void key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t code, uint32_t state) {
  (void) d;
  (void) k;
  (void) s;
  (void) t;
  if (code == KEY_F8 && state == WL_KEYBOARD_KEY_STATE_PRESSED) {
    flip("keyboard");
  }
}

static void mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) {
  (void) d;
  (void) k;
  (void) s;
  (void) a;
  (void) b;
  (void) c;
  (void) g;
}

static void repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t t) {
  (void) d;
  (void) k;
  (void) r;
  (void) t;
}
static const struct wl_keyboard_listener key_listener = {keymap, key_enter, key_leave, key, mods, repeat};

static void pointer_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *v, wl_fixed_t x, wl_fixed_t y) {
  (void) d;
  (void) v;
  (void) x;
  pointer_y = wl_fixed_to_double(y);
  wl_pointer_set_cursor(p, s, NULL, 0, 0);
}

static void pointer_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *v) {
  (void) d;
  (void) p;
  (void) s;
  (void) v;
}

static void motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
  (void) d;
  (void) p;
  (void) t;
  (void) x;
  pointer_y = wl_fixed_to_double(y);
  if (armed && pointer_y > height * .6) {
    flip("move");
  }
}

static void button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t code, uint32_t state) {
  (void) d;
  (void) p;
  (void) s;
  (void) t;
  if (code != BTN_LEFT || state != WL_POINTER_BUTTON_STATE_PRESSED) {
    return;
  }
  if (!armed && pointer_y < height * .6) {
    armed = true;
    puts("PROBE_READY focus_click");
    return;
  }
  flip("click");
}

static void axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
  (void) d;
  (void) p;
  (void) t;
  (void) a;
  (void) v;
}
static const struct wl_pointer_listener pointer_listener = {
  .enter = pointer_enter,
  .leave = pointer_leave,
  .motion = motion,
  .button = button,
  .axis = axis
};

static void seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
  (void) d;
  if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) {
    keyboard = wl_seat_get_keyboard(seat);
    wl_keyboard_add_listener(keyboard, &key_listener, NULL);
  }
  if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
    pointer = wl_seat_get_pointer(seat);
    wl_pointer_add_listener(pointer, &pointer_listener, NULL);
  }
}

static void seat_name(void *d, struct wl_seat *s, const char *n) {
  (void) d;
  (void) s;
  (void) n;
}
static const struct wl_seat_listener seat_listener = {seat_caps, seat_name};

static void ping(void *d, struct xdg_wm_base *base, uint32_t serial) {
  (void) d;
  xdg_wm_base_pong(base, serial);
}
static const struct xdg_wm_base_listener shell_listener = {.ping = ping};

static void configured_surface(void *d, struct xdg_surface *s, uint32_t serial) {
  (void) d;
  xdg_surface_ack_configure(s, serial);
  configured = true;
  draw();
}
static const struct xdg_surface_listener surface_listener = {.configure = configured_surface};

static void configured_top(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states) {
  (void) d;
  (void) t;
  (void) states;
  if (w > 0 && h > 0) {
    width = w;
    height = h;
  }
}

static void close_top(void *d, struct xdg_toplevel *t) {
  (void) d;
  (void) t;
  running = false;
}
static const struct xdg_toplevel_listener top_listener = {.configure = configured_top, .close = close_top};

static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t sp, const char *m, const char *n, int32_t tr) {
  (void) d;
  (void) o;
  (void) x;
  (void) y;
  (void) w;
  (void) h;
  (void) sp;
  (void) m;
  (void) n;
  (void) tr;
}

static void output_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r) {
  (void) d;
  (void) o;
  (void) f;
  (void) w;
  (void) h;
  (void) r;
}

static void output_done(void *d, struct wl_output *o) {
  (void) d;
  (void) o;
}

static void output_scale(void *d, struct wl_output *o, int32_t s) {
  (void) d;
  (void) o;
  (void) s;
}

static void output_name(void *d, struct wl_output *o, const char *name) {
  (void) d;
  if (strncmp(name, "Virtual-Porta-", 14) == 0 && toplevel) {
    selected = true;
    xdg_toplevel_set_fullscreen(toplevel, o);
    wl_surface_commit(surface);
    printf("SCENE screen=%s\n", name);
  }
}

static void output_description(void *d, struct wl_output *o, const char *s) {
  (void) d;
  (void) o;
  (void) s;
}
static const struct wl_output_listener output_listener = {output_geometry, output_mode, output_done, output_scale, output_name, output_description};

static void global(void *d, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
  (void) d;
  if (!strcmp(interface, "wl_compositor")) {
    compositor = wl_registry_bind(registry, name, &wl_compositor_interface, 4);
  } else if (!strcmp(interface, "wl_shm")) {
    shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
  } else if (!strcmp(interface, "xdg_wm_base")) {
    shell = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
    xdg_wm_base_add_listener(shell, &shell_listener, NULL);
  } else if (!strcmp(interface, "wl_seat")) {
    struct wl_seat *seat = wl_registry_bind(registry, name, &wl_seat_interface, 4);
    wl_seat_add_listener(seat, &seat_listener, NULL);
  } else if (!strcmp(interface, "wl_output") && version >= 4) {
    struct output *o = calloc(1, sizeof(*o));
    o->object = wl_registry_bind(registry, name, &wl_output_interface, 4);
    o->next = outputs;
    outputs = o;
    wl_output_add_listener(o->object, &output_listener, o);
  }
}

static void removed(void *d, struct wl_registry *r, uint32_t n) {
  (void) d;
  (void) r;
  (void) n;
}
static const struct wl_registry_listener registry_listener = {global, removed};

/** @brief Run exclusively on the Wayland display inherited from the harness. */
int main(void) {
  setvbuf(stdout, NULL, _IOLBF, 0);
  puts("SCENE version=2 marker_only=1");
  quality_init();
  if (quality_source) puts("QUALITY_SCENE version=1 motion=continuous");
  const char *runtime = getenv("XDG_RUNTIME_DIR");
  if (!runtime || !strstr(runtime, "/porta-probe-")) {
    return 2;
  }
  display = wl_display_connect(NULL);
  if (!display) {
    return 2;
  }
  wl_registry_add_listener(wl_display_get_registry(display), &registry_listener, NULL);
  wl_display_roundtrip(display);
  if (!compositor || !shell || !shm) {
    return 2;
  }
  surface = wl_compositor_create_surface(compositor);
  xdg_surface = xdg_wm_base_get_xdg_surface(shell, surface);
  xdg_surface_add_listener(xdg_surface, &surface_listener, NULL);
  toplevel = xdg_surface_get_toplevel(xdg_surface);
  xdg_toplevel_set_title(toplevel, "Porta private latency probe");
  xdg_toplevel_set_app_id(toplevel, "app.porta.latency-probe");
  xdg_toplevel_add_listener(toplevel, &top_listener, NULL);
  wl_surface_commit(surface);
  while (running && wl_display_dispatch(display) >= 0) {}
  wl_display_disconnect(display);
  free(quality_source);
  return 0;
}
