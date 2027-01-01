#define JUCE_GUI_BASICS_INCLUDE_XHEADERS 1
#include <catch2/catch_test_macros.hpp>
#include "ui/PaintNow.h"

#if JUCE_LINUX || JUCE_BSD
TEST_CASE ("A key already read by Xlib is delivered after painting without another input event", "[ui][transport]")
{
    struct Target final : juce::Component
    {
        bool keyPressed (const juce::KeyPress& key) override
        {
            if (key == juce::KeyPress::spaceKey)
                ++presses;
            return true;
        }
        int presses = 0;
    } target;

    target.setSize (160, 80);
    target.setWantsKeyboardFocus (true);
    target.addToDesktop (juce::ComponentPeer::windowIsTemporary);
    target.setVisible (true);
    target.toFront (true);
    target.grabKeyboardFocus();
    auto* loop = juce::MessageManager::getInstance();
    loop->runDispatchLoopUntil (100);

    auto* display = juce::XWindowSystem::getInstance()->getDisplay();
    REQUIRE (display != nullptr);
    {
        juce::XWindowSystemUtilities::ScopedXLock lock;
        auto* x11 = juce::X11Symbols::getInstance();
        XEvent event {};
        event.xkey.type = 2; // X11 KeyPress (JUCE undefines the macro)
        event.xkey.display = display;
        event.xkey.window = (::Window)(juce::pointer_sized_uint)target.getWindowHandle();
        event.xkey.root = x11->xDefaultRootWindow (display);
        event.xkey.keycode = x11->xKeysymToKeycode (display, XK_space);
        event.xkey.same_screen = True;
        x11->xSendEvent (display, event.xkey.window, False, KeyPressMask, &event);
        event.xkey.type = KeyRelease;
        x11->xSendEvent (display, event.xkey.window, False, KeyReleaseMask, &event);
        x11->xSync (display, False);
        REQUIRE (x11->xEventsQueued (display, QueuedAlready) >= 2);
    }

    spinus::ui::checkWindowEvents();
    CHECK (target.presses == 0); // never inside a paint or timer callback
    loop->runDispatchLoopUntil (120);
    CHECK (target.presses == 1);
}
#endif
