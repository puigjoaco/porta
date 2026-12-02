// g++ -std=c++17 -UNDEBUG tests/input_health_test.cpp -o /tmp/input-health && /tmp/input-health
#include "../app/streaming/input/capturerecovery.h"
#include "../app/streaming/input/touchpadmotion.h"
#include <cassert>
#include <iostream>

static void rawUntil(CaptureRecovery& c, uint32_t start, uint32_t contact)
{
    for (unsigned i = 0; i <= 6; ++i) c.activity(start + i * 1000, contact);
}

int main()
{
    CaptureRecovery c;
    c.setIntent(true, 0);
    for (unsigned t = 1000; t < 60000; t += 1000) {
        c.keyboard(t, 1, true);
        assert(!c.missingPointer(t, true) && !c.recoverStall(t, true));
    }
    c.keyboard(60000, 0, false);
    // A DWT-suspect contact remains suspect after the key is released, until
    // another contact begins. No attempt claims to repair compositor DWT.
    rawUntil(c, 59900, 59900);
    assert(c.missingPointer(65900, true) && c.typingSuppressed(65900));
    assert(!c.recoverStall(65900, true));
    c.mouseReceived(66000);
    assert(!c.typingSuppressed(66000));
    rawUntil(c, 67000, 67000);
    assert(c.recoverStall(73000, true));
    assert(!c.recoverStall(103000, true));
    c.mouseReceived(103000);
    assert(!c.stallRecovered);
    // One touch after a long idle is not a stall; stale raw activity expires.
    c.activity(200000, 200000);
    assert(!c.stalled(200000, true) && !c.stalled(210000, true));
    rawUntil(c, 220000, 220000);
    assert(!c.stalled(226000, false) && c.stalled(226000, true));
    c.setIntent(false, 226000);
    assert(!c.recoverStall(226000, true));
    c.setIntent(true, UINT32_MAX - 6000);
    rawUntil(c, UINT32_MAX - 5000, UINT32_MAX - 5000);
    assert(c.recoverStall(999, true));

    // Contact starts while typing, another key follows, motion begins after
    // release: the overlap must stay DWT-suspect (no unsigned wrap).
    CaptureRecovery o;
    o.setIntent(true, 300000);
    o.keyboard(300000, 1, true);
    o.keyboard(300500, 1, true);
    o.keyboard(300600, 0, false);
    rawUntil(o, 302000, 300200);
    assert(o.missingPointer(308000, true) && o.typingSuppressed(308000));
    assert(!o.recoverStall(308000, true));
    // A new burst after the contact began must not hide the earlier overlap.
    CaptureRecovery q;
    q.setIntent(true, 300000);
    q.keyboard(300000, 1, true);
    q.keyboard(300500, 1, true);
    q.keyboard(302000, 1, true);
    q.keyboard(302100, 0, false);
    rawUntil(q, 304000, 300200);
    assert(q.missingPointer(310000, true) && q.typingSuppressed(310000));
    assert(!q.recoverStall(310000, true));
    // A contact that began between bursts is not typing-suppressed.
    CaptureRecovery g;
    g.setIntent(true, 400000);
    g.keyboard(400000, 1, true);
    g.keyboard(400100, 0, false);
    g.keyboard(405000, 1, true);
    g.keyboard(405100, 0, false);
    rawUntil(g, 410000, 402500);
    assert(g.recoverStall(416000, true));

    TouchpadMotion motion;
    auto e = [&](unsigned type, unsigned code, int value) { return motion.event(type, code, value); };
    e(EV_KEY, BTN_TOUCH, 1); e(EV_KEY, BTN_TOOL_FINGER, 1);
    e(EV_ABS, ABS_X, 100); e(EV_ABS, ABS_Y, 100);
    assert(!e(EV_SYN, SYN_REPORT, 0)); // Contact placement.
    e(EV_ABS, ABS_PRESSURE, 30);
    assert(!e(EV_SYN, SYN_REPORT, 0)); // Pressure only.
    e(EV_ABS, ABS_X, 100);
    assert(!e(EV_SYN, SYN_REPORT, 0)); // Identical coordinates.
    e(EV_ABS, ABS_X, 110);
    assert(e(EV_SYN, SYN_REPORT, 0));
    e(EV_KEY, BTN_TOOL_FINGER, 0); e(EV_KEY, BTN_TOOL_DOUBLETAP, 1);
    e(EV_ABS, ABS_Y, 120);
    assert(!e(EV_SYN, SYN_REPORT, 0)); // Scroll/gesture, no pointer expected.
    e(EV_KEY, BTN_TOOL_DOUBLETAP, 0); e(EV_KEY, BTN_TOOL_FINGER, 1);
    assert(!e(EV_SYN, SYN_REPORT, 0)); // New single-finger baseline.
    e(EV_ABS, ABS_Y, 130);
    assert(e(EV_SYN, SYN_REPORT, 0));
    e(EV_SYN, SYN_DROPPED, 0); e(EV_ABS, ABS_Y, 140);
    assert(!e(EV_SYN, SYN_REPORT, 0));
    e(EV_KEY, BTN_TOUCH, 0);
    assert(!e(EV_SYN, SYN_REPORT, 0));
    e(EV_KEY, BTN_TOUCH, 1); e(EV_ABS, ABS_Y, 150);
    assert(!e(EV_SYN, SYN_REPORT, 0));
    e(EV_ABS, ABS_Y, 160);
    assert(e(EV_SYN, SYN_REPORT, 0));
    std::cout << "Input health: keyboard/DWT contact, sustained raw vs SDL motion, one recovery per episode, idle/focus/wrap, evdev frame filtering passed\n";
}
