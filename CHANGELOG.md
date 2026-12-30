# Changelog

All notable changes to this project are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/).

## [0.1.0] - 2026-12-30

### Added

- add the pass-gpd cli printing its version, built with make (`9cceaa0`)
- **ui**: open the pass-gpd interface between the ctui tab and status bars (`6867979`)
- **help**: show the keyboard shortcuts on F1 in a closable dialog (`9c7fa9d`)
- **config**: read the keybindings and the theme from config.toml (`0969c6d`)
- **otp**: compute TOTP and HOTP codes from otpauth URIs (`b33fc39`)
- **qr**: encode QR codes and render them as text or pixels (`90ceb30`)
- **share**: serve a secret once over HTTP behind a random token (`79c9c12`)
- **store**: list the entries and the recipients of a pass store (`c923723`)
- **gpg**: decrypt, encrypt and sign with gpgme and an internal pinentry (`3e08ae8`)
- **git**: record the changes of the store in its git repository (`e528a09`)
- **store**: list the entries of the store and open them (`dc2d7d3`)
- **pinentry**: ask the passphrase of the key in a masked dialog (`2e3a597`)
- **clipboard**: copy the password and clear the clipboard after a while (`808c585`)
- **git**: offer a git repository and create stores with --init (`a649511`)
- **edit**: add, edit, rename and delete entries (`351c7a5`)
- **otp**: show, copy and add the one-time codes of entries (`e122ca1`)
- **share**: share a password or an OTP code with a phone (`661d147`)

### Fixed

- **gpg**: ask the agent about the loopback pinentry before decrypting (`5835602`)
