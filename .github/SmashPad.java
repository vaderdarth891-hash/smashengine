package org.libsdl.app;

public class SmashPad {
    private static final int ID = 9999;
    private static boolean added;
    public static void taunt(boolean down) {
        stick(0, 0);
        if (down) SDLControllerManager.onNativePadDown(ID, 19, 0);
        else SDLControllerManager.onNativePadUp(ID, 19, 0);
    }
    public static void stick(float x, float y) {
        if (!added) {
            SDLControllerManager.nativeAddJoystick(ID, "Touch Pad", "smashtouchpad",
                0, 0, 0x7FFF, 4, 15, 0, false, false, false, false);
            added = true;
        }
        SDLControllerManager.onNativeJoy(ID, 0, x);
        SDLControllerManager.onNativeJoy(ID, 1, y);
    }
}
