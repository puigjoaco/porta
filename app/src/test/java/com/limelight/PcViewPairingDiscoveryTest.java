package com.limelight;

import android.os.Build;
import android.os.Looper;
import android.os.SystemClock;
import com.limelight.computers.ComputerManagerService;
import com.limelight.discovery.DiscoveryService;
import com.limelight.nvstream.http.LimelightCryptoProvider;
import com.limelight.nvstream.http.NvHTTP;
import com.limelight.nvstream.http.PairingManager.PairState;
import java.security.cert.X509Certificate;
import java.util.List;
import com.limelight.computers.ComputerManagerService.ComputerManagerBinder;
import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.preferences.PreferenceConfigurationTest.ShadowMoonBridge;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.android.controller.ActivityController;
import org.robolectric.annotation.Config;
import org.robolectric.annotation.LooperMode;
import org.robolectric.annotation.Implementation;
import org.robolectric.annotation.Implements;
import org.robolectric.util.ReflectionHelpers;

import static org.junit.Assert.*;
import static org.mockito.Mockito.*;
import static org.robolectric.Shadows.shadowOf;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28, shadows = {ShadowMoonBridge.class, PcViewPairingDiscoveryTest.ShadowPairedHttp.class})
@LooperMode(LooperMode.Mode.PAUSED)
public class PcViewPairingDiscoveryTest {
    @Test public void cancelledPairingWorkerCannotStopDiscoveryAfterResume() throws Exception {
        ActivityController<PcView> controller = Robolectric.buildActivity(PcView.class);
        PcView home = controller.get();
        home.getSharedPreferences("GlPreferences", 0).edit()
                .putString("Fingerprint", Build.FINGERPRINT).putString("Renderer", "test").commit();
        controller.setup().visible();
        ComputerManagerBinder binder = mock(ComputerManagerBinder.class);
        ReflectionHelpers.setField(home, "managerBinder", binder);
        ReflectionHelpers.callInstanceMethod(home, "startComputerUpdates");
        CountDownLatch waiting = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        AtomicReference<Thread> worker = new AtomicReference<>();
        AtomicReference<Looper> stoppedOn = new AtomicReference<>();
        doAnswer(call -> {
            stoppedOn.set(Looper.myLooper());
            return null;
        }).when(binder).stopPolling();
        doAnswer(call -> {
            worker.set(Thread.currentThread());
            waiting.countDown();
            assertTrue("Test must release the draining poll", release.await(10, TimeUnit.SECONDS));
            return null;
        }).when(binder).waitForPollingStopped();
        ComputerDetails host = new ComputerDetails();
        host.uuid = "host";
        host.name = "Test host";
        host.state = ComputerDetails.State.ONLINE;
        host.activeAddress = new ComputerDetails.AddressTuple("127.0.0.1", 47989);
        try {
            home.doPair(host);
            shadowOf(Looper.getMainLooper()).idle();
            assertTrue("Pairing worker did not reach poll drain", waiting.await(10, TimeUnit.SECONDS));
            assertSame("Discovery must stop on the UI thread", Looper.getMainLooper(), stoppedOn.get());
            assertNotSame(Thread.currentThread(), worker.get());
            assertFalse(ReflectionHelpers.<Boolean>getField(home, "runningPolling"));

            // Cancel the first generation in onStop, then let onResume restart discovery.
            controller.pause().stop();
            assertFalse(ReflectionHelpers.<Boolean>getField(home, "pairing"));
            controller.start().resume();
            assertTrue(ReflectionHelpers.<Boolean>getField(home, "runningPolling"));
            verify(binder, times(2)).startPolling(any());

            // The obsolete worker finishes draining only after the resumed poll is active.
            release.countDown();
            worker.get().join(5000);
            assertFalse("Obsolete worker must exit", worker.get().isAlive());
            shadowOf(Looper.getMainLooper()).idle();
            assertTrue(ReflectionHelpers.<Boolean>getField(home, "runningPolling"));
            assertFalse(ReflectionHelpers.<Boolean>getField(home, "freezeUpdates"));
            verify(binder, times(1)).stopPolling();
            verify(binder, never()).getUniqueId();
        } finally {
            release.countDown();
            if (worker.get() != null) worker.get().join(5000);
            controller.pause().stop().destroy();
        }
    }

    // Pairing succeeds without network I/O; discovery below uses the real service binder.
    @Implements(value = NvHTTP.class, isInAndroidSdk = false)
    public static class ShadowPairedHttp {
        @Implementation protected void __constructor__(ComputerDetails.AddressTuple address,
                int httpsPort, String uniqueId, X509Certificate cert, LimelightCryptoProvider crypto) {}
        @Implementation protected void setDeviceName(String name) {}
        @Implementation protected void unpair() {}
        @Implementation protected void cancelPendingRequests() {}
        @Implementation protected PairState getPairState() { return PairState.PAIRED; }
    }

    @Test public void automaticRepairRestartsPollingAfterCompletion() throws Exception {
        automaticRepairRestartsPolling(false);
    }

    @Test public void automaticRepairRestartsPollingAfterCancellation() throws Exception {
        automaticRepairRestartsPolling(true);
    }

