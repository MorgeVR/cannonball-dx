# CannonBall DX VR on PC (OpenXR)

`cannonball-dx-vr.exe` runs CannonBall DX in a PC VR headset, with the same
features as the Meta Quest version: 3D big screen or arcade cabinet view,
steering with the VR controllers like a wheel, and the VR settings page.

The normal `cannonball-dx.exe` (separate download) is unchanged: a flat or
side-by-side 3D game for monitors, TVs and apps such as Virtual Desktop's
desktop view.

## Requirements

- Windows 10 or 11, a Direct3D 11 graphics card.
- An OpenXR runtime for your headset, set as the active OpenXR runtime:
  - **Meta Quest via Link / Air Link**: the Meta Horizon Link app.
  - **Virtual Desktop**: start VR games with *VDXR* (Virtual Desktop's
    OpenXR runtime) or through SteamVR.
  - **SteamVR** (Valve Index, HTC Vive, others).
  - **Windows Mixed Reality** headsets: the Windows MR OpenXR runtime.
- Your own OutRun ROMs in the `roms` folder, as for the PC version.

## Playing

1. Unzip the package into its own folder and copy your ROMs into `roms`.
2. Start your headset's PC VR software (Link, Virtual Desktop, SteamVR).
3. Run `cannonball-dx-vr.exe`. The game appears in the headset; the desktop
   window shows a copy of the game.

If no headset or runtime is found, the game starts normally on the monitor.

### Updating

Unzip the new version **over your existing folder** and let it replace the
files. Your settings and wheel/controller mappings live in `config.xml`, which
the package doesn't contain, so they are kept. (The defaults ship as
`res/config.xml` and are only copied to `config.xml` on first run.) Builds
before 1.0.1 did ship a `config.xml`, so back yours up once before installing
an update over one of those.

## Controls

![VR controls](controls-vr.svg)

The picture shows Quest Touch controllers; other controllers map as follows:

| Controller | Quest Touch | Valve Index | Vive / Windows MR |
|---|---|---|---|
| Hold wheel | Grip | Grip | Grip |
| Accelerate / brake | Right / left trigger | Right / left trigger | Right / left trigger |
| Gear | A / X | A (right) / A (left) | Trackpad click |
| View / back | B | B (right) | Right menu button |
| Start | Y | B (left) | - |
| Menu | Right thumbstick click (or left menu button) | Left or right thumbstick click | Left menu button (WMR: right thumbstick click) |
| Menus | Thumbsticks | Thumbsticks | Trackpads / thumbsticks |

Racing wheels (with force feedback), pedals, shifters, gamepads and the
keyboard work as in the normal PC version, set up in the CannonBall DX
controls menu. The VR controllers take over only while you use them
(holding the wheel, a trigger or the thumbstick) and hand control back to
the real wheel a moment after you let go. The cabinet's wheel and the
floating wheel follow whichever you drive with.

## Arcade cabinet

Put the cabinet model zip (see [QUEST-VR.md](QUEST-VR.md#arcade-cabinet-view))
in the game folder, next to `cannonball-dx-vr.exe`, then choose
**Video > VR SETTINGS > VIEW > CABINET**. Your own `wheel.bmp` also goes in
the game folder.

## Skybox

A 360-degree panorama (`.exr`, `.hdr`, or `skybox.jpg`/`.png`) next to
`cannonball-dx-vr.exe` can replace the dark background: see
[QUEST-VR.md](QUEST-VR.md#skybox-360-degree-background).

## Settings

All VR settings are in **Video > VR SETTINGS** and in `config.xml` (see
[QUEST-VR.md](QUEST-VR.md#settings)). The refresh rate is set in your
headset's PC software instead. The Blargg CRT filter is not available in VR.

## Network lamp output

CannonBall DX can send cabinet lamp states to output software (see
`EXTERNAL_OUTPUTS.md`) over TCP port 8000. In the PC VR package this is off
by default, so Windows does not ask for firewall access. To turn it on, set
`<network>1</network>` in the `<outputs>` block of `config.xml`.

## Troubleshooting

- **The picture is upside down in the headset**: set
  `<pc_flip>0</pc_flip>` in the `<vr>` section of `config.xml`.
- **The game starts on the monitor only**: check that your headset's PC VR
  software is running and is the active OpenXR runtime.
- **Laptops with two graphics chips**: let Windows run
  `cannonball-dx-vr.exe` on the dedicated GPU (Settings > Display >
  Graphics), the one the headset uses.
- Run `cannonball-dx-vr.exe` from a command prompt to see messages starting
  with `VR:`, which say what the VR part found and did.
