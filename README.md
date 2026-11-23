# pass-gpd

[![ci](https://github.com/goabonga/pass-gpd/actions/workflows/ci.yml/badge.svg)](https://github.com/goabonga/pass-gpd/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/goabonga/pass-gpd)](https://github.com/goabonga/pass-gpd/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A terminal password and OTP manager compatible with the pass password store.

## Requirements

- a C11 compiler (gcc or clang) and a C++11 compiler (g++ or clang++);
- [ctui](https://github.com/goabonga/ctui) >= 0.2.0, ncursesw, json-c,
  toml11, gpgme, libgcrypt and libqrencode, found with `pkg-config`;
- GnuPG (`gpg` and `gpg-agent`) at run time, with the keys of the store;
- Python 3 for the interface tests.

## Usage

```bash
pass-gpd
pass-gpd --help
pass-gpd --version
pass-gpd --dump-config
pass-gpd --check-config
```

pass-gpd opens the password store of `pass`: `$PASSWORD_STORE_DIR`, or
`~/.password-store`. It lists the entries of the store, sorted like
`pass ls`; type `/` and a few words to show only the entries whose name
contains all of them (the case is ignored). Opening an entry decrypts it
with GnuPG: the first line, the password, stays hidden until it is
revealed, and the other lines of the entry are shown below it. When the
store does not exist, pass-gpd says so and how to create it.

pass-gpd asks the passphrase of the key itself, in a masked field that
names the key, and asks again after a wrong passphrase (three tries, like
the pinentry of GnuPG); `Esc` cancels. It does so through the loopback
pinentry of `gpg-agent`: when the agent refuses it
(`no-allow-loopback-pinentry`), pass-gpd says so once and lets the agent
ask with its own pinentry. With `[gpg] pinentry = "gpg"`, the agent always
asks with its own pinentry, which gets the terminal while it runs.

pass-gpd forbids core dumps and the tracing of its process, so that
decrypted secrets never reach the disk.

## Keys

| Default keys | Action |
| --- | --- |
| `F1`, `?` | show the keyboard shortcuts |
| `Esc` | close the keyboard shortcuts |
| `q`, `Ctrl+Q` | quit |
| `Up`, `Down`, `PageUp`, `PageDown`, `Home`, `End` | select an entry |
| `Enter` | open the selected entry (a click on the selected entry too) |
| `/` | filter the entries; `Enter` keeps the filter, `Esc` clears it |
| `Esc` | clear the filter; in an entry, go back to the entries |
| `r` | in an entry, show or hide the password |
| `Enter`, `Esc` | in the passphrase field, give or cancel the passphrase |

The keys can be changed in the [configuration](#configuration).

## Configuration

pass-gpd reads `$XDG_CONFIG_HOME/pass-gpd/config.toml` (by default
`~/.config/pass-gpd/config.toml`) when it exists. Values left out keep their
defaults; an invalid file stops pass-gpd with a message.

```bash
mkdir -p ~/.config/pass-gpd
pass-gpd --dump-config > ~/.config/pass-gpd/config.toml   # start from the defaults
pass-gpd --check-config                                    # validate the file
```

`[keybindings]` binds each action (`help`, `quit`, `open`, `filter`,
`reveal`) to a shortcut or to a list of up to four: a printable character
(`q`, `?`), `Ctrl+A` to `Ctrl+Z`, `F1` to `F24`, `Up`, `Down`, `Left`,
`Right`, `Home`, `End`, `PageUp`, `PageDown`, `Enter`, `Tab`, `Space`,
`Backspace` or `Delete`. An empty list disables an
action, except `quit`; a key cannot be bound to two actions.

`[theme]` sets the colours (`foreground`, `background`, `bar`, `dark`, `soft`,
`inactive`, `text`, `green`, `red`, `yellow`, `info`, `green_bright`,
`yellow_bright`, `red_bright`, `accent`, `cyan`, `black`), each as an
xterm-256 index (`-1` is the terminal default), a colour name (`red`,
`bright_blue`, `default`) or `#RRGGBB`.

`[gpg]` sets `pinentry`: `"internal"` (the default) asks the passphrase in
pass-gpd, `"gpg"` lets `gpg-agent` ask it with its own pinentry.

[examples/config.toml](examples/config.toml) lists every setting with its
default value.

## Build

```bash
make
./build/pass-gpd --version
```

`make install` installs the binary under `$(PREFIX)/bin` (default
`/usr/local`) and the manual page under `$(PREFIX)/share/man/man1`, honouring
`DESTDIR`; `man ./doc/pass-gpd.1` reads it from the sources.

`make help` lists the targets and the build options.

## Tests

```bash
make test
```

The unit tests run with AddressSanitizer and UndefinedBehaviorSanitizer;
pass `SANITIZE=` to disable them on platforms that reject them.
The interface tests drive the program in a pseudo-terminal.
`make test` also stages `make install` and checks the manual page.

## Code quality

```bash
make format-check   # clang-format
make lint           # clang-tidy
make format         # apply clang-format
```

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[MIT](LICENSE)