    private void automaticRepairRestartsPolling(boolean cancel) throws Exception {
        ActivityController<PcView> controller = Robolectric.buildActivity(PcView.class);
        PcView home = controller.get();
        home.getSharedPreferences("GlPreferences", 0).edit()
                .putString("Fingerprint", Build.FINGERPRINT).putString("Renderer", "test").commit();
        controller.setup().visible();

        // Skip service.onCreate(): use real startup/stop and real polling threads, without
        // binding mDNS or opening the database. Polls with no database reference do no I/O.
        ComputerManagerService service = Robolectric.buildService(ComputerManagerService.class).get();
        ReflectionHelpers.setField(service, "discoveryBinder", mock(DiscoveryService.DiscoveryBinder.class));
        ComputerManagerBinder binder = spy(service.new ComputerManagerBinder());
        doReturn("test-client").when(binder).getUniqueId();
        ReflectionHelpers.setField(home, "managerBinder", binder);
        ComputerDetails host = new ComputerDetails();
        host.uuid = "host";
        host.name = "Test host";
        host.state = ComputerDetails.State.ONLINE;
        host.pairState = PairState.NOT_PAIRED;
        host.activeAddress = new ComputerDetails.AddressTuple("127.0.0.1", 47989);
        ReflectionHelpers.callInstanceMethod(service, "addTuple",
                ReflectionHelpers.ClassParameter.from(ComputerDetails.class, host));
        Object tuple = ReflectionHelpers.<List<?>>getField(service, "pollingTuples").get(0);
        ReflectionHelpers.setField(tuple, "lastSuccessfulPollMs", SystemClock.elapsedRealtime());
        home.getIntent().putExtra(PcView.EXTRA_PAIR_UUID, host.uuid);

        CountDownLatch waiting = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        AtomicReference<Thread> worker = new AtomicReference<>();
        doAnswer(call -> {
            worker.set(Thread.currentThread());
            waiting.countDown();
            assertTrue("Test must release pairing worker", release.await(10, TimeUnit.SECONDS));
            call.callRealMethod();
            return null;
        }).when(binder).waitForPollingStopped();
        try {
            // Real startPolling synchronously calls updateComputer -> consumePairRequest -> doPair.
            ReflectionHelpers.callInstanceMethod(home, "startComputerUpdates");
            assertTrue(ReflectionHelpers.<Boolean>getField(home, "pairing"));
            assertFalse(home.getIntent().hasExtra(PcView.EXTRA_PAIR_UUID));
            verify(binder, never()).stopPolling();
            Thread initialPoll = ReflectionHelpers.getField(tuple, "thread");
            assertNotNull(initialPoll);
            assertTrue(initialPoll.isAlive());

            shadowOf(Looper.getMainLooper()).idle();
            assertTrue("Pairing worker must start after startup unwinds", waiting.await(10, TimeUnit.SECONDS));
            assertFalse(ReflectionHelpers.<Boolean>getField(service, "pollingActive"));
            assertNull(ReflectionHelpers.getField(tuple, "thread"));
            initialPoll.join(5000);
            assertFalse(initialPoll.isAlive());
            if (cancel) ReflectionHelpers.callInstanceMethod(home, "cancelPairing");
            release.countDown();
            worker.get().join(5000);
            assertFalse("Pairing worker must exit", worker.get().isAlive());
            shadowOf(Looper.getMainLooper()).idle();

            assertFalse(ReflectionHelpers.<Boolean>getField(home, "pairing"));
            assertTrue(ReflectionHelpers.<Boolean>getField(home, "runningPolling"));
            assertFalse(ReflectionHelpers.<Boolean>getField(home, "freezeUpdates"));
            assertTrue(ReflectionHelpers.<Boolean>getField(service, "pollingActive"));
            Thread restartedPoll = ReflectionHelpers.getField(tuple, "thread");
            assertNotNull(restartedPoll);
            assertNotSame(initialPoll, restartedPoll);
            assertTrue("Discovery needs a live replacement poll", restartedPoll.isAlive());
            verify(binder, times(2)).startPolling(any());
            verify(binder, times(1)).stopPolling();
            if (cancel) {
                verify(binder, never()).getUniqueId();
                assertEquals(PairState.NOT_PAIRED, host.pairState);
            } else {
                assertEquals(PairState.PAIRED, host.pairState);
            }
        } finally {
            release.countDown();
            if (worker.get() != null) worker.get().join(5000);
            Thread poll = ReflectionHelpers.getField(tuple, "thread");
            controller.pause().stop().destroy();
            if (poll != null) poll.join(5000);
        }
    }

    @Test public void cancelledQueuedPairingCannotStopResumedDiscovery() {
        ActivityController<PcView> controller = Robolectric.buildActivity(PcView.class);
        PcView home = controller.get();
        home.getSharedPreferences("GlPreferences", 0).edit()
                .putString("Fingerprint", Build.FINGERPRINT).putString("Renderer", "test").commit();
        controller.setup().visible();
        ComputerManagerBinder binder = mock(ComputerManagerBinder.class);
        ReflectionHelpers.setField(home, "managerBinder", binder);
        ReflectionHelpers.callInstanceMethod(home, "startComputerUpdates");
        ComputerDetails host = new ComputerDetails();
        host.state = ComputerDetails.State.ONLINE;
        host.activeAddress = new ComputerDetails.AddressTuple("127.0.0.1", 47989);
        try {
            home.doPair(host);
            // Cancel before the posted stop/launch runs, then resume with discovery active.
            controller.pause().stop().start().resume();
            shadowOf(Looper.getMainLooper()).idle();
            assertTrue(ReflectionHelpers.<Boolean>getField(home, "runningPolling"));
            assertFalse(ReflectionHelpers.<Boolean>getField(home, "freezeUpdates"));
            verify(binder, times(2)).startPolling(any());
            verify(binder, times(1)).stopPolling();
            verify(binder, never()).waitForPollingStopped();
        } finally {
            controller.pause().stop().destroy();
        }
    }

}
