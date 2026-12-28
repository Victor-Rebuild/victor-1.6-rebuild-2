# victor-1.6-rebuild-2

Welcome to `victor-1.6-rebuild-2`. This is where my modifed 1.6 source for Vector lives

![rebuild-image-toast](toast-rebuild-ios6.png)

## Correcting the name of my CFW
Do note, this custom firmware is NOT called names such as:
- rebuild 1.6
- 1.6-rebuild-2
- etc...

The name of this custom firmware is `1.6-rebuild`.

## Changes from regular 1.6

You can see all the changes made compared to normal 1.6 in [CHANGES.md](/CHANGES.md)

## Installation
Check here for info [ABOUT.md](/ABOUT.md)

## Building

`1.6-rebuild` can be built standalone on most Linux distros (arm64 or amd64) and on macOS (arm64/M-series).

For Linux, the Docker method is recommended for now (especially if you have a weird or old Linux distro installed), though bare metal works nicely too.

Note that if you have built in Docker before and want to build on bare metal now (or vice-versa), you should do a [clean](#cleaning) build.

Click an option below for instructions.

<details>
<summary><strong>Docker: x86_64 or arm64 Linux</strong></summary>
<br />

- Prerequisites: Make sure you have `docker` and `git` installed.

1. Clone the repo and `cd` into it:

```
cd ~
git clone --recurse-submodules https://github.com/Victor-Rebuild/victor-1.6-rebuild-2
cd victor-1.6-rebuild-2
```

2. Make sure you can run Docker as a normal user. This will probably involve:

```
sudo groupadd docker
sudo gpasswd -a $USER docker
newgrp docker
sudo chown root:docker /var/run/docker.sock
sudo chmod 660 /var/run/docker.sock
```

3. Source `setenv.sh`:
```
source setenv.sh
```

4. (OPTIONAL) Run this so you don't have to perform step 3 every time:
```
echo "source \"$(pwd)/setenv.sh\"" >> $HOME/.bashrc
```

5. Build:
```
vbuild
```

3. Run the build script:
```
cd ~/victor-1.6-rebuild-2
./build/build-v.sh
```

</details>

<details>
<summary><strong>Bare Metal: x86_64 or arm64 Linux</strong></summary>
<br \>

- Prerequisites:
  - glibc 2.35 or above - this means anything Debian Bookworm-era and newer will work.
  - The following packages need to be installed: `git wget curl openssl ninja g++ gcc pkg-config ccache`
```
# Arch Linux:
sudo pacman -S git wget curl openssl ninja gcc pkgconf ccache
# Ubuntu/Debian:
sudo apt-get update && sudo apt-get install -y git wget curl openssl ninja-build gcc g++ pkg-config ccache
# Fedora
sudo dnf install -y git wget curl openssl ninja-build gcc gcc-c++ pkgconf-pkg-config ccache
```

1. Clone the repo and `cd` into it:

```
cd ~
git clone --recurse-submodules https://github.com/Victor-Rebuild/victor-1.6-rebuild-2
cd victor-1.6-rebuild-2
```

2. Source `setenv.sh`:
```
source setenv.sh
```

3. Disable docker:
```
export NO_DOCKER=1
```

4. (OPTIONAL) Run this so you don't have to perform step 3 every time:
```
echo "source \"$(pwd)/setenv.sh\"" >> $HOME/.bashrc
echo "NO_DOCKER=1" >> $HOME/.bashrc
```

5. Build:
```
vbuild
```

</details>

<details>

<summary><strong>macOS (M-series only)</strong></summary>
<br />

- Prereqs: Make sure you have [brew](https://brew.sh/) installed.
  -  Then: `brew install ccache gcc ninja pkg-config upx wget`

1. Clone the repo and cd into it:

```
cd ~
git clone --recurse-submodules https://github.com/Victor-Rebuild/victor-1.6-rebuild-2
cd victor-1.6-rebuild-2
```

2. Run the build script:
```
cd ~/victor-1.6-rebuild-2
./build/build-v.sh
```

</details>


## Deploying

1. Install WireOS on your robot.
2. Get your robot's IP through CCIS:
  - 1. Place your robot on the charger
  - 2. Double click the button
  - 3. Lift the lift up then down
  - 4. Write down the IP address somewhere
  - 5. Lift the lift up then down again to exit CCIS
3. One of the following:

<details>
<summary><strong>(Docker: x86_64 or arm64 Linux) or (macOS M-series)</strong></summary>
<br \>

- Run:

```
vdeploy
```
</details>

<details>
<summary><strong>Bare Metal: x86_64 or arm64 Linux</strong></summary>
<br \>

- Run:

```
export NO_DOCKER=1
vdeploy
```
</details>

## Simulator

`victor-1.6-rebuild-2` can be run in WeBots thanks to work by [Wire](https://github.com/kercre123/). A mostly fully-featured Vector experience without needing a real robot to deploy to.

This only works with a relatively beefy x86_64 Linux machine.

To do this:

1. Follow the prereq instructions in "Bare Metal: x86_64 or arm64 Linux" in the above section

2. Install qemu-static-arm and libasound2-dev, make sure systemd-binfmt is set up to handle ARM programs

```
# Arch:
sudo pacman -S qemu-user-static qemu-user-static-binfmt alsa-lib opus
sudo systemctl enable --now systemd-binfmt.service
# if already enabled
sudo systemctl restart systemd-binfmt.service

# Debian / Ubuntu:
sudo apt install qemu-user-static qemu-user-binfmt libasound2-dev libopus-dev
sudo systemctl restart systemd-binfmt.service

# Fedora
sudo dnf install qemu-user-static qemu-user-binfmt alsa-lib opus
sudo systemctl restart systemd-binfmt.service
```

3. Run:

```
./sim.sh
```

That will eventually open up `mprocs`, a program for managing multiple processes. Press `q` in that terminal window to exit, and click "Close without saving" in WeBots if asked.

## Cozmo

Wanna run `1.6-rebuild` on Cozmo??

If you have a beefy x86_64 Linux machine with a Wi-Fi card, go for it!

Follow the simulator instructions, but instead of `./sim.sh`, run:

```
./sim.sh -cozmo
```

Make sure you're connected to the internet while the script is running, as it downloads dependencies.

If you have more than one network adapter, you can have one connected to the internet and one connected to Cozmo at the same time throughout the whole process.

If you only have one, you can just run the script while connected to the internet, and it will tell you when you should change your network over to Cozmo.Also note that if you have run it once, you don't need the internet to run it a second time.

## Cleaning

99% of the time, if you're working on a behavior or something, you don't need to clean any build directories. The CMakeLists are correctly setup to properly rebuild the code which needs to be rebuilt upon a file change.

If you do want to clean anyway:

<details>
<summary><strong>(Docker: x86_64 or arm64 Linux) or (macOS M-series)</strong></summary>
<br \>

- Run:

```
./build/clean.sh
```
</details>

<details>
<summary><strong>Bare Metal: x86_64 or arm64 Linux</strong></summary>
<br \>

- Run:

```
vclean
```
</details>

## Donate

I have donations now, but do note by donating to me, 25% of whatever is donated will go to Wire, he's the reason the Vector community is what it is right now.

[![Buy Me A Coffee](https://www.buymeacoffee.com/assets/img/custom_images/orange_img.png)](https://buymeacoffee.com/emsw)

<small><sub><sup>DDL, if you're reading this, sosumi.</sup></sub></small>
