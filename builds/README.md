# Ready-made programs

Each is a single file that you can put anywhere and run, with nothing to install.

- **Windows 10 and 11**: [windows/x86-64](windows/x86-64)
- **Linux** with glibc 2.38 or newer: [linux/x86-64](linux/x86-64)

They run on any 64-bit Intel or AMD processor, and use AVX2 by themselves if it's there. It is in
most processors since about 2013 to 2015, and many demanding graphs take a quarter to a half less
time with it.

glibc 2.38 is in Ubuntu 24.04, Debian 13 and Fedora 39, for example. For anything older, build
desmic yourself as described in the main README. All of them need OpenGL 3.3.

Windows may warn that the program is from an unknown publisher, because it isn't signed.

`build.sh` makes these files again, and says at the top what it needs. `THIRD-PARTY.txt` has the
licenses of what they include.
