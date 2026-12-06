package com.limelight.computers;

import static org.junit.Assert.*;
import static org.mockito.ArgumentMatchers.*;
import static org.mockito.Mockito.*;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.IpPrefix;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.RouteInfo;
import android.os.SystemClock;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.ComputerDetails.AddressTuple;
import com.limelight.nvstream.http.PairingManager;

import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.Robolectric;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.RuntimeEnvironment;
import org.robolectric.util.ReflectionHelpers;
import org.robolectric.annotation.Config;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 28)
public class ComputerRoutesTest {
    private ComputerManagerService service;
    private ConnectivityManager connectivity;
    private Network lan;

    @Before public void setUp() throws Exception {
        service = spy(Robolectric.buildService(ComputerManagerService.class).get());
        connectivity = mock(ConnectivityManager.class);
        doReturn(connectivity).when(service).getSystemService(Context.CONNECTIVITY_SERVICE);
        lan = mock(Network.class);
        when(lan.toString()).thenReturn("wifi");
        when(connectivity.getAllNetworks()).thenReturn(new Network[]{lan});
        NetworkCapabilities caps = mock(NetworkCapabilities.class);
        when(connectivity.getNetworkCapabilities(lan)).thenReturn(caps);
        LinkProperties links = mock(LinkProperties.class);
        RouteInfo route = ReflectionHelpers.callConstructor(RouteInfo.class,
                ReflectionHelpers.ClassParameter.from(IpPrefix.class,
                        new IpPrefix(java.net.InetAddress.getByName("192.168.4.0"), 22)),
                ReflectionHelpers.ClassParameter.from(java.net.InetAddress.class, java.net.InetAddress.getByName("0.0.0.0")),
                ReflectionHelpers.ClassParameter.from(String.class, "wlan0"));
        when(links.getRoutes()).thenReturn(java.util.Collections.singletonList(route));
        when(connectivity.getLinkProperties(lan)).thenReturn(links);
        when(connectivity.bindProcessToNetwork(lan)).thenReturn(true);
        doReturn("203.0.113.10").when(service).findExternalAddress();
    }

    private ComputerDetails host() {
        ComputerDetails c = new ComputerDetails();
        c.uuid = "host";
        c.name = "torre";
        c.localAddress = new AddressTuple("192.168.4.27", 47989);
        c.activeAddress = c.localAddress;
        c.state = ComputerDetails.State.ONLINE;
        c.pairState = PairingManager.PairState.PAIRED;
        return c;
    }

    @Test public void normalWifiDiscoversPublicIpAndRefreshesAfterFiveMinutes() {
        ComputerDetails c = host();
        service.refreshExternalAddress(c);
        assertEquals(new AddressTuple("203.0.113.10", 47989), c.remoteAddress);
        service.refreshExternalAddress(c);
        verify(service, times(1)).findExternalAddress();
        SystemClock.setCurrentTimeMillis(System.currentTimeMillis() + TimeUnit.MINUTES.toMillis(6));
        doReturn("203.0.113.11").when(service).findExternalAddress();
        service.refreshExternalAddress(c);
        assertEquals(new AddressTuple("203.0.113.11", 47989), c.remoteAddress);
        verify(connectivity, times(2)).bindProcessToNetwork(lan);
        verify(connectivity, times(2)).bindProcessToNetwork(null);
    }

    @Test public void failedStunKeepsSavedPublicIpAndRetries() {
        ComputerDetails c = host();
        c.remoteAddress = new AddressTuple("203.0.113.9", 47989);
        doReturn(null).when(service).findExternalAddress();
        service.refreshExternalAddress(c);
        assertEquals("203.0.113.9", c.remoteAddress.address);
        service.refreshExternalAddress(c);
        verify(service, times(1)).findExternalAddress();
        SystemClock.setCurrentTimeMillis(System.currentTimeMillis() + 31000);
        service.refreshExternalAddress(c);
        verify(service, times(2)).findExternalAddress();
        verify(connectivity, times(2)).bindProcessToNetwork(null);
    }

