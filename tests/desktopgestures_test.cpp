#include "../app/streaming/input/swiperecognizer.h"
#include <cassert>
#include <iostream>

int main()
{
    using A = ThreeFingerSwipe::Action;
    ThreeFingerSwipe swipe(2000, 1000);
    swipe.x(1000); swipe.y(800); swipe.y(400);
    assert(swipe.sync() == A::None); // No three-finger contact.
    swipe.fingers(true); swipe.x(1000); swipe.y(800);
    swipe.x(1010); swipe.y(700);
    assert(swipe.sync() == A::None); // Below the threshold.
    swipe.y(600);
    assert(swipe.sync() == A::Restore); // Up restores fullscreen.
    swipe.y(300);
    assert(swipe.sync() == A::None); // Only once per contact.
    swipe.fingers(false);
    swipe.fingers(true); swipe.x(1000); swipe.y(300); swipe.y(500);
    assert(swipe.sync() == A::Minimize); // Down minimizes.
    swipe.fingers(true); swipe.x(500); swipe.y(300); swipe.x(1500); swipe.y(500);
    assert(swipe.sync() == A::None); // Horizontal/diagonal swipe.
    swipe.reset(); swipe.y(900);
    assert(swipe.sync() == A::None); // Dropped input cannot produce a gesture.
    ThreeFingerSwipe invalid(0, 0);
    invalid.fingers(true); invalid.y(0); invalid.y(900);
    assert(invalid.sync() == A::None);
    std::cout << "Three-finger swipe state tests passed\n";
}
