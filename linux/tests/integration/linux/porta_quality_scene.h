/**
 * @file porta_quality_scene.h
 * @brief Deterministic desktop motion for the opt-in integration quality experiment.
 * Raw input: ASCII "width height\n", then width*height native XRGB8888 pixels.
 * Reconstruct any submitted frame with porta_quality_probe.py reference.
 */
static uint32_t *quality_source;  ///< Native XRGB8888 reference texture.
static int quality_width, quality_height;  ///< Reference texture dimensions.
static unsigned quality_frame;  ///< Visual ID of the submitted source frame.

/** @brief Load only the explicitly opted-in private desktop texture. */
static void quality_init(void) {
  const char *path = getenv("PORTA_QUALITY_SOURCE");
  if (!path) {
    return;
  }
  FILE *file = fopen(path, "rb");
  if (!file || fscanf(file, "%d %d", &quality_width, &quality_height) != 2 ||
      quality_width < 1280 || quality_width > 7680 || quality_height < 720 || quality_height > 4320 ||
      fgetc(file) != '\n') {
    exit(3);
  }
  size_t count = (size_t) quality_width * quality_height;
  quality_source = malloc(count * 4);
  if (!quality_source || fread(quality_source, 4, count, file) != count) {
    exit(3);
  }
  fclose(file);
}

/**
 * @brief Reconstruct motion deterministically and paint the independent frame ID.
 * @param pixels Released Wayland SHM buffer at the current fullscreen dimensions.
 */
static void quality_draw(uint32_t *pixels) {
  if (!quality_source || width != quality_width || height != quality_height) {
    return;
  }
  ++quality_frame;
  memcpy(pixels, quality_source, (size_t) width * height * 4);
  // Scroll the document in the upper-right pane at two pixels per frame.
  int x = width / 2 + 16, y = 104, w = width / 2 - 32, h = height / 2 - 192;
  for (int row = 0; row < h; ++row) {
    memcpy(pixels + (size_t) (y + row) * width + x, quality_source + (size_t) (y + (row + quality_frame * 2) % h) * width + x, w * 4);
  }
  // Move a text window across the lower-left pane.
  int ww = width / 3 < 640 ? width / 3 : 640;
  int wh = height / 3 < 360 ? height / 3 : 360;
  // The window drops up to 31 rows; keep its last row inside a 720-row image.
  if (wh > height - height / 2 - 127) {
    wh = height - height / 2 - 127;
  }
  int wx = 32 + quality_frame * 3 % (width / 2 - ww - 64);
  int wy = height / 2 + 96 + quality_frame % 32;
  for (int row = height / 2 + 80; row < height; ++row) {
    for (int col = 0; col < width / 2; ++col) {
      pixels[(size_t) row * width + col] = 0xff171c25;
    }
  }
  for (int row = 0; row < wh; ++row) {
    memcpy(pixels + (size_t) (wy + row) * width + wx, quality_source + (size_t) (104 + row) * width + 32, ww * 4);
  }
  // Pan a natural photograph continuously in the lower-right video pane.
  x = width / 2 + 16;
  y = height / 2 + 80;
  w = width / 2 - 32;
  h = height - y - 16;
  int shift = quality_frame * 3 % w;
  for (int row = 0; row < h; ++row) {
    uint32_t *out = pixels + (size_t) (y + row) * width + x;
    const uint32_t *in = quality_source + (size_t) (y + (row + quality_frame) % h) * width + x;
    memcpy(out, in + shift, (w - shift) * 4);
    memcpy(out + w - shift, in, shift * 4);
  }
  // An independent visual frame ID lets the client identify the exact source.
  uint32_t marker = 0x51a00000 | quality_frame;
  for (int row = 48; row < 80; ++row) {
    for (int bit = 0; bit < 32; ++bit) {
      uint32_t v = marker & (1u << (31 - bit)) ? 224 : 32;
      for (int col = bit * width / 32; col < (bit + 1) * width / 32; ++col) {
        pixels[(size_t) row * width + col] = 0xff000000 | v * 0x010101;
      }
    }
  }
}
