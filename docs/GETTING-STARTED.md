# Getting started

This guide gets GEM Desktop running in one of three ways:

1. [In a window on a Linux PC](#1-in-a-window-on-a-linux-pc), the quickest way to try it.
2. [In a Linux virtual machine on Windows or a Mac](#2-in-a-virtual-machine-on-windows-or-a-mac), if you have no Linux PC.
3. [On a Raspberry Pi](#3-on-a-raspberry-pi), as the real desktop.

Each step is a command to type in a terminal. Lines starting with `#` are
notes and don't need typing.

---

## 1. In a window on a Linux PC

GEM Desktop runs inside a window on your normal desktop. Apps you open from
it, such as its terminal, appear inside that window.

These steps work on **Ubuntu 24.04** (tested) and **Debian 13**. Either an
X11 or a Wayland session is fine: on Wayland the window opens through
XWayland, which GNOME and KDE include.

### Step 1: install the tools and libraries

On **Ubuntu 24.04**:

```sh
sudo apt update
sudo apt install git build-essential meson ninja-build pkg-config \
    libwlroots-dev libwayland-dev wayland-protocols libxkbcommon-dev \
    libcairo2-dev libpango1.0-dev libpixman-1-dev libdrm-dev libpulse-dev foot
```

On **Debian 13** (the same base as Raspberry Pi OS), replace
`libwlroots-dev` with `libwlroots-0.18-dev`.

### Step 2: get the code

```sh
git clone https://github.com/AVC-Technology-Ltd/atari-gem.git
cd atari-gem
```

While the repository is private, `git clone` stops at "Cloning into…"
waiting for a login. Log in with the GitHub command line tool instead:

```sh
sudo apt install -y gh
gh auth login          # choose GitHub.com, HTTPS, log in with a web browser
gh repo clone AVC-Technology-Ltd/atari-gem ~/atari-gem
cd ~/atari-gem
```

### Step 3: build it

```sh
meson setup build
ninja -C build
```

Optional: run the tests. They should finish with `Ok: 1`.

```sh
meson test -C build
```

### Step 4: run it

```sh
tools/run-in-window.sh
```

A 1024 × 768 window opens with the GEM desk and a terminal inside it.
Things to try:

- Double-click **Home** to open your home folder. Double-click a folder to
  go into it, and click the close box (top left) to come back up.
- Touch **Desk**, **File**, **View** or **Options** at the top to drop a
  menu.
- Drag a file onto **Trash**. Its icon fills up, and **File > Empty Trash**
  empties it.
- Type `foot` or `firefox` in the terminal to open more apps inside GEM.
- **Options** changes the desk colour.
- Run an Atari ST program. In the terminal, from the `atari-gem` folder:
  `./build/gemrun tests/tos/HELLO.TOS`, or `./build/gemrun
  tests/tos/TOSTEST.TOS` for a longer self-test. You can also double-click a
  `.TOS` file in a folder window; the desktop finds `gemrun` next to itself.

To stop it, close the window or press **Ctrl+Alt+Backspace** inside it.

### If something goes wrong

| What you see | What to do |
| --- | --- |
| `Build it first` | Step 3 didn't finish; run it again and read the first error. |
| `Dependency "wlroots" not found` | A package from step 1 is missing; run step 1 again. |
| The window opens but stays black | Run `WLR_RENDERER=pixman tools/run-in-window.sh` (draws in software). |
| `failed to create wlroots backend` | Run it from a terminal inside your desktop session, not over SSH. |
| Keys type the wrong characters | Set your layout first, for example `export XKB_DEFAULT_LAYOUT=gb`. |

---

## 2. In a virtual machine on Windows or a Mac

Make a Linux virtual machine, then follow [section 1](#1-in-a-window-on-a-linux-pc)
inside it.

### Step 1: install a virtual machine app

- **Windows, or a Mac with an Intel chip:**
  [VirtualBox](https://www.virtualbox.org/) (free).
- **Mac with Apple silicon (M1 to M4):** [UTM](https://mac.getutm.app/) (free).
  Pick the **ARM64** download of Linux in step 2. That is the same kind of
  processor as a Raspberry Pi, which makes it a closer test.

### Step 2: download Linux

Either:

- **Debian 13** ([debian.org](https://www.debian.org/distrib/)). Same base as
  Raspberry Pi OS, so it's the closest match. Choose the GNOME or Xfce desktop
  during setup.
- **Ubuntu 24.04 Desktop** ([ubuntu.com](https://ubuntu.com/download/desktop)).
  This is what GEM Desktop was tested on.

### Step 3: create the virtual machine

In VirtualBox or UTM, create a new virtual machine from the downloaded file:

- 2 or more CPUs, 4 GB memory, 25 GB disk.
- VirtualBox: under **Display**, set video memory to 128 MB and the graphics
  controller to **VMSVGA**.

Install Linux as the installer asks, log in, and open a terminal.

### Step 4: build and run

Follow [section 1](#1-in-a-window-on-a-linux-pc) from step 1. Inside a
virtual machine, `tools/run-in-window.sh` draws in software automatically, so
no 3D support is needed.

**Windows without a virtual machine (tested):** Windows 10 or 11 can run
Ubuntu directly through WSL, and WSL's built-in window support (WSLg) shows
GEM Desktop as a window.

1. In PowerShell, run `wsl --install -d Ubuntu-24.04` (skip this if
   `wsl -l -v` already lists Ubuntu-24.04), and restart if asked.
2. Open **Ubuntu 24.04** from the Start menu and follow section 1, steps 1 to 4.

WSL shuts Ubuntu down when nothing is running in it, so keep the Ubuntu
window open while GEM Desktop runs. Double-clicking videos or web pages does
nothing until you install apps for them inside Ubuntu (for example
`sudo apt install -y mpv firefox`).

---

## 3. On a Raspberry Pi

For a Pi 4 or Pi 5 running **Raspberry Pi OS (64-bit)** based on Debian 13
"Trixie". Not yet tested on real hardware, so please report what happens.

### Step 1: install, get the code and build

```sh
sudo apt update
sudo apt install git build-essential meson ninja-build pkg-config \
    libwlroots-0.18-dev libwayland-dev wayland-protocols libxkbcommon-dev \
    libcairo2-dev libpango1.0-dev libpixman-1-dev libdrm-dev libpulse-dev foot
git clone https://github.com/AVC-Technology-Ltd/atari-gem.git
cd atari-gem
meson setup build
ninja -C build
meson test -C build
```

If `libwlroots-0.18-dev` isn't found, your Pi OS is probably the older
Bookworm release (check with `cat /etc/os-release`). GEM Desktop needs
Trixie, so reflash the card with the current Raspberry Pi OS.

### Step 2: try it in a window first

From a terminal on the normal Pi desktop:

```sh
tools/run-in-window.sh
```

### Step 3: install it as a desktop

```sh
sudo ninja -C build install
```

This adds a **GEM Desktop** session. To start it:

- **Once, from a console:** press **Ctrl+Alt+F2**, log in, and type
  `gemdesk-session`. Ctrl+Alt+Backspace leaves it again, and **Ctrl+Alt+F7**
  (or F1) takes you back to the normal desktop.
- **Every time you log in:** edit the login settings with
  `sudo nano /etc/lightdm/lightdm.conf`. Under `[Seat:*]`, add or change the line
  `user-session=gemdesk`, save, then reboot. To go back, put the line back as it was
  (note it down before editing), or remove it.

Your keyboard layout is taken from Raspberry Pi OS's own setting.

### Step 4: tell us how it went

If something doesn't work, the log helps. Start it from a console with
`gemdesk-session -v 2> ~/gemdesk.log` and share `~/gemdesk.log`.

---

## Shortcuts

| Keys | Does |
| --- | --- |
| Alt+Tab | Switch window |
| Alt+F4 | Close window |
| Alt+F10 | Fill the screen / restore |
| Alt + drag | Move a window |
| Ctrl+Alt+T | Terminal |
| Ctrl+Alt+Backspace | Leave GEM Desktop |