    @Test public void vpnMustUseOnLinkWifiAndFailedBindingNeverRunsStun() {
        Network vpn = mock(Network.class);
        NetworkCapabilities caps = mock(NetworkCapabilities.class);
        when(caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)).thenReturn(true);
        when(connectivity.getAllNetworks()).thenReturn(new Network[]{vpn, lan});
        when(connectivity.getNetworkCapabilities(vpn)).thenReturn(caps);
        when(connectivity.getLinkProperties(vpn)).thenReturn(new LinkProperties());
        when(connectivity.bindProcessToNetwork(lan)).thenReturn(false);
        service.refreshExternalAddress(host());
        verify(connectivity).bindProcessToNetwork(lan);
        verify(service, never()).findExternalAddress();
        verify(connectivity, never()).bindProcessToNetwork(vpn);
        verify(connectivity, never()).bindProcessToNetwork(null);
    }

    @Test public void publicAndTailscaleRoutesNeverLearnThePhonesPublicIp() {
        ComputerDetails c = host();
        for (String address : new String[]{"203.0.113.10", "100.64.10.1"}) {
            c.activeAddress = new AddressTuple(address, 47989);
            service.refreshExternalAddress(c);
        }
        verify(service, never()).findExternalAddress();
    }

    @Test public void aSavedLanOnlyHostLearnsAndPersistsPublicAddressOnRegularPoll() {
        Context context = RuntimeEnvironment.getApplication();
        context.deleteDatabase("computers4.db");
        ComputerDatabaseManager db = new ComputerDatabaseManager(context);
        ComputerDetails c = host();
        db.updateComputer(c);
        ReflectionHelpers.setField(service, "dbManager", db);
        ((AtomicInteger)ReflectionHelpers.getField(service, "dbRefCount")).set(1);
        doAnswer(invocation -> host()).when(service).tryPollIp(any(), any());
        boolean result = ReflectionHelpers.callInstanceMethod(service, "runPoll",
                ReflectionHelpers.ClassParameter.from(ComputerDetails.class, c),
                ReflectionHelpers.ClassParameter.from(boolean.class, false),
                ReflectionHelpers.ClassParameter.from(int.class, 0));
        assertTrue(result);
        assertEquals(new AddressTuple("203.0.113.10", 47989), db.getComputerByUUID(c.uuid).remoteAddress);
        db.close();
    }

    @Test public void addMagicDnsMergesByUuidAndKeepsLanPublicAndPairing() throws Exception {
        Context context = RuntimeEnvironment.getApplication();
        context.deleteDatabase("computers4.db");
        ComputerDatabaseManager db = new ComputerDatabaseManager(context);
        ComputerDetails saved = host();
        saved.remoteAddress = new AddressTuple("203.0.113.10", 47989);
        db.updateComputer(saved);
        ReflectionHelpers.setField(service, "dbManager", db);
        ((AtomicInteger)ReflectionHelpers.getField(service, "dbRefCount")).set(1);
        ReflectionHelpers.callInstanceMethod(service, "addTuple",
                ReflectionHelpers.ClassParameter.from(ComputerDetails.class, saved));
        doAnswer(invocation -> {
            ComputerDetails response = host();
            response.localAddress = new AddressTuple("100.64.10.1", 47989);
            response.activeAddressIsTailscale = true;
            return response;
        }).when(service).tryPollIp(any(), any());
        ComputerDetails manual = new ComputerDetails();
        manual.manualAddress = new AddressTuple("torre", 47989);
        assertTrue(service.addComputerBlocking(manual));
        ComputerDetails result = db.getComputerByUUID(saved.uuid);
        assertEquals(1, db.getAllComputers().size());
        assertEquals(saved.localAddress, result.localAddress);
        assertEquals(saved.remoteAddress, result.remoteAddress);
        assertEquals(manual.manualAddress, result.manualAddress);
        assertEquals(saved.localAddress, manual.localAddress);
        assertTrue(manual.activeAddressIsTailscale);
        assertEquals(PairingManager.PairState.PAIRED, manual.pairState);
        db.close();
    }

    @Test public void fasterPublicResponseDoesNotBeatLocalOrManual() throws Exception {
        ComputerDetails c = host();
        c.manualAddress = new AddressTuple("100.64.10.1", 47989);
        c.remoteAddress = new AddressTuple("203.0.113.10", 47989);
        for (boolean localAvailable : new boolean[]{true, false}) {
            CountDownLatch publicAnswered = new CountDownLatch(1);
            doAnswer(invocation -> {
                AddressTuple address = invocation.getArgument(1);
                if (address.equals(c.remoteAddress)) publicAnswered.countDown();
                else assertTrue(publicAnswered.await(5, TimeUnit.SECONDS));
                return address.equals(c.localAddress) && !localAvailable ? null : host();
            }).when(service).tryPollIp(any(), any());
            assertEquals(localAvailable ? c.localAddress : c.manualAddress,
                    service.parallelPollPc(c).activeAddress);
        }
    }

    @Test public void publicFallbackWorksWhenLocalAndManualFail() throws Exception {
        ComputerDetails c = host();
        c.manualAddress = new AddressTuple("100.64.10.1", 47989);
        c.remoteAddress = new AddressTuple("203.0.113.10", 47989);
        doAnswer(invocation -> c.remoteAddress.equals(invocation.getArgument(1)) ? host() : null)
                .when(service).tryPollIp(any(), any());
        assertEquals(c.remoteAddress, service.parallelPollPc(c).activeAddress);
    }
    @Test public void pinnedAddressAndPortSurviveServerUpdatesAndSkipStun() {
        ComputerDetails c = host();
        c.remoteAddress = new AddressTuple("203.0.113.10", 48089);
        c.remoteAddressPinned = true;
        ComputerDetails response = host();
        response.remoteAddress = new AddressTuple("203.0.113.11", 47989);
        response.externalPort = 47989;
        c.update(response);
        response.remoteAddress = null;
        c.update(response);
        service.refreshExternalAddress(c);
        assertEquals(new AddressTuple("203.0.113.10", 48089), c.remoteAddress);
        assertTrue(c.remoteAddressPinned);
        ComputerDetails copied = new ComputerDetails(c);
        assertTrue(copied.remoteAddressPinned);
        assertEquals(c.remoteAddress, copied.remoteAddress);
        verify(service, never()).findExternalAddress();
    }

    @Test public void offlineAddressCanBeSavedAndClearedWithoutPollingHost() throws Exception {
        Context context = RuntimeEnvironment.getApplication();
        context.deleteDatabase("computers4.db");
        ComputerDatabaseManager db = new ComputerDatabaseManager(context);
        try {
            ComputerDetails c = host();
            c.state = ComputerDetails.State.OFFLINE;
            db.updateComputer(c);
            ReflectionHelpers.setField(service, "dbManager", db);
            ((AtomicInteger)ReflectionHelpers.getField(service, "dbRefCount")).set(1);
            ReflectionHelpers.callInstanceMethod(service, "addTuple",
                    ReflectionHelpers.ClassParameter.from(ComputerDetails.class, c));
            AddressTuple address = new AddressTuple("203.0.113.10", 48089);
            assertTrue(service.setRemoteAddress(c.uuid, address));
            assertEquals(address, c.remoteAddress);
            assertTrue(c.remoteAddressPinned);
            assertEquals(address, db.getComputerByUUID(c.uuid).remoteAddress);
            assertTrue(db.getComputerByUUID(c.uuid).remoteAddressPinned);
            verify(service, never()).tryPollIp(any(), any());
            verify(service, never()).findExternalAddress();
            assertTrue(service.setRemoteAddress(c.uuid, null));
            assertNull(c.remoteAddress);
            assertFalse(c.remoteAddressPinned);
            service.refreshExternalAddress(c);
            assertEquals(new AddressTuple("203.0.113.10", 47989), c.remoteAddress);
            assertFalse(db.getComputerByUUID(c.uuid).remoteAddressPinned);
        } finally {
            db.close();
        }
    }

    @Test public void clearingLearnedAddressResetsStunRefreshDelay() {
        Context context = RuntimeEnvironment.getApplication();
        context.deleteDatabase("computers4.db");
        ComputerDatabaseManager db = new ComputerDatabaseManager(context);
        try {
            ComputerDetails c = host();
            service.refreshExternalAddress(c);
            db.updateComputer(c);
            ReflectionHelpers.setField(service, "dbManager", db);
            ((AtomicInteger)ReflectionHelpers.getField(service, "dbRefCount")).set(1);
            ReflectionHelpers.callInstanceMethod(service, "addTuple",
                    ReflectionHelpers.ClassParameter.from(ComputerDetails.class, c));
            assertTrue(service.setRemoteAddress(c.uuid, null));
            doReturn("203.0.113.11").when(service).findExternalAddress();
            service.refreshExternalAddress(c);
            assertEquals(new AddressTuple("203.0.113.11", 47989), c.remoteAddress);
            verify(service, times(2)).findExternalAddress();
        } finally {
            db.close();
        }
    }

    @Test public void onlineHostOnPreferredAddressPollsOnlyThatAddress() throws Exception {
        ComputerDetails c = host();
        c.manualAddress = new AddressTuple("100.64.10.1", 47989);
        c.remoteAddress = new AddressTuple("203.0.113.10", 47989);
        c.ipv6Address = new AddressTuple("2001:db8::1", 47989);
        c.activeAddress = c.localAddress;
        c.state = ComputerDetails.State.ONLINE;

        doAnswer(invocation -> host()).when(service).tryPollIp(any(), any());

        assertTrue(service.pollComputer(c, true));
        verify(service, times(1)).tryPollIp(same(c), eq(c.localAddress));
        verify(service, never()).tryPollIp(same(c), eq(c.manualAddress));
        verify(service, never()).parallelPollPc(any());
        verify(service, never()).parallelPollPc(any(), any());
        assertEquals(c.localAddress, c.activeAddress);
    }

    @Test public void activeAddressFailureFailsOverWithinTheSamePoll() throws Exception {
        ComputerDetails c = host();
        c.manualAddress = new AddressTuple("100.64.10.1", 47989);
        c.activeAddress = c.localAddress;
        c.state = ComputerDetails.State.ONLINE;

        doAnswer(invocation -> {
            AddressTuple addr = invocation.getArgument(1);
            return c.manualAddress.equals(addr) ? host() : null;
        }).when(service).tryPollIp(any(), any());

        assertTrue(service.pollComputer(c, true));
        assertEquals(c.manualAddress, c.activeAddress);
        // The failed active address is not polled a second time.
        verify(service, times(1)).tryPollIp(same(c), eq(c.localAddress));
        verify(service, times(1)).tryPollIp(same(c), eq(c.manualAddress));
    }

    @Test public void slowActiveAddressStartsTheOtherAddressesWithoutWaitingForIt() throws Exception {
        ComputerDetails c = host();
        c.manualAddress = new AddressTuple("100.64.10.1", 47989);
        c.activeAddress = c.localAddress;
        c.state = ComputerDetails.State.ONLINE;
        CountDownLatch manualPolled = new CountDownLatch(1);

        doAnswer(invocation -> {
            AddressTuple addr = invocation.getArgument(1);
            if (c.manualAddress.equals(addr)) {
                manualPolled.countDown();
                return host();
            }
            // The active address hangs until the other address has been polled,
            // then fails: the old parallel poll also waited for it first.
            assertTrue(manualPolled.await(5, TimeUnit.SECONDS));
            return null;
        }).when(service).tryPollIp(any(), any());

        long start = System.nanoTime();
        assertTrue(service.pollComputer(c, true));
        long elapsedMs = TimeUnit.NANOSECONDS.toMillis(System.nanoTime() - start);
        assertEquals(c.manualAddress, c.activeAddress);
        assertTrue("hedged after " + elapsedMs + " ms",
                elapsedMs >= ComputerManagerService.ACTIVE_ADDRESS_HEDGE_MS - 50 && elapsedMs < 4000);
        verify(service, times(1)).tryPollIp(same(c), eq(c.localAddress));
    }

    @Test public void onlineHostOnNonPreferredAddressStillLooksForTheLan() throws Exception {
        ComputerDetails c = host();
        c.manualAddress = new AddressTuple("100.64.10.1", 47989);
        c.activeAddress = c.manualAddress;
        c.state = ComputerDetails.State.ONLINE;

        doAnswer(invocation -> host()).when(service).tryPollIp(any(), any());

        assertTrue(service.pollComputer(c, true));
        verify(service, times(1)).parallelPollPc(same(c));
        assertEquals(c.localAddress, c.activeAddress);
    }

}
