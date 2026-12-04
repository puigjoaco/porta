package com.limelight;

import android.content.ComponentName;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ActivityInfo;
import com.limelight.binding.audio.AndroidAudioRenderer;
import com.limelight.binding.audio.PhoneMicrophone;
import com.limelight.binding.input.ControllerHandler;
import com.limelight.binding.video.MediaCodecDecoderRenderer;
import com.limelight.binding.video.PhoneCamera;
import com.limelight.nvstream.NvConnection;
import com.limelight.preferences.PreferenceConfiguration;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;
import org.robolectric.util.ReflectionHelpers;
import static org.junit.Assert.*;
import static org.mockito.Mockito.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
public class GameBackgroundTest {
    private Game game;
    private NvConnection conn;
    private MediaCodecDecoderRenderer decoder;

    @Before public void setup() {
        game = Robolectric.buildActivity(Game.class).get();
        game.setIntent(new Intent());
        conn = mock(NvConnection.class);
        decoder = mock(MediaCodecDecoderRenderer.class);
        ReflectionHelpers.setField(game, "conn", conn);
        ReflectionHelpers.setField(game, "connected", true);
        ReflectionHelpers.setField(game, "decoderRenderer", decoder);
        ReflectionHelpers.setField(game, "prefConfig", new PreferenceConfiguration());
        ReflectionHelpers.setField(game, "controllerHandler", mock(ControllerHandler.class));
        ReflectionHelpers.setField(game, "tombstonePrefs", mock(SharedPreferences.class));
    }

    @Test public void homeAndScreenOffDoNotFinishOrDisconnect() {
        game.onStop();
        assertFalse(game.isFinishing());
        assertFalse(ReflectionHelpers.<Boolean>getField(game, "stopped"));
        assertTrue(ReflectionHelpers.<Boolean>getField(game, "connected"));
        verifyNoInteractions(conn, decoder);
    }

    @Test public void pauseStopsCaptureAndMutesPlaybackWithoutDisconnecting() {
        PhoneMicrophone microphone = mock(PhoneMicrophone.class);
        PhoneCamera camera = mock(PhoneCamera.class);
        AndroidAudioRenderer audio = mock(AndroidAudioRenderer.class);
        ReflectionHelpers.setField(game, "phoneMicrophone", microphone);
        ReflectionHelpers.setField(game, "phoneCamera", camera);
        ReflectionHelpers.setField(game, "audioRenderer", audio);
        game.onPause();
        verify(microphone).stop();
        verify(camera).stop();
        verify(audio).setMuted(true);
        assertFalse(ReflectionHelpers.<Boolean>getField(game, "microphoneForeground"));
        verifyNoInteractions(conn, decoder);
        ReflectionHelpers.setField(game, "phoneMicrophone", null);
        ReflectionHelpers.setField(game, "phoneCamera", null);
        game.onResume();
        verify(audio).setMuted(false);
        assertTrue(ReflectionHelpers.<Boolean>getField(game, "microphoneForeground"));
        verifyNoInteractions(conn, decoder);
    }

    @Test public void explicitFinishStillStopsTheNativeConnection() throws Exception {
        game.finish();
        game.onStop();
        Thread teardown = ReflectionHelpers.getField(game, "stoppingConnection");
        assertNotNull(teardown);
        teardown.join(1000);
        assertFalse(teardown.isAlive());
        assertTrue(ReflectionHelpers.<Boolean>getField(game, "stopped"));
        assertFalse(ReflectionHelpers.<Boolean>getField(game, "connected"));
        verify(conn).stop();
    }

    @Test public void manifestRetainsGameForReturnFromHomeAndRecents() throws Exception {
        ActivityInfo info = game.getPackageManager().getActivityInfo(new ComponentName(game, Game.class), 0);
        assertEquals(0, info.flags & ActivityInfo.FLAG_NO_HISTORY);
        assertEquals(0, info.flags & ActivityInfo.FLAG_EXCLUDE_FROM_RECENTS);
    }
}
