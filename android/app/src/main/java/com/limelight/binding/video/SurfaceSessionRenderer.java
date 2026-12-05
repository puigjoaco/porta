package com.limelight.binding.video;

import android.view.SurfaceHolder;

import com.limelight.nvstream.av.video.VideoDecoderRenderer;
import com.limelight.nvstream.jni.MoonBridge;

import java.util.function.Consumer;
import java.util.function.Supplier;

/** Keeps the native transport alive when Android destroys the Activity's display surface. */
public final class SurfaceSessionRenderer extends VideoDecoderRenderer {
    private volatile MediaCodecDecoderRenderer decoder;
    private final Supplier<MediaCodecDecoderRenderer> factory;
    private final Consumer<MediaCodecDecoderRenderer> onDecoder;
    private final Runnable requestIdr;
    private SurfaceHolder surface;
    private int format, width, height, rate;
    private boolean configured, initialized, started, ended, needsIdr;
    private boolean hdr;
    private byte[] hdrMetadata;

    public SurfaceSessionRenderer(MediaCodecDecoderRenderer initial,
                                  Supplier<MediaCodecDecoderRenderer> factory,
                                  Consumer<MediaCodecDecoderRenderer> onDecoder) {
        this(initial, factory, onDecoder, MoonBridge::requestIdrFrame);
    }

    SurfaceSessionRenderer(MediaCodecDecoderRenderer initial,
                           Supplier<MediaCodecDecoderRenderer> factory,
                           Consumer<MediaCodecDecoderRenderer> onDecoder,
                           Runnable requestIdr) {
        decoder = initial;
        this.factory = factory;
        this.onDecoder = onDecoder;
        this.requestIdr = requestIdr;
    }

    public synchronized boolean attach(SurfaceHolder surface) {
        if (ended) return false;
        if (this.surface == surface) return true;
        this.surface = surface;
        decoder.setRenderTarget(surface);
        if (configured && !initialized) {
            if (initialize() != 0) return false;
            needsIdr = true;
            if (started) {
                decoder.start();
                // A static-idle host sends no new frame while its screen is unchanged
                // (only replays the client drops), so ask now instead of waiting for one.
                requestIdr.run();
            }
        }
        return true;
    }

    public void detach() {
        // Never wait for the input lock before breaking dequeue/recovery waits.
        decoder.prepareForStop();
        synchronized (this) {
            surface = null;
            if (ended) return;
            if (initialized) {
                // In-session resize may have changed these since native setup().
                width = decoder.getStreamWidth();
                height = decoder.getStreamHeight();
                releaseDecoder();
            }
            decoder = factory.get();
            onDecoder.accept(decoder);
        }
    }

    private int initialize() {
        int result = decoder.setup(format, width, height, rate);
        if (result == 0) {
            initialized = true;
            decoder.setHdrMode(hdr, hdrMetadata);
        }
        return result;
    }

    @Override public synchronized int setup(int format, int width, int height, int rate) {
        if (ended) return -1;
        this.format = format;
        this.width = width;
        this.height = height;
        this.rate = rate;
        configured = true;
        return surface == null ? 0 : initialize();
    }

    @Override public synchronized void start() {
        if (ended) return;
        started = true;
        if (initialized) decoder.start();
    }

    private void releaseDecoder() {
        // Native setup() precedes start(); an unstarted decoder has no threads to stop.
        if (started) decoder.stop();
        decoder.cleanup();
        initialized = false;
    }

    @Override public void stop() {
        decoder.prepareForStop();
        synchronized (this) {
            ended = true;
            if (initialized && started) decoder.stop();
            started = false;
        }
    }

    @Override public synchronized void cleanup() {
        ended = true;
        if (initialized) {
            decoder.cleanup();
            initialized = false;
        }
    }

    @Override public synchronized int submitDecodeUnit(byte[] data, int length, int type,
            int number, int frameType, char latency, long received, long enqueued) {
        if (ended || surface == null) return MoonBridge.DR_OK;
        if (!initialized) return MoonBridge.DR_NEED_IDR;
        if (needsIdr) {
            needsIdr = false;
            // The requested IDR may already be the first frame; decode it.
            if (frameType != MoonBridge.FRAME_TYPE_IDR) return MoonBridge.DR_NEED_IDR;
        }
        return decoder.submitDecodeUnit(data, length, type, number, frameType, latency, received, enqueued);
    }

    @Override public synchronized int getCapabilities() { return decoder.getCapabilities(); }

    @Override public synchronized void setHdrMode(boolean enabled, byte[] metadata) {
        hdr = enabled;
        hdrMetadata = metadata == null ? null : metadata.clone();
        if (initialized) decoder.setHdrMode(enabled, metadata);
    }
}
