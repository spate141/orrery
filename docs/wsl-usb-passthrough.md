# USB passthrough on WSL

If your development machine is Windows and you are working from WSL (Windows
Subsystem for Linux), WSL does not see USB devices by default. USB devices
belong to Windows; you have to explicitly share one into your WSL distro
using `usbipd-win`. Do this once per device per boot (attach; bind is
one-time).

Skip this whole page if you are on native Linux or macOS.

## One-time setup

In an **elevated (Administrator) PowerShell** on Windows:

```powershell
winget install usbipd-win
```

Reboot Windows if prompted. This installs the Windows-side service; nothing
to do inside WSL yet.

## Every time you plug in the board

1. Plug the board into a USB-C port with a data-capable cable.

2. In PowerShell (**Administrator**), list connected USB devices:

   ```powershell
   usbipd list
   ```

   Look for a new row. The ESP32-S3's native USB peripheral typically shows
   up with vendor ID `303a` (Espressif), e.g.:

   ```
   BUSID  VID:PID    DEVICE                                            STATE
   1-6    303a:1001  USB Serial Device (COM3), USB JTAG/serial debug unit  Not shared
   ```

   If the board is wired through a UART bridge chip instead of native USB,
   you will see a CP210x or CH340 vendor ID instead. Either way, it is the
   busid of the newly appeared row you want.

3. Bind it (one-time per device; persists across replugs and reboots):

   ```powershell
   usbipd bind --busid <BUSID>
   ```

4. Attach it to WSL (needed again after every unplug/replug and after every
   Windows reboot):

   ```powershell
   usbipd attach --wsl --busid <BUSID>
   ```

## Verify inside WSL

```bash
lsusb | grep -i espressif
ls -la /dev/ttyACM*
```

You should see a `/dev/ttyACM0` (or similar) device node, group-owned by
`dialout`.

## Permissions

Add yourself to the `dialout` group so you don't need `sudo` for every
serial command:

```bash
sudo usermod -aG dialout $USER
```

Group membership does not apply retroactively — fully restart the WSL
session for it to take effect:

```powershell
wsl --shutdown
```

Then reopen your WSL terminal and confirm:

```bash
groups $USER   # should list "dialout"
```

## Troubleshooting

**`usbipd list` doesn't show the board at all.** Try a different USB-C
cable — some are power-only, no data lines. Try a different port, especially
if going through a hub or dock.

**Device attaches but disappears after a few seconds.** Some boards reset
their USB descriptor on boot (common right after flashing). Reattach with
`usbipd attach` again.

**`/dev/ttyACM0` exists but you get `Permission denied`.** You are not in
the `dialout` group yet, or you haven't restarted the WSL session since
being added. See Permissions above.

**Need to re-attach after every Windows reboot.** This is expected —
`usbipd attach` is not persistent across reboots, only `usbipd bind` is. If
this becomes a nuisance, look into `usbipd-win`'s auto-attach feature
(`usbipd wsl attach --auto-attach`) in recent versions.
