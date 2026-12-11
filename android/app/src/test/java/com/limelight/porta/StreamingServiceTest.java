package com.limelight.porta;

import android.app.Notification;
import android.app.Service;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.PowerManager;
import com.limelight.Game;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.android.controller.ServiceController;
import org.robolectric.annotation.Config;
import org.robolectric.shadows.ShadowPowerManager;
import static org.junit.Assert.*;
import static org.robolectric.Shadows.shadowOf;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 35)
public class StreamingServiceTest {
    @Test public void connectedDeviceServiceKeepsCpuAwakeAndReleasesItOnStop() {
        ServiceController<StreamingService> controller = Robolectric.buildService(StreamingService.class).create();
        StreamingService service = controller.get();
        Intent session = new Intent(service, Game.class);
        assertEquals(Service.START_NOT_STICKY, service.onStartCommand(new Intent(service, StreamingService.class)
                .putExtra(StreamingService.EXTRA_SESSION, session), 0, 1));
        Notification notification = shadowOf(service).getLastForegroundNotification();
        assertNotNull(notification);
        assertTrue((notification.flags & Notification.FLAG_ONGOING_EVENT) != 0);
        assertNotNull(notification.contentIntent);
        assertEquals(ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE, service.getForegroundServiceType());
        PowerManager.WakeLock lock = ShadowPowerManager.getLatestWakeLock();
        assertNotNull(lock);
        assertTrue(lock.isHeld());
        controller.destroy();
        assertFalse(lock.isHeld());
    }
}
