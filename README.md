# Photophore

One hex color for every light in my PC. Black is off. A tiny Windows tray app that replaces SignalRGB:
native Win32, about 2 MB of memory, and no CPU use while idle.

<img src="docs/screenshot.png" width="307" alt="The Photophore popup, attached to its squid icon in the Windows tray. It has a hex color box, a honeycomb color picker, an Off between schedule and a Discord call color.">

> [!NOTE]
> This is built for one specific PC, not RGB hardware in general. It only talks to the three controllers
> [listed below](#what-it-controls). To use it on other hardware, start with `src/lights.cpp`.

## Use

- **Click the tray icon:** click a color in the honeycomb, or type a hex color. It applies as soon as all six
  digits are in. The short form (`F80`) applies when you press Enter or click away. Black turns the lights
  off. Arrow keys and Space also work in the honeycomb.
- **Off between:** tick it to turn the lights off every day between two times, e.g. 8:00 PM and 11:00 AM.
  Type a time (`8pm`, `8:30 PM`, `20:00`) and press Enter or click away. At the end, your color from
  before comes back, including black. A color you pick during those hours lasts until they end or
  Photophore restarts.
- **In Discord calls:** tick it to use a second color while the Discord desktop app is using the microphone.
  To choose the color, click its field, then the honeycomb, or type a hex color. It switches about 2
  seconds after a call starts or ends. During the off hours, calls stay dark unless you've picked a color.
- **Popup:** its controls take on the selected color. Text flips between black and white for contrast.
- **Icon:** a squid, white on a dark taskbar and black on a light one. Hover to see the current color.
- **Right-click:** reapply, start with Windows, exit. Exiting leaves the lights as they are.

## What it controls

| Lights | Controller | How |
| --- | --- | --- |
| 2 ARGB + 2 12V motherboard headers | ASUS Aura, USB `0B05:19AF` | HID |
| Case fans | Corsair Lighting Node CORE, USB `1B1C:0C1A` | HID |
| 2 sticks of Vengeance RGB Pro | SMBus `0x59`, `0x5B` | PawnIO driver, admin only |

Each controller has a built-in static-color mode. Photophore writes the color once and the
hardware holds it, so nothing is streamed or polled. It sets the color again at sign-in, on
resume from sleep, and when a controller is re-plugged.

The schedule uses one timer, set for the next start or end time. For calls, Windows signals a change in
its own record of microphone use (the one behind Settings > Privacy > Microphone). Photophore reads
which app and when, never the audio.

## How it stays out of the way

- The tray app runs unelevated and sleeps until you click it, the schedule is due, or microphone use changes.
- RAM needs admin rights, so a small on-demand service (`PhotophoreRam`) does only that. It
  accepts one 24-bit color, writes to the two DIMM addresses after checking they identify as
  Corsair RGB memory, and exits.
- It takes the same system-wide locks as iCUE, HWiNFO and OpenRGB before using shared buses.
- Don't run it alongside SignalRGB, which streams colors continuously and will overwrite it.

## Build and install

Needs Visual Studio Build Tools (C++) and the [PawnIO](https://pawnio.eu/) driver.

```
.\build.cmd
.\build\Photophore.exe --install
```

`--install` copies the exe to `C:\Program Files\Photophore` and registers the service.
Uninstall from Windows Settings > Apps. PawnIO is a separate entry there.

Other build targets:

- `.\build.cmd icon` redraws the app icon from `src/squid.cpp`.
- `.\build.cmd test` builds a variant that watches a pretend microphone record, for simulating calls.
- `.\build.cmd probe` builds a console tool that queries the controllers without changing them.

## Credits

Device support is based on [OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB) by Adam Honse and its
contributors, with some protocol details from the SignalRGB device plugins. `res/SmbusI801.bin` is the
signed SMBus module from [PawnIO.Modules](https://github.com/namazso/PawnIO.Modules), used unmodified.

## License

[GPL-2.0-or-later](LICENSE), the same as OpenRGB, except `res/SmbusI801.bin`, which is under the
[LGPL-2.1](res/SmbusI801-LICENSE.txt). Versions published before this change remain available under MIT.
