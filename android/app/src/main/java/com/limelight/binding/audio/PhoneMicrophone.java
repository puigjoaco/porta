package com.limelight.binding.audio;

import android.annotation.SuppressLint;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.media.audiofx.AcousticEchoCanceler;
import android.media.audiofx.NoiseSuppressor;
import android.os.Build;
import android.os.Process;

import java.io.IOException;
import java.util.Collections;
import java.util.function.IntSupplier;
import com.limelight.nvstream.jni.MoonBridge;
import java.util.function.Consumer;

/** Session-owned phone microphone. Join capture before the native connection is stopped. */
public final class PhoneMicrophone {
    private final IntSupplier protocolVersion;
    private final MicrophonePump.Sink sink;
    private final Consumer<Exception> failure;
    private volatile boolean running;
    private AudioRecord record;
    private Thread worker;
    private final Object recordLock = new Object();

    public PhoneMicrophone(IntSupplier protocolVersion, MicrophonePump.Sink sink, Consumer<Exception> failure) {
        this.protocolVersion = protocolVersion; this.sink = sink; this.failure = failure;
    }
    public static boolean supported() {
        // The app already bundles libopus for playback; v2 must not rely on a
        // vendor MediaCodec silently choosing 20 ms or adding codec buffering.
        return Build.VERSION.SDK_INT >= 29;
    }
    public synchronized void start() {
        if (worker != null) return;
        running = true;
        worker = new Thread(this::capture, "Phone microphone");
        worker.start();
    }
    /** Stop AudioRecord to unblock its read, then join before releasing the connection. */
    public synchronized void stop() {
        running = false;
        synchronized (recordLock) {
            if (record != null) {
                try { record.stop(); } catch (IllegalStateException ignored) { }
            }
        }
        if (worker != null) {
            boolean interrupted = false;
            while (worker.isAlive()) {
                try { worker.join(); } catch (InterruptedException e) { interrupted = true; }
            }
            worker = null;
            if (interrupted) Thread.currentThread().interrupt();
        }
    }
    @SuppressLint("MissingPermission") // Game requests RECORD_AUDIO before starting this worker.
    private void capture() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
        long encoder = 0;
        AcousticEchoCanceler aec = null;
        NoiseSuppressor ns = null;
        try {
            int version = protocolVersion.getAsInt();
            if (version != 1 && version != 2) throw new IOException("Microphone protocol unavailable");
            int size = Math.max(AudioRecord.getMinBufferSize(48000, AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT), 3840);
            synchronized (recordLock) {
                if (!running) return;
                // Recognition preserves dictation audio; request AEC/NS explicitly below.
                // A device probe returned silence for COMMUNICATION but audio for RECOGNITION.
                record = new AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, 48000,
                        AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, size);
                if (record.getState() != AudioRecord.STATE_INITIALIZED) throw new IOException("Microphone unavailable");
                if (AcousticEchoCanceler.isAvailable()) {
                    aec = AcousticEchoCanceler.create(record.getAudioSessionId());
                    if (aec != null) aec.setEnabled(true);
                }
                if (NoiseSuppressor.isAvailable()) {
                    ns = NoiseSuppressor.create(record.getAudioSessionId());
                    if (ns != null) ns.setEnabled(true);
                }
                record.startRecording();
            }
            encoder = MoonBridge.createMicrophoneEncoder(version);
            if (encoder == 0) throw new IOException("Opus microphone encoder unavailable");
            final long handle = encoder;
            AudioRecord capture = record;
            MicrophonePump.run(capture::read, (pcm, pts) -> {
                byte[] packet = MoonBridge.encodeMicrophone(handle, pcm);
                if (packet == null) throw new IllegalStateException("Opus microphone encode failed");
                return Collections.singletonList(new MicrophonePump.Packet(packet, pts));
            }, sink, () -> System.nanoTime() / 1000, () -> running, version);
        } catch (Exception e) {
            if (running) { running = false; failure.accept(e); }
        } finally {
            if (encoder != 0) MoonBridge.destroyMicrophoneEncoder(encoder);
            synchronized (recordLock) {
                if (aec != null) aec.release();
                if (ns != null) ns.release();
                if (record != null) { record.release(); record = null; }
            }
        }
    }
}
