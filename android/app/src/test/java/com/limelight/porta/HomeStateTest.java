package com.limelight.porta;

import static org.junit.Assert.*;

import com.limelight.nvstream.http.ComputerDetails;
import com.limelight.nvstream.http.PairingManager.PairState;
import java.util.*;
import org.junit.Test;

public class HomeStateTest {
    private ComputerDetails host(
            String id, String name, ComputerDetails.State reach, PairState pair) {
        ComputerDetails c = new ComputerDetails();
        c.uuid = id;
        c.name = name;
        c.state = reach;
        c.pairState = pair;
        return c;
    }
    @Test
    public void selectionSurvivesDiscoveryReorderingAndFallsBackAfterRemoval() {
        ComputerDetails a = host("a", "torre", ComputerDetails.State.ONLINE, PairState.PAIRED),
                        b = host("b", "Portátil", ComputerDetails.State.ONLINE, PairState.PAIRED);
        HomeState state = new HomeState();
        state.select("b");
        assertSame(b, state.selection(Arrays.asList(a, b)));
        assertSame(b, state.selection(Arrays.asList(b, a)));
        assertSame(a, state.selection(Collections.singletonList(a)));
        assertNull(state.selection(Collections.emptyList()));
    }
    @Test
    public void filterIgnoresAccentsAndCaseWithoutChangingSelection() {
        ComputerDetails a = host("a", "Portátil MSI", ComputerDetails.State.ONLINE,
                                PairState.PAIRED),
                        b = host("b", "torre", ComputerDetails.State.OFFLINE, PairState.PAIRED);
        List<ComputerDetails> all = Arrays.asList(a, b);
        HomeState state = new HomeState();
        state.select("b");
        assertEquals(Collections.singletonList(a), HomeState.filter(all, "PORTATIL", c -> c.name));
        assertSame(b, state.selection(all));
        assertTrue(HomeState.filter(all, "ninguno", c -> c.name).isEmpty());
    }
    @Test
    public void reachabilityAndPairingMapToOnlyValidDoorStates() {
        assertEquals(DoorState.OFF,
                DoorState.forComputer(
                        host("a", "", ComputerDetails.State.OFFLINE, PairState.PAIRED)));
        assertEquals(DoorState.SEARCH,
                DoorState.forComputer(
                        host("a", "", ComputerDetails.State.UNKNOWN, PairState.PAIRED)));
        assertEquals(DoorState.DASHED,
                DoorState.forComputer(
                        host("a", "", ComputerDetails.State.ONLINE, PairState.NOT_PAIRED)));
        assertEquals(DoorState.OPEN,
                DoorState.forComputer(
                        host("a", "", ComputerDetails.State.ONLINE, PairState.PAIRED)));
    }
    @Test
    public void captureStatesDoNotReportUnsupportedDevicesAsCapturing() {
        assertEquals(CaptureState.UNSUPPORTED, CaptureState.microphone(false, false));
        assertEquals(CaptureState.OFF, CaptureState.microphone(true, true));
        assertEquals(CaptureState.ON, CaptureState.microphone(true, false));
        assertEquals(CaptureState.UNAVAILABLE, CaptureState.camera(true, true, true));
        assertEquals(CaptureState.OFF, CaptureState.camera(true, false, false));
        assertEquals(CaptureState.ON, CaptureState.camera(true, true, false));
        assertEquals(0xFFFFC21A, CaptureState.UNAVAILABLE.color());
    }
    @Test
    public void wakeFeedbackEndsOnDiscoveryFailureCancellationOrTimeout() {
        ComputerDetails c =
                host("sleeping", "Oficina", ComputerDetails.State.OFFLINE, PairState.PAIRED);
        HomeState state = new HomeState();
        state.markWaking(c.uuid, 1000);
        assertTrue(state.waking(c, 2000));
        assertTrue(state.waking(c, 30999));
        assertFalse(state.waking(c, 31000));
        state.markWaking(c.uuid, 40000);
        c.state = ComputerDetails.State.ONLINE;
        assertFalse(state.waking(c, 40001));
        c.state = ComputerDetails.State.OFFLINE;
        state.markWaking(c.uuid, 50000);
        state.cancelWaking(c.uuid);
        assertFalse(state.waking(c, 50001));
    }

    @Test
    public void projectedDoorMatchesTheReferenceAndKeepsItsFootAtTheOpening() {
        DoorGeometry g = new DoorGeometry(134, 26, 192, 280, 70, false);
        assertEquals(230, g.cx, .001);
        assertEquals(139.0526, g.bx, .001);
        assertEquals(33.47368, g.bt, .001);
        assertEquals(274.10526, g.bf, .001);
        assertTrue(g.edgeBottom[0] < g.cx);
        assertTrue(g.edgeBottom[1] < g.bf);
        DoorGeometry closed = new DoorGeometry(134, 26, 192, 280, 0, false);
        assertEquals(closed.bf, closed.edgeBottom[1], .001);
        DoorGeometry larger = new DoorGeometry(10, 40, 360, 880, 88, false);
        assertEquals(880, larger.floor, .001);
        assertEquals(360, larger.ow, .001);
    }
}
