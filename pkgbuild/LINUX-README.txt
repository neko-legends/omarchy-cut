Omarchy Cut — timeline video editor for Omarchy that plays and saves MLT (Shotcut) projects.

The omarchy-cut binary uses the system's Qt 6 and MLT. Omarchy has Qt; install
the rest once with:

    sudo pacman -S --needed qt6-declarative qt6-wayland mlt sdl2-compat ffmpeg xdg-desktop-portal

Then run ./omarchy-cut, or open it from the Neko Legends Control Center.

To put it in the Omarchy app launcher as a package instead, clone
https://github.com/neko-legends/omarchy-cut and run bin/install.
