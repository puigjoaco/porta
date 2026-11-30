package com.limelight;

import android.Manifest;
import android.content.Context;
import android.content.Intent;
import android.preference.PreferenceManager;
import com.limelight.binding.audio.PhoneMicrophone;
import com.limelight.binding.video.CameraState;
import com.limelight.binding.video.PhoneCamera;
import com.limelight.nvstream.NvConnection;
import com.limelight.preferences.PreferenceConfiguration;
import com.limelight.ui.KeyboardOverlay;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;
import static org.junit.Assert.*;
import static org.mockito.Mockito.*;
import static org.robolectric.Shadows.shadowOf;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
public class GameCaptureTest {
    private Context context;
    private Game game;
    private PhoneCamera camera;
    private PhoneMicrophone microphone;
    private KeyboardOverlay overlay;
    @Before public void setUp() {
        context = RuntimeEnvironment.getApplication();
        PreferenceManager.getDefaultSharedPreferences(context).edit().clear().commit();
        context.getSharedPreferences("porta_home", 0).edit().clear().commit();
        shadowOf(RuntimeEnvironment.getApplication()).denyPermissions(Manifest.permission.CAMERA, Manifest.permission.RECORD_AUDIO);
        game = Robolectric.buildActivity(Game.class, new Intent()).get();
        ReflectionHelpers.setField(game, "prefConfig", new PreferenceConfiguration());
        ReflectionHelpers.setField(game, "connected", true);
        ReflectionHelpers.setField(game, "cameraSupported", true);
        ReflectionHelpers.setField(game, "microphoneSupported", true);
        ReflectionHelpers.setField(game, "microphoneForeground", true);
        ReflectionHelpers.setField(game, "conn", mock(NvConnection.class));
        camera = mock(PhoneCamera.class);
        microphone = mock(PhoneMicrophone.class);
        overlay = mock(KeyboardOverlay.class);
        ReflectionHelpers.setField(game, "phoneCamera", camera);
        ReflectionHelpers.setField(game, "phoneMicrophone", microphone);
        ReflectionHelpers.setField(game, "keyboardOverlay", overlay);
        call("initializeCaptureChoices");
    }
    private void call(String method) { ReflectionHelpers.callInstanceMethod(game, method); }
    private CameraState state() { return ReflectionHelpers.getField(game, "cameraState"); }

    @Test public void newStreamsUseSavedDefaultAndRotationKeepsStreamToggle() {
        assertTrue(state().requested());
        call("toggleCamera");
        assertFalse(state().requested());
        assertTrue(PreferenceConfiguration.cameraEnabled(context));
        call("initializeCaptureChoices");
        assertFalse(state().requested());
        game.setIntent(new Intent());
        call("initializeCaptureChoices");
        assertTrue(state().requested());
        PreferenceManager.getDefaultSharedPreferences(context).edit().putBoolean("checkbox_phone_camera", false).commit();
        game.setIntent(new Intent());
        call("initializeCaptureChoices");
        assertFalse(state().requested());
    }

    @Test public void cameraPermissionDefersMicrophoneRequestWithoutBlockingConnectedStream() {
        call("refreshCamera");
        Intent request = shadowOf(game).getNextStartedActivity();
        assertEquals(Manifest.permission.CAMERA, request.getStringExtra("permission"));
        call("refreshMicrophone");
        assertNull(shadowOf(game).getNextStartedActivity());
        assertTrue(ReflectionHelpers.getField(game, "connected"));
        verify(camera, never()).start(anyBoolean());
        verify(microphone, never()).start();
        verify(overlay).setCameraControl(eq(true), eq(false), eq(0), any());
        verify(overlay).setMicrophoneControl(eq(true), eq(true), any());

        // Simulate denial returned by the permission activity, then resume Game.
        ReflectionHelpers.setStaticField(MicrophonePermissionActivity.class, "permissionResult", false);
        call("onResume");
        assertFalse(state().requested());
        assertEquals(Manifest.permission.RECORD_AUDIO, shadowOf(game).getNextStartedActivity().getStringExtra("permission"));
        assertTrue(ReflectionHelpers.getField(game, "connected"));
        ReflectionHelpers.setStaticField(MicrophonePermissionActivity.class, "permissionResult", false);
        call("onResume");
        assertTrue(ReflectionHelpers.getField(game, "microphoneMuted"));
        assertNull(shadowOf(game).getNextStartedActivity());
        assertTrue(PreferenceConfiguration.cameraEnabled(context));
        assertTrue(PreferenceConfiguration.microphoneEnabled(context, null));
    }

