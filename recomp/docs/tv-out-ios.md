# TV out on iPhone / iPad (iOS 27)

The game renders to a connected TV (USB-C / HDMI cable or AirPlay) at the TV's own resolution, instead of iOS
mirroring the device. The device shows "Outputting to TV", then goes black. Code: `runtime/ui/tvout_ios.mm`
(about 500 lines, no game-specific parts). The same approach is used by the nxnative MKW build
(`dm/ios/Sources/front_ios.m`, `DmTVSceneDelegate`).

## How iOS hands an app the TV

- **iOS 27 needs a scene accessory.** A view controller that stays on the device registers
  `UISceneAccessory.externalNonInteractiveSceneAccessoryWithConfiguration:` with a `UISceneConfiguration` for the role
  `UIWindowSceneSessionRoleExternalDisplayNonInteractive` and its own scene delegate class. Without the registration
  the TV stays a mirror, or on iPadOS an extended desktop, and the app never sees it. Before iOS 27 the Info.plist
  role or the app delegate's `configurationForConnectingSceneSession` was enough.
- **SDL answers every scene session with its own delegate**, which would start `main` again. A constructor swizzles
  `SDLUIKitSceneDelegate application:configurationForConnectingSceneSession:options:` so that any role other than
  `UIWindowSceneSessionRoleApplication` gets the TV delegate.
- **iPad only: remove `UIRequiresFullScreen`.** With it, iPadOS never offers the TV.

## Moving the game

- **The pad window owns the registration.** It's a black `UIWindow` on the device's scene, one level below SDL's
  window. It never moves, so the registration stays on the device.
- **The game window moves to the TV.** When the TV's scene connects, set SDL's own `UIWindow.windowScene` to the
  TV's scene and its frame to the scene's bounds. SDL, the menu and the game all then see a TV-shaped window, so
  nothing in the renderer needs to know.
- **Unplugging moves it back.** When the TV's scene disconnects, set `windowScene` back to the app's scene and call
  `makeKeyAndVisible` on the game window.
- **The TV scene going away isn't the app quitting.** The app's "scene disconnected means quit" check must look
  only at the app's own scene role.
- **Catch drift.** A tick a few times a second puts the window back if UIKit or SDL moved or rescaled it.

## Resolution and refresh

- **Use the TV's display mode for its size.** iOS 27 reports a 4K TV as 3840x2160 points at 2x, which would mean
  an 8K drawable. Use `screen.currentMode.size` (the real pixels), oriented to the bounds, at most 2160 lines
  (`RECOMP_TV_MAX_LINES`).
- **Set the drawable size directly.** Set the Metal view's `contentScaleFactor` to `pixels / points`, then set
  `CAMetalLayer.drawableSize`. Code that asks SDL for the window's pixel size must go through `ui_window_pixels`,
  because SDL computes bounds × scale.
- **Wide view follows automatically.** It's sized from the drawable, so a 16:9 TV gets a 16:9 view.
- **Frame pacing uses the TV's refresh rate.** Frame generation paces to `screen.maximumFramesPerSecond`, usually
  60 Hz, instead of the device's 120 Hz.
- **Size the menu to the picture.** On the TV the menu skips the touch-screen limits in points.

## The device while on the TV

- **What it shows.** "Outputting to TV" and a Menu button, which fade to black after 6 s. Any touch shows them
  again for 4 s.
- **Touches.** They go to SDL for the window on the TV, normalised, so the device's screen maps onto the TV's
  picture and the on-screen controls drawn on the TV can be played by position.
- **Trackpad, mouse and keys.** These are forwarded too. The pad window becomes first responder and passes on its
  key presses.
- **Controllers.** The pad window carries a `GCEventInteraction`, the same as SDL's windows.

## Diagnosing

Lines starting with `[tv]` in the log cover screens, scenes, the accessory's availability and every move.
`RECOMP_TV_OUT=0` turns the feature off.

## Known limits

- **4K over AirPlay.** In MKW the TV went black and the GPU slowed with a 4K drawable. If that happens here, set
  `RECOMP_TV_MAX_LINES=1080`.
- **iOS 26 and earlier.** The swizzled config hook covers them, but this hasn't been tested on a device.
