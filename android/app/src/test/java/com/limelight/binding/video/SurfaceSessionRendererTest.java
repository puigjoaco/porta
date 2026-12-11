package com.limelight.binding.video;

import android.view.SurfaceHolder;
import com.limelight.nvstream.jni.MoonBridge;
import org.junit.Before;
import org.junit.Test;
import org.mockito.InOrder;
import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

public class SurfaceSessionRendererTest {
    private MediaCodecDecoderRenderer first, next;
    private SurfaceSessionRenderer session;
    private SurfaceHolder surface;
    private int idrRequests;

    @Before public void setup() {
        first = mock(MediaCodecDecoderRenderer.class);
        next = mock(MediaCodecDecoderRenderer.class);
        surface = mock(SurfaceHolder.class);
        when(first.getStreamWidth()).thenReturn(1440);
        when(first.getStreamHeight()).thenReturn(3120);
        session = new SurfaceSessionRenderer(first, () -> next, ignored -> {}, () -> idrRequests++);
    }

    private int packet() {
        return session.submitDecodeUnit(new byte[1], 1, 0, 5, 0, (char)0, 0, 0);
    }

    private int idr() {
        return session.submitDecodeUnit(new byte[1], 1, 0, 6, MoonBridge.FRAME_TYPE_IDR, (char)0, 0, 0);
    }

    private void start() {
        assertTrue(session.attach(surface));
        assertEquals(0, session.setup(1, 1920, 1080, 60));
        session.start();
    }

    @Test public void destroyedSurfaceReleasesOnlyVideoAndReturnRequestsIdrAtLatestSize() {
        start();
        session.detach();
        assertEquals(MoonBridge.DR_OK, packet());
        verify(first).stop();
        verify(first).cleanup();
        verify(first, never()).submitDecodeUnit(any(), anyInt(), anyInt(), anyInt(), anyInt(), anyChar(), anyLong(), anyLong());
        assertTrue(session.attach(surface));
        InOrder order = inOrder(next);
        order.verify(next).setRenderTarget(surface);
        order.verify(next).setup(1, 1440, 3120, 60);
        order.verify(next).setHdrMode(false, null);
        order.verify(next).start();
        assertEquals(MoonBridge.DR_NEED_IDR, packet());
        assertEquals(MoonBridge.DR_OK, packet());
        verify(next).submitDecodeUnit(any(), eq(1), eq(0), eq(5), eq(0), eq((char)0), eq(0L), eq(0L));
    }

    @Test public void minimizeDuringNativeStartupDefersCodecUntilSurfaceReturns() {
        session.attach(surface);
        session.detach();
        assertEquals(0, session.setup(1, 1920, 1080, 60));
        session.start();
        assertEquals(MoonBridge.DR_OK, packet());
        verify(next, never()).setup(anyInt(), anyInt(), anyInt(), anyInt());
        session.attach(surface);
        verify(next).setup(1, 1920, 1080, 60);
        verify(next).start();
        assertEquals(MoonBridge.DR_NEED_IDR, packet());
    }

    @Test public void disconnectWhileBackgroundedCannotRestartTheDecoder() {
        start();
        session.detach();
        session.stop();
        session.cleanup();
        assertFalse(session.attach(surface));
        assertEquals(MoonBridge.DR_OK, packet());
        verify(next, never()).setup(anyInt(), anyInt(), anyInt(), anyInt());
        verify(first).stop();
        verify(first).cleanup();
    }

    @Test public void hdrChangesInBackgroundAreRestoredBeforeVideoStarts() {
        start();
        session.detach();
        byte[] hdr = {1, 2};
        session.setHdrMode(true, hdr);
        session.attach(surface);
        InOrder order = inOrder(next);
        order.verify(next).setup(1, 1440, 3120, 60);
        order.verify(next).setHdrMode(true, hdr);
        order.verify(next).start();
    }

    @Test public void failedSurfaceRestoreIsReportedAndNeverStartsBrokenDecoder() {
        start();
        session.detach();
        when(next.setup(anyInt(), anyInt(), anyInt(), anyInt())).thenReturn(-5);
        assertFalse(session.attach(surface));
        verify(next, never()).start();
    }

    @Test public void disconnectAndLateSurfaceLossReleaseCodecOnlyOnce() {
        start();
        session.stop();
        session.cleanup();
        session.detach();
        session.cleanup();
        verify(first).stop();
        verify(first).cleanup();
    }

    @Test public void minimizeBetweenNativeSetupAndStartNeverStopsUnstartedDecoder() {
        assertTrue(session.attach(surface));
        assertEquals(0, session.setup(1, 1920, 1080, 60));
        session.detach();
        verify(first, never()).stop();
        verify(first).cleanup();
        session.start();
        assertTrue(session.attach(surface));
        verify(next).setup(1, 1440, 3120, 60);
        verify(next).start();
    }

    @Test public void returnOnStaticScreenAsksHostForIdrAndDecodesIt() {
        // A static-idle host sends nothing new while the screen is unchanged, so the
        // restored decoder must ask for the IDR instead of waiting for a frame to reject.
        start();
        assertEquals(0, idrRequests);
        session.detach();
        assertEquals(0, idrRequests);
        assertTrue(session.attach(surface));
        assertEquals(1, idrRequests);
        assertEquals(MoonBridge.DR_OK, idr());
        verify(next).submitDecodeUnit(any(), eq(1), eq(0), eq(6), eq(MoonBridge.FRAME_TYPE_IDR), eq((char)0), eq(0L), eq(0L));
        assertTrue(session.attach(surface));
        assertEquals(1, idrRequests);
    }

    @Test public void returnBeforeNativeStartDoesNotAskForIdr() {
        assertTrue(session.attach(surface));
        assertEquals(0, session.setup(1, 1920, 1080, 60));
        session.detach();
        assertTrue(session.attach(surface));
        assertEquals(0, idrRequests);
        session.stop();
        session.cleanup();
        assertFalse(session.attach(surface));
        assertEquals(0, idrRequests);
    }
}