    @Test public void microphonePermissionAlsoDefersCameraAndGrantedDevicesStart() {
        call("refreshMicrophone");
        assertEquals(Manifest.permission.RECORD_AUDIO, shadowOf(game).getNextStartedActivity().getStringExtra("permission"));
        call("refreshCamera");
        assertNull(shadowOf(game).getNextStartedActivity());
        shadowOf(RuntimeEnvironment.getApplication()).grantPermissions(Manifest.permission.RECORD_AUDIO, Manifest.permission.CAMERA);
        ReflectionHelpers.setStaticField(MicrophonePermissionActivity.class, "permissionResult", true);
        call("onResume");
        verify(camera).start(true);
        verify(microphone).start();
    }

    @Test public void unavailableCameraKeepsReasonVisibleAcrossRotationUntilExplicitRetry() {
        state().unavailable(CameraState.Unavailable.MODE_720P);
        game.getIntent().putExtra("phoneCameraRequested", false)
                .putExtra("phoneCameraUnavailable", CameraState.Unavailable.MODE_720P.name());
        call("initializeCaptureChoices");
        call("refreshCamera");
        verify(overlay).setCameraControl(eq(true), eq(false), eq(R.string.phone_camera_no_720p), any());
        verify(camera).stop();
        verify(camera, never()).start(anyBoolean());
        assertNull(shadowOf(game).getNextStartedActivity());
        call("toggleCamera");
        assertEquals(CameraState.Unavailable.NONE, state().unavailable());
        assertEquals(Manifest.permission.CAMERA, shadowOf(game).getNextStartedActivity().getStringExtra("permission"));
    }    @Test public void portaCaptureShortcutsToggleOnlyThisSession(){
        when(overlay.modifiers()).thenReturn(mock(com.limelight.binding.input.keyboard.ModifierState.class));
        shadowOf(RuntimeEnvironment.getApplication()).grantPermissions(Manifest.permission.RECORD_AUDIO,Manifest.permission.CAMERA);
        for(int key:new int[]{android.view.KeyEvent.KEYCODE_B,android.view.KeyEvent.KEYCODE_W}){
            ReflectionHelpers.setField(game,"modifierFlags",com.limelight.nvstream.input.KeyboardPacket.MODIFIER_CTRL | com.limelight.nvstream.input.KeyboardPacket.MODIFIER_ALT | com.limelight.nvstream.input.KeyboardPacket.MODIFIER_SHIFT);
            assertTrue(ReflectionHelpers.callInstanceMethod(game,"handleSpecialKeyCombo",
                    ReflectionHelpers.ClassParameter.from(int.class,key),ReflectionHelpers.ClassParameter.from(boolean.class,true),ReflectionHelpers.ClassParameter.from(int.class,key)));
            ReflectionHelpers.setField(game,"modifierFlags",0);
            assertFalse(ReflectionHelpers.callInstanceMethod(game,"handleSpecialKeyCombo",
                    ReflectionHelpers.ClassParameter.from(int.class,android.view.KeyEvent.KEYCODE_SHIFT_LEFT),ReflectionHelpers.ClassParameter.from(boolean.class,false),ReflectionHelpers.ClassParameter.from(int.class,android.view.KeyEvent.KEYCODE_UNKNOWN)));
        }
        assertTrue(ReflectionHelpers.getField(game,"microphoneMuted"));assertFalse(state().requested());
        assertTrue(PreferenceConfiguration.cameraEnabled(context));assertTrue(PreferenceConfiguration.microphoneEnabled(context,null));
    }
    @Test public void disabledMicrophonePreferenceDoesNotMasqueradeAsMissingHostSupport(){
        PreferenceManager.getDefaultSharedPreferences(context).edit().putBoolean("checkbox_phone_microphone",false).commit();
        call("refreshMicrophone");
        verify(overlay).setMicrophoneControl(eq(false),anyBoolean(),any());
        verify(overlay).setMicrophoneStatus(true);
        verify(microphone,never()).start();
    }

}
