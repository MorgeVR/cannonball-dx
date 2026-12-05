# CannonBall DX VR for Meta Quest

A standalone build of CannonBall DX for Meta Quest headsets (Quest 3 and
3S, also Quest 2 and Pro). The game appears on a large 3D screen in front of
you, using the layered stereo 3D described in `STEREO-3D.md`, and you drive
with the controllers held like a steering wheel.

## Install

1. **Enable Developer Mode** on the headset (free): create a Meta developer
   account / organisation, then turn on Developer Mode for the headset in
   the Meta Horizon phone app (Devices > Headset settings > Developer Mode).
2. **Install the APK** `CannonBallDX-VR.apk` with SideQuest or Meta Quest
   Developer Hub, or `adb install -r CannonBallDX-VR.apk`.
3. Start **CannonBall DX VR** from **Unknown Sources** in the app library.
   The first time, the headset asks whether the app may access files:
   choose **Allow**. The game then creates the folder **`CannonBallDX`**
   (with `roms` inside) at the top of the headset's storage.
4. **Copy your ROMs**: your own OutRun Revision B ROMs, for example a MAME
   `outrun.zip` (leave it zipped), go into

   `CannonBallDX/roms/`

   Copy with WinSCP (or another SFTP/FTP server app on the headset), a file
   manager on the headset, SideQuest, or a USB cable. Then start the game
   again.

Without ROMs the app shows where to copy them and closes.

The `CannonBallDX` folder holds everything you add or change: `roms/`, the
cabinet model zip, `wheel.bmp`, `config.xml` and `cannonball.log`. It stays
when the app is updated or uninstalled.

If file access is not allowed, the game uses its private folder
`Android/data/com.morgevr.cannonballdx/files/` instead, which only USB and
SideQuest can reach. You can allow it later in the headset's Settings
(Apps > CannonBall DX VR > Permissions). On the first start with access,
the game copies what is in its private folder over to `CannonBallDX`.

## Controls

![Meta Quest controls](controls-quest.svg)

