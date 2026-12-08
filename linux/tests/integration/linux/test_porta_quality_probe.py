#!/usr/bin/env python3
"""Ensure the metrics compare the exact deterministic host pixels."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

import numpy as np
import porta_quality_probe as quality


class SourceTest(unittest.TestCase):
    def test_c_motion_and_python_reference_match(self):
        here = Path(__file__).resolve().parent
        with tempfile.TemporaryDirectory(prefix="porta-quality-reference-") as temporary:
            path = Path(temporary)
            driver = path / "driver.c"
            driver.write_text('''#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int width,height;
#include "porta_quality_scene.h"
int main(int argc, char **argv) {
  if(argc!=5)return 2;
  width=atoi(argv[3]);height=atoi(argv[4]);
  quality_init();
  quality_frame=strtoul(argv[1],NULL,10)-1;
  uint32_t *pixels=malloc((size_t)width*height*4);
  quality_draw(pixels);
  FILE *out=fopen(argv[2],"wb");
  fwrite(pixels,4,(size_t)width*height,out);fclose(out);
  free(pixels);free(quality_source);return 0;
}
''')
            subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsanitize=address", "-I", str(here), str(driver), "-o", str(path / "driver")], check=True)
            rng = np.random.default_rng(1234)
            # 1280x720 is the smallest accepted size: the moving window must stay inside it.
            for width, height in ((1920, 1080), (1280, 720)):
                pixels = rng.integers(0, 256, (height, width, 4), dtype=np.uint8)
                pixels[:, :, 3] = 255
                source = path / "source.bgra"
                source.write_bytes(f"{width} {height}\n".encode() + pixels.tobytes())
                rgb = quality.load_source(source)
                for frame in (1, 31, 120, 65535):
                    with self.subTest(width=width, frame=frame):
                        subprocess.run([str(path / "driver"), str(frame), str(path / "out.bgra"), str(width), str(height)],
                                       env={**os.environ, "PORTA_QUALITY_SOURCE": str(source)}, check=True)
                        actual = np.frombuffer((path / "out.bgra").read_bytes(), dtype=np.uint8).reshape(height, width, 4)[:, :, [2, 1, 0]]
                        self.assertEqual(quality.identify(actual), frame)
                        expected = quality.reference(rgb, frame)
                        actual[48:80] = expected[48:80]  # independent quality ID band
                        np.testing.assert_array_equal(actual, expected)

    def test_missing_visual_id_is_rejected(self):
        with self.assertRaisesRegex(ValueError, "No exact quality frame marker"):
            quality.identify(np.zeros((1080, 1920, 3), dtype=np.uint8))


if __name__ == "__main__":
    unittest.main()
