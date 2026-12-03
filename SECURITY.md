# Security policy

## Reporting a vulnerability

Please do not open a public issue. Use GitHub's private reporting instead: **Security** tab → **Report a vulnerability**.

We aim to reply within 7 days.

## Supported versions

Only the latest release receives security fixes.

## Scope

The module runs inside games, in playtest builds only. It reads the game's image on the GPU, encodes it and writes MP4 files to the user's disk; it opens no network connection. Reports about crashes or hangs it can cause in a game, about files written outside its output folder, or about recording when it should not are in scope.