| Control | Action |
| ------- | ------ |
| **Both grips + turn your hands** | Two-handed steering: turn like a real wheel |
| **One grip + twist your wrist** | One-handed steering (either hand) |
| Left thumbstick (no grip held) | Steering |
| Right trigger | Accelerate |
| Left trigger | Brake |
| A / X | Gear (follows the game's gear setting; with two-button gears, X = low, A = high) |
| B | Change view; Back in menus |
| Y | Start |
| Right thumbstick click, or left menu button (≡) | CannonBall menu |
| Thumbsticks | Move around menus; A selects |
| Hold the Meta button | Recentre the screen |

Steering is relative: wherever your hands are when you squeeze the grips,
the wheel stays where it was and follows your movement from there. You can
let go with one hand, or swap hands, without the steering jumping.
Released, the wheel returns to the centre.

## Arcade cabinet view

You can sit in a 3D OutRun Deluxe sit-down cabinet: the game plays on the
cabinet's own monitor (still in 3D), and the cabinet's steering wheel turns
with yours. The cabinet model is not included with the game. It is a free
fan-made model you download yourself:

1. Open [OutRun Deluxe Type on 3D Warehouse](https://3dwarehouse.sketchup.com/model/1c4609bc-4f32-4b63-bb1d-83d9770686f3/OutRun-Deluxe-Type)
   (a free Trimble account is needed to download).
2. Click **Download** and choose the **Collada** (.dae) option, which comes as a zip.
3. Copy the zip, unchanged, into the `CannonBallDX` folder on the Quest
   (not into `roms`). Any file name is fine.
4. Start the game, open **Video → VR SETTINGS** and set **VIEW** to
   **CABINET**.

The first start after adding the zip converts the model (a few seconds; the
row shows `VIEW CABINET - LOADING` meanwhile). The result is kept as
`cabinet.cache`, so later starts are quick. Delete the zip to remove the
cabinet.

You start in the driver's seat, at the position of your head when the game
starts. Sit down before starting, or hold the Meta button to recentre. Use
**SEAT HEIGHT** and **SEAT FORWARD** in VR SETTINGS to fine-tune where you
sit. If the cabinet is not smooth, try a lower refresh rate (90 Hz).

## Skybox (360-degree background)

Instead of the dark background you can be surrounded by a 360-degree
panorama, behind both the big screen and the arcade cabinet:

1. Get an equirectangular panorama, for example a free one from
   [Poly Haven](https://polyhaven.com/hdris) (public domain). Download it as
   **EXR** or **HDR** at **4k** (1k and 2k look blurry in a headset). On PC
   VR, 8k is used at full detail; the Quest shrinks larger images to 4k.
2. Copy it into the `CannonBallDX` folder (PC: next to
   `cannonball-dx-vr.exe`). The first `.exr` or `.hdr` file there (by name)
   is used; a file named `skybox.exr` / `.hdr` / `.jpg` / `.png` always wins.
3. In **Video > VR SETTINGS** set **BACKGROUND** to **SKYBOX**. **SKY
   ROTATION** turns the panorama, **SKY BRIGHTNESS** adjusts it.

## Settings

In the headset, open the menu and go to **Video → VR SETTINGS**: view
(screen or arcade cabinet), seat position, screen distance, size and height,
swap eyes, refresh rate, and the wheel's visibility, position, size, tilt and
turn amounts. Push the stick left/right (or press A) to change a value;
changes apply at once and are saved. The wheel stays visible on this page so
you can place it.

The VR page has sub-pages for the big screen and the steering wheel.
The Blargg CRT filter is not available on the Quest.

The 3D depth and pop-out are in the menu under Settings > Video >
Video Enhancements, as on the PC. All VR settings are also in `config.xml`
in the `CannonBallDX` folder:

| Setting | Default | Meaning |
| ------- | ------- | ------- |
| `video.vr.view` | 0 | 0 = big screen, 1 = arcade cabinet (see below) |
| `video.vr.rumble` | 2 | Controller rumble: 0 off, 1 low, 2 medium, 3 high |
| `video.vr.rumble_engine` | 1 | Faint engine vibration rising with speed (0 = off) |
| `video.vr.sky` | 0 | Background: 0 = dark, 1 = skybox panorama |
| `video.vr.sky_yaw` | 0 | Skybox rotation, degrees |
| `video.vr.sky_brightness` | 100 | Skybox brightness, percent |
| `video.vr.room_light` | 2 | Cabinet view: room lighting, 0 (dark) to 4 (bright) |
| `video.vr.seat_height` | 0 | Cabinet view: raise (+) or lower (-) your eyes in the seat, cm |
| `video.vr.seat_forward` | 0 | Cabinet view: move your eyes forward (+) or back (-), cm |
| `video.vr.screen_distance` | 300 | Screen distance, cm |
| `video.vr.screen_width` | 400 | Screen width, cm |
| `video.vr.screen_height` | -15 | Screen centre height relative to eye level, cm |
| `video.vr.refresh` | 120 | Headset refresh rate, Hz (the highest offered rate at or below this) |
| `video.vr.wheel_lock` | 90 | Two-handed: wheel rotation for full lock, degrees |
| `video.vr.wheel_lock_one_hand` | 70 | One-handed: wrist twist for full lock, degrees |
| `video.vr.wheel_show` | 1 | Show the steering wheel in front of you while driving (0 = hide) |
| `video.vr.wheel_distance` | 42 | Wheel distance in front of you, cm |
| `video.vr.wheel_height` | -32 | Wheel height relative to your eyes, cm |
| `video.vr.wheel_size` | 36 | Wheel diameter, cm |
| `video.vr.wheel_tilt` | 25 | Wheel tilt (top away from you), degrees |

### Custom wheel picture

The wheel is a picture (`res/vr_wheel.bmp`). To use your own,
put a square 32-bit BMP with transparency named `wheel.bmp` in the
`CannonBallDX` folder. The wheel turns with
your steering, so keep the wheel centred in the picture.
`tools/cut_wheel.py` cuts a wheel out of a photo on a plain light background.
| `video.vr.swap_eyes` | 0 | 1 swaps the left and right images, if the depth looks inside-out |

At 120 Hz each 60 fps game frame is shown for exactly two headset frames,
the smoothest option. The game pauses while the Quest menu is open.

The VR build uses the stereo mode "top and bottom" internally, which keeps
the full horizontal detail for each eye; the other modes also work. The
engine resolution can't be changed while the app is running in VR yet.

## Troubleshooting

`cannonball.log` in the `CannonBallDX` folder has the game's log. Attach it to
reports.

## Building

The APK is built by GitHub Actions (`.github/workflows/quest-build.yml`) on
the `quest-vr` branch. Locally: Android SDK with NDK 29, CMake 3.31 and
Java 17, then

```
git clone --depth 1 -b release-2.30.12 https://github.com/libsdl-org/SDL.git android/SDL
cd android && gradle assembleRelease
```

Official releases are signed with the project's private key, held as the
GitHub secrets `CB_KEYSTORE_BASE64` (the keystore, base64) and
`CB_KEYSTORE_PASSWORD`. Builds without them (forks, local builds) are signed
with Android's debug key: they install fine, but cannot update a release
install (uninstall it first; the `CannonBallDX` folder is kept). Locally,
set `CB_KEYSTORE` (path) and `CB_KEYSTORE_PASSWORD` to sign with your own
key (alias `cannonballdx`, or set `CB_KEY_ALIAS` / `CB_KEY_PASSWORD`).
