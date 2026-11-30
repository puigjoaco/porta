package com.limelight.binding.video;

import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.hardware.camera2.params.StreamConfigurationMap;
import android.media.MediaCodec;
import android.util.Size;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
public class PhoneCameraTest {
    private CameraCharacteristics camera(int facing, Size... sizes) {
        CameraCharacteristics chars = mock(CameraCharacteristics.class);
        when(chars.get(CameraCharacteristics.LENS_FACING)).thenReturn(facing);
        StreamConfigurationMap map = mock(StreamConfigurationMap.class);
        when(chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)).thenReturn(map);
        when(map.getOutputSizes(MediaCodec.class)).thenReturn(sizes);
        return chars;
    }
    @Test public void missingRequestedFacingReportsWhichCameraIsUnavailable() throws Exception {
        CameraManager manager = mock(CameraManager.class);
        when(manager.getCameraIdList()).thenReturn(new String[] {"back"});
        CameraCharacteristics back = camera(CameraCharacteristics.LENS_FACING_BACK, new Size(1280, 720));
        when(manager.getCameraCharacteristics("back")).thenReturn(back);
        assertEquals(CameraState.Unavailable.FRONT_CAMERA, PhoneCamera.selectCamera(manager, true).unavailable);
        when(manager.getCameraIdList()).thenReturn(new String[0]);
        assertEquals(CameraState.Unavailable.BACK_CAMERA, PhoneCamera.selectCamera(manager, false).unavailable);
        assertEquals(CameraState.Unavailable.FRONT_CAMERA, PhoneCamera.selectCamera(null, true).unavailable);
    }
    @Test public void unsupported720pAndMissingConfigurationAreUnavailable() throws Exception {
        CameraManager manager = mock(CameraManager.class);
        when(manager.getCameraIdList()).thenReturn(new String[] {"front"});
        CameraCharacteristics chars = camera(CameraCharacteristics.LENS_FACING_FRONT, new Size(1920, 1080));
        when(manager.getCameraCharacteristics("front")).thenReturn(chars);
        assertEquals(CameraState.Unavailable.MODE_720P, PhoneCamera.selectCamera(manager, true).unavailable);
        when(chars.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)).thenReturn(null);
        assertEquals(CameraState.Unavailable.MODE_720P, PhoneCamera.selectCamera(manager, true).unavailable);
    }
    @Test public void selectionFindsSupportedCameraEvenIfFirstSameFacingLacks720p() throws Exception {
        CameraManager manager = mock(CameraManager.class);
        when(manager.getCameraIdList()).thenReturn(new String[] {"first", "second"});
        CameraCharacteristics first = camera(CameraCharacteristics.LENS_FACING_FRONT);
        CameraCharacteristics second = camera(CameraCharacteristics.LENS_FACING_FRONT, new Size(1280, 720));
        when(manager.getCameraCharacteristics("first")).thenReturn(first);
        when(manager.getCameraCharacteristics("second")).thenReturn(second);
        PhoneCamera.Selection selected = PhoneCamera.selectCamera(manager, true);
        assertEquals("second", selected.id);
        assertEquals(CameraState.Unavailable.NONE, selected.unavailable);
    }
    @Test public void unavailableStateStaysOffAcrossRotationAndExplicitToggleRetries() {
        for (CameraState.Unavailable reason : CameraState.Unavailable.values()) {
            if (reason == CameraState.Unavailable.NONE) continue;
            CameraState state = new CameraState(true);
            state.unavailable(reason);
            assertFalse(state.requested());
            assertFalse(state.shouldCapture(true, true, true, false, false, false));
            CameraState restored = new CameraState(state.requested(), state.unavailable().name());
            assertEquals(reason, restored.unavailable());
            restored.toggle();
            assertEquals(CameraState.Unavailable.NONE, restored.unavailable());
            assertTrue(restored.shouldCapture(true, true, true, false, false, false));
        }
    }
}
