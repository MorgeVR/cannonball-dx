package com.morgevr.cannonballdx;

import org.libsdl.app.SDLActivity;

/**
 * CannonBall DX for Meta Quest. SDL runs the game (audio, input, timing);
 * the native code renders to the headset through OpenXR.
 *
 * Game files live in the "CannonBallDX" folder in the headset's shared
 * storage; the native code asks for the file permission at start.
 */
public class CannonballActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        // Last entry holds SDL_main.
        return new String[] { "SDL2", "cannonball-dx" };
    }
}
