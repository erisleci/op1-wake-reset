# op1-wake-reset

Tiny, zero-dependency macOS LaunchAgent that automatically USB-resets an **Endgame Gear OP1 8k** (or any configured USB device) when unlocking your Mac after sleep.

## Why this exists

On macOS (especially Apple Silicon), the Endgame Gear OP1 8k can silently stop sending USB HID reports ~20–30 seconds after the Mac wakes from Deep Idle Sleep—even at 1,000 Hz—requiring you to unplug and replug the cable.

This daemon watches macOS sleep/wake and screen unlock events and calls IOKit's `USBDeviceReEnumerate` (~30 ms, no `sudo` required) right after unlock, giving the mouse a fresh USB enumeration before it stalls.

## How it works

- Listens for `kIOMessageSystemWillSleep` via `IORegisterForSystemPower`.
- Waits until `com.apple.screenIsUnlocked` (ignoring DarkWakes and staying quiet while locked so macOS's *Ask for New Accessories* security policy won't block re-enumeration).
- Calls `USBDeviceReEnumerate` on the matching USB device 0.5 seconds after unlock.
- Does nothing on quick lock/unlock cycles where the Mac never slept.

## Install

Requires Xcode Command Line Tools (`clang`).

```sh
git clone https://github.com/erisleci/op1-wake-reset.git
cd op1-wake-reset
./install.sh
```

### Custom USB VID/PID

Defaults to Endgame Gear OP1 8k v1 (`0x3367` / `0x1964`). Pass custom hex IDs for other mice (e.g. OP1 8k v2 `0x1978`):

```sh
./install.sh 0x3367 0x1978
```

## Usage & logs

Check recent wake resets:

```sh
cat ~/Library/Logs/op1-wake-reset.log
```

Trigger a reset manually:

```sh
"$HOME/Library/Application Support/op1-wake-reset/op1-wake-reset" --reset-now
```

## Uninstall

```sh
./uninstall.sh
```

## License

MIT
