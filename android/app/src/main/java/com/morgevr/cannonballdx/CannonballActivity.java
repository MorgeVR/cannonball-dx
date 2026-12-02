package com.morgevr.cannonballdx;

import org.libsdl.app.SDLActivity;

/**
 * CannonBall DX for Meta Quest. SDL runs the game (audio, input, timing);
 * the native code renders to the headset through OpenXR.
 */
public class CannonballActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        // Last entry holds SDL_main.
        return new String[] { "SDL2", "cannonball-dx" };
    }
}
