# ESP-IDF setup

You need ESP-IDF v5.3 or newer to build the firmware. This is Espressif's
own SDK and build system for the ESP32 family; it is not something we
vendor into this repo.

## Linux / WSL

```bash
./scripts/install-prereqs.sh    # system packages (needs sudo)
./scripts/install-esp-idf.sh    # clones esp-idf + installs esp32s3 toolchain (no sudo)
```

`install-esp-idf.sh` clones `release/v5.3` into `~/esp/esp-idf` by default.
Pass a different branch/tag as an argument if you need a newer release,
e.g. `./scripts/install-esp-idf.sh release/v5.4`.

If you're doing this from WSL, the board also needs to be shared in from
Windows before you can flash — see
[wsl-usb-passthrough.md](wsl-usb-passthrough.md). That's independent of
the ESP-IDF install and can happen before or after.

## macOS

The prereqs script doesn't cover macOS yet (PRs welcome). Install with
Homebrew:

```bash
brew install cmake ninja dfu-util ccache
```

Then run `./scripts/install-esp-idf.sh` as above — it only shells out to
`git` and IDF's own `install.sh`, both of which work unmodified on macOS.

## Using idf.py in a new shell

ESP-IDF is not on your `PATH` by default. Every new terminal session,
before running `idf.py`, run:

```bash
source ~/esp/esp-idf/export.sh
```

`install-esp-idf.sh` offers to add a `get_idf` alias to `~/.bashrc` for
this (only if you say yes — it's your dotfile). If you accepted, just run:

```bash
get_idf
```

## Verify the install

```bash
idf.py --version
```

Should print something like `ESP-IDF v5.3.x`. If `idf.py: command not
found`, you haven't sourced `export.sh` in this shell yet.

## Next step

Confirm your board's exact SKU per [hardware.md](hardware.md), then build
and flash the Waveshare vendor demo for that SKU before writing any of our
own firmware. This proves the toolchain and the board work together,
independent of anything in this repo.

```bash
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash monitor    # adjust port per your OS
```
