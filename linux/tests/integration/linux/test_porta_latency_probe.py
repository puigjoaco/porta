#!/usr/bin/python3
"""Focused analysis regressions: frame identity, clock isolation, bad evidence."""
import argparse
import contextlib
import csv
import io
import json
from pathlib import Path
import re
import tempfile
import unittest

import porta_latency_probe as probe


class ClientDefaultsTest(unittest.TestCase):
    def test_defaults_do_not_force_codec_chroma_bitrate_or_decoder(self):
        args = argparse.Namespace(client_binary="porta", width=2880, height=1800, fps=120,
                                  codec="hevc", yuv444=True, bitrate=80000, client_defaults=True)
        command = probe.client_stream_command(args, "fixture")
        for flag in ("--video-codec", "--yuv444", "--no-yuv444", "--bitrate", "--video-decoder"):
            self.assertNotIn(flag, command)
        args.client_defaults = False
        explicit = probe.client_stream_command(args, "fixture")
        self.assertIn("--yuv444", explicit)
        self.assertEqual(explicit[explicit.index("--video-codec") + 1], "HEVC")
        self.assertEqual(explicit[explicit.index("--bitrate") + 1], "80000")


class AnalysisTest(unittest.TestCase):
    """Never let an unrelated encoded repeat or machine clock skew taint a result."""
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="porta-probe-analysis-")
        self.path = Path(self.temporary.name)
        (self.path / "host").mkdir()
        (self.path / "client").mkdir()
        params = dict(width=1280, height=720, fps=120, codec="hevc", events=1)
        (self.path / "parameters.json").write_text(json.dumps(params))
        (self.path / "client/client.log").write_text("Video stream is 1280x720x120 (format 0x100)\nRenderer 'EGL/GLES' with 'VAAPI' backend chosen\n")
        (self.path / "client/display.json").write_text(json.dumps({"outputs": [{"name": "Virtual-0", "currentModeId": "2", "modes": [{"id": "2", "refreshRate": 120}]}]}))
        row = dict(event=1, variant="keyboard", status="ok", send_us=1, send_return_us=2,
                   receive_us=5, enqueue_us=6, decode_us=7, render_start_us=8,
                   read_start_us=9, render_complete_us=10, swap_return_us=11,
                   frame=11, marker=0xc35a0001, read_us=1, swap_us=1)
        with (self.path / "client/events.csv").open("w", newline="") as f:
            writer = csv.DictWriter(f, fieldnames=row.keys())
            writer.writeheader()
            writer.writerow(row)
        (self.path / "host/scene.log").write_text("PROBE_INPUT event=1 variant=keyboard receive_ns=500\nPROBE_COMMIT event=1 receive_ns=500 commit_ns=800 commit_return_ns=801\n")
        lines = ["Created owned virtual output Virtual-Porta-1 1280x720@120 scale=1",
                 "HOST_LATENCY stage=captured origin_ns=1000 now_ns=1100 frame=0"]
        for frame, offset in ((11, 0), (12, 1000)):
            for stage, value in (("convert", 1200), ("encode", 1300), ("encoded", 1400), ("packetize", 1500), ("sent", 1600)):
                lines.append(f"HOST_LATENCY stage={stage} origin_ns=1000 now_ns={value+offset} frame={frame}")
        (self.path / "host/trace.log").write_text("\n".join(lines))

    def tearDown(self):
        self.temporary.cleanup()

    def summarize(self):
        with contextlib.redirect_stdout(io.StringIO()):
            return probe.summarize(self.path)

    def test_repeated_capture_origin_retains_observed_frame(self):
        self.summarize()
        with (self.path / "host-stages.csv").open() as f:
            row = next(csv.DictReader(f))
        self.assertEqual(row["frame"], "11")
        self.assertEqual(row["sent_ns"], "1600")
        self.assertEqual(row["convert_ns"], "1200")

    def test_host_epoch_does_not_affect_any_duration(self):
        before = self.summarize()
        for name in ("host/trace.log", "host/scene.log"):
            path = self.path / name
            path.write_text(re.sub(r"((?:origin|now|receive|commit|commit_return)_ns=)(\d+)",
                                   lambda m: m[1] + str(int(m[2]) + 10**15), path.read_text()))
        self.assertEqual(before, self.summarize())

    def test_wrong_rendered_sequence_is_rejected(self):
        path = self.path / "client/events.csv"
        path.write_text(path.read_text().replace(str(0xc35a0001), str(0xc35a0002)))
        with self.assertRaisesRegex(AssertionError, "Wrong rendered marker"):
            self.summarize()

    def test_codec_fallback_is_rejected(self):
        path = self.path / "client/client.log"
        path.write_text(path.read_text().replace("format 0x100", "format 0x1"))
        with self.assertRaisesRegex(AssertionError, "codec unavailable"):
            self.summarize()

    def test_requested_444_fallback_is_rejected(self):
        params = dict(width=1280, height=720, fps=120, codec="hevc", yuv444=True)
        log = (self.path / "client/client.log").read_text()
        with self.assertRaisesRegex(AssertionError, "codec unavailable"):
            probe.negotiated_format(log, params)
        self.assertEqual(probe.negotiated_format(log.replace("0x100", "0x400"), params), "0x400")

    def test_incomplete_trial_is_rejected(self):
        path = self.path / "parameters.json"
        data = json.loads(path.read_text())
        data["events"] = 2
        path.write_text(json.dumps(data))
        with self.assertRaisesRegex(AssertionError, "Incomplete event trial"):
            self.summarize()

    def test_host_software_fallback_is_rejected(self):
        path = self.path / "host/host.log"
        path.write_text("Creating encoder [h264_nvenc]\nCreating encoder [libx265]\n")
        with self.assertRaisesRegex(AssertionError, "final encoder was libx265"):
            probe.validate_encoder(self.path, dict(encoder="nvenc", codec="hevc"))
        path.write_text("Creating encoder [h264_nvenc]\nCreating encoder [hevc_nvenc]\n")
        probe.validate_encoder(self.path, dict(encoder="nvenc", codec="hevc"))

    def test_encode_and_payload_statistics_exclude_warmup(self):
        (self.path / "host/trace.log").write_text(
            "HOST_LATENCY stage=encode origin_ns=1 now_ns=1 frame=1\n"
            "HOST_LATENCY stage=encoded origin_ns=1 now_ns=999999 frame=1\n"
            "HOST_LATENCY stage=encode origin_ns=1 now_ns=11000000001 frame=2\n"
            "HOST_LATENCY stage=encoded origin_ns=1 now_ns=11001000001 frame=2\n")
        (self.path / "client/video-bytes.csv").write_text("1,1,999999\n11000001,2,123\n12000001,3,125000\n")
        data = probe.video_statistics(self.path)
        self.assertEqual(data["host_encode_ms"], dict(n=1, p50=1, p95=1, p99=1, mean=1))
        self.assertEqual(data["real_mbps"], 1)
        self.assertEqual(data["measured_seconds"], 1)

    def test_stale_host_origin_cannot_invalidate_or_distort_e2e(self):
        path = self.path / "host/trace.log"
        path.write_text(path.read_text().replace("origin_ns=1000", "origin_ns=700"))
        result = self.summarize()
        self.assertEqual(result["variants"]["keyboard"]["input_to_render"]["n"], 1)
        self.assertEqual(result["host"]["keyboard"]["dequeue_to_sent"]["n"], 0)
        self.assertEqual(result["host"]["keyboard"]["encode"]["n"], 1)
        self.assertEqual(result["unusable_host_origin_events"][0]["event"], 1)


if __name__ == "__main__":
    unittest.main()
