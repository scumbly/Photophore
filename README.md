# Photophore

A tiny Windows tray app that replaces SignalRGB if all you want is one steady color. No network access, no CPU use while idle. 

<img src="docs/screenshot.png" width="296" alt="The Photophore popup. It has a hex color box, a honeycomb color picker, an Off between schedule, a Discord call color and a status line.">

> [!NOTE]
> The [device drivers](#what-it-controls) come from OpenRGB and cover well over 1,000 devices, but I only own
> three of them. The rest have only been run against simulated hardware here. 

## Use

- **Click the tray icon:** click a color in the honeycomb, or type a hex color. It applies as soon as all six
  digits are in. The short form (`F80`) applies when you press Enter or click away. Black turns the lights
  off. Arrow keys and Space also work in the honeycomb.
- **Off between:** tick it to turn the lights off every day between two times, e.g. 8:00 PM and 11:00 AM.
  Type a time (`8pm`, `8:30 PM`, `20:00`) and press Enter or click away. The lights stay off for
  all of that time. If you pick a color during it, that's the color they come back in when it ends.
- **While on Discord calls:** tick it to use a second color while the Discord desktop app is using the microphone.
  To choose the color, click its field, then the honeycomb, or type a hex color. It switches about 2
  seconds after a call starts or ends. During the off hours, calls stay dark too.
- **Popup:** its controls take on the selected color. Text flips between black and white for contrast.
- **Right-click:** see which lights were found, look for lights again, start with Windows, exit.
  Exiting leaves the lights as they are, except the few that need the PC to keep talking to them.

## What it controls

Almost everything [OpenRGB](https://openrgb.org/devices.html) does, using its drivers:

| Lights | Examples |
| --- | --- |
| Motherboards and ARGB headers | ASUS Aura, MSI Mystic Light, Gigabyte RGB Fusion, ASRock Polychrome, EVGA |
| Memory | Corsair, G.Skill and other ENE-based RAM, Kingston Fury, HyperX, Crucial, Patriot Viper, T-Force |
| Graphics cards | ASUS, MSI, Gigabyte, EVGA, Zotac, Palit, PNY, Galax, Sapphire, PowerColor, NVIDIA and Intel's own |
| Fans, hubs and coolers | Corsair iCUE Link, Commander and Lighting Node, NZXT, Lian Li, Cooler Master, Thermaltake, EK, Nollie |
| Keyboards, mice, headsets, mats | Razer, Logitech, Corsair, SteelSeries, HyperX, Roccat, Wooting, Ducky, Keychron, Redragon |
| Laptops, monitors, cases, SSDs | Alienware, Lenovo Legion, ASUS ROG and TUF, MSI, HP Omen, LG, AOC, Seagate |
| Network lights and LED strips | Govee, Nanoleaf, LIFX, WiZ, Yeelight, Kasa, Elgato, WLED (over E1.31 or DDP). [List them first](#network-lights-and-led-strips) |

Not supported: Philips Hue (its libraries' licenses conflict with OpenRGB's), and anything OpenRGB
doesn't support. Support varies by model, so a listed brand doesn't mean every product it makes.
Lights that can only be one color are turned on, or off for black.

Where a light has its own steady-color mode, Photophore writes the color once and the hardware holds it.
A few devices, such as Corsair iCUE Link and many HyperX and Thermaltake products, forget the color unless
the PC keeps talking to them. For those, and only those, a helper process stays running. Some devices save
each color to their own memory, which wears a little with every write. For those it waits until you've settled on a
color, and skips any they already have. **Find lights and reapply** writes it regardless.

It sets the color again at sign-in, on resume from sleep, and when a USB device is plugged in. Finding
lights can take several seconds, longer if a wireless keyboard or mouse is asleep. After that, changes are quick.

### Network lights and LED strips

These can't be detected, so list them in `%APPDATA%\Photophore\devices.json`, then right-click the anglerfish and
choose **Find lights and reapply**. The format is the same as in OpenRGB's settings file:

```json
{
  "GoveeDevices":      { "devices": [ { "ip": "192.168.1.20" } ] },
  "LIFXDevices":       { "devices": [ { "ip": "192.168.1.21", "name": "Desk lamp" } ] },
  "PhilipsWizDevices": { "devices": [ { "ip": "192.168.1.22" } ] },
  "NanoleafDevices":   { "devices": [ { "ip": "192.168.1.23", "port": 16021, "auth_token": "..." } ] },
  "DDPDevices":        { "devices": [ { "name": "WLED strip", "ip": "192.168.1.24", "num_leds": 60 } ] },
  "LEDStripDevices":   { "devices": [ { "name": "Arduino strip", "port": "COM3", "baud": 115200, "num_leds": 60 } ] }
}
```

Also accepted: `YeelightDevices`, `KasaSmartDevices`, `ElgatoKeyLightDevices`, `ElgatoLightStripDevices`,
`E131Devices`, `DMXDevices`, `EspurnaDevices`, `QMKOpenRGBDevices` and `QMKVialRGBDevices`.

## How it stays out of the way

- The tray app runs unelevated and sleeps until you click it, the schedule is due, microphone use changes
  or a USB device is plugged in. The schedule uses one timer, set for the next start or end time.
- For calls, Windows signals a change in its own record of microphone use (the one behind Settings > Privacy >
  Microphone). Photophore reads which app and when, never the audio.
- OpenRGB's drivers live in a separate program, `PhotophoreDevices.exe`. It runs only to set a color, then
  leaves, unless a light needs it to stay. If one driver crashes or gets stuck, it is left out and the
  rest carry on. If the helper itself ends while a light still needs it, Photophore starts it again.
- Memory, some motherboards and some SSDs need admin rights. An on-demand service (`PhotophoreRam`) sets
  those and exits. All it accepts from other programs is one 24-bit color. It looks for devices once after
  Windows starts, then runs only the drivers that found some. Being asked for the same color again makes it look anew.
- It takes the same system-wide locks as iCUE, HWiNFO and OpenRGB before using shared buses.
- The installer checks that the files it copies are the exact ones made with it, and the programs only load
  Windows' own libraries, so a stray file in your Downloads folder can't slip in.
- Don't run it alongside SignalRGB, OpenRGB effects or a vendor's lighting app, which will overwrite its color.

> [!WARNING]
> With PawnIO installed, OpenRGB's memory and motherboard drivers read from and write to the PC's internal
> buses with admin rights. That's the only way to reach those lights, but a wrong guess about unusual hardware
> could upset it. Without PawnIO, all other lights still work.

## Install

Download `Photophore-<version>.zip` from the [latest release](https://github.com/scumbly/Photophore/releases/latest),
extract it, and run `Install.cmd`. Afterwards it's in the Start menu, and the anglerfish is next to the clock.

Needs Windows 10 or 11 (64-bit). Memory and motherboard lights also need the [PawnIO](https://pawnio.eu/) driver.
The programs aren't signed, so Windows shows an unknown publisher and may warn you first. Uninstall from Windows
Settings > Apps. PawnIO is a separate entry there.

## Build it yourself

Needs Visual Studio 2022 Build Tools (C++).

```
git clone -c core.longpaths=true --recurse-submodules --shallow-submodules https://github.com/scumbly/Photophore
cd Photophore
.\build.cmd
.\build\Photophore.exe --install
```

The first build compiles OpenRGB's drivers, which takes a few minutes. Clone into a short path such as `C:\src`, because
some of OpenRGB's file names are very long.

`--install` copies the programs to `C:\Program Files\Photophore`, registers the service and adds the Start menu shortcut.

Other build targets:

- `.\build.cmd icon` redraws the app icon from `src/angler.cpp`.
- `.\build.cmd test` builds a variant with pretend lights and a pretend microphone record, for testing.
- `.\build.cmd probe` builds a console tool that queries my own three controllers without changing them.
- `.\package.ps1` packs the finished build and its source into the two zips on the releases page.
- `devices\build.ps1 -Test`, from a Visual Studio prompt, builds a simulator that runs the drivers against
  pretend devices. `devices/test/run.sh` runs them all.

To see what the helper finds without changing any colors, run `build\PhotophoreDevices.exe --list --verbose`.

## Credits

Nearly all device support is [OpenRGB](https://gitlab.com/CalcProgrammer1/OpenRGB), by Adam Honse and its many
contributors. Its drivers are compiled from the version pinned in `third_party/openrgb`, unmodified except for
the few fixes that `devices/build.ps1` applies. USB access uses
[HIDAPI](https://github.com/libusb/hidapi) and [libusb](https://libusb.info/), and Nanoleaf uses
[cpp-httplib](https://github.com/yhirose/cpp-httplib) (MIT). The signed `.bin` modules come from
[PawnIO.Modules](https://github.com/namazso/PawnIO.Modules), unmodified. Some protocol details for my own
controllers came from the SignalRGB device plugins.

## License

Photophore's own source is [GPL-2.0-or-later](LICENSE), like most of OpenRGB. Some OpenRGB drivers are
GPL-2.0 only, so a built `PhotophoreDevices.exe` as a whole is GPL-2.0 only. The PawnIO modules and libusb are
[LGPL-2.1](res/SmbusI801-LICENSE.txt). Versions published before the switch to the GPL remain available under MIT.
