# pass-gpd

[![ci](https://github.com/goabonga/pass-gpd/actions/workflows/ci.yml/badge.svg)](https://github.com/goabonga/pass-gpd/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/goabonga/pass-gpd)](https://github.com/goabonga/pass-gpd/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A terminal password and OTP manager compatible with the pass password store.

## Requirements

- a C11 compiler (gcc or clang) and a C++11 compiler (g++ or clang++);
- [ctui](https://github.com/goabonga/ctui) >= 0.2.0, ncursesw, json-c,
  toml11, gpgme, libgcrypt, libqrencode, libgit2, libxcb and
  wayland-client, found with `pkg-config`, with `wayland-scanner` and
  wayland-protocols to build;
- GnuPG (`gpg` and `gpg-agent`) at run time, with the keys of the store;
  pass-gpd runs no other program (git is not needed at run time);
- Python 3 and git for the interface tests.

## Usage

```bash
pass-gpd
pass-gpd --help
pass-gpd --version
pass-gpd --dump-config
pass-gpd --check-config
pass-gpd --init GPG-ID...
```

pass-gpd opens the password store of `pass`: `$PASSWORD_STORE_DIR`, or
`~/.password-store`. It lists the entries of the store, sorted like
`pass ls`; type `/` and a few words to show only the entries whose name
contains all of them (the case is ignored). Opening an entry decrypts it
with GnuPG: the first line, the password, stays hidden until it is
revealed, and the other lines of the entry are shown below it. When the
store does not exist, pass-gpd says so and how to create it.

`pass-gpd --init GPG-ID...` creates a new store like `pass init`: the
folder, its `.gpg-id` listing the keys its entries are encrypted for, and a
git repository like `pass git init`. It refuses a store that already has a
`.gpg-id` (use `pass init` to re-encrypt one). It exits with 0 on success,
1 on an error and 2 without a key.

When an entry has an `otpauth://` line (the format of `pass-otp`), its
current one-time code is shown under the password, with the seconds it
stays valid for a time-based (TOTP) code, and the `otpauth://` URI is shown
as it is, without revealing the password. An OTP entry, whose first line is
the `otpauth://` URI (as `pass otp insert` writes it), has no password:
pass-gpd shows its code and its URI, and `c` copies its code. `o` copies
the code of any entry, like `pass otp -c`. For a counter-based (HOTP)
code, copying makes the next code: the counter of the line is incremented
in the entry, which is re-encrypted and committed ("Increment HOTP counter
for ...").

`A` adds an OTP secret: pass-gpd asks the name of the entry (the open
entry by default), then its `otpauth://` URI, typed or pasted in clear and
checked when it is given; an invalid URI is refused with the reason and
can be corrected. A new entry holds only the URI, like `pass otp insert`
("Add OTP secret for ... to store."). In an existing entry, the password
and the other lines are kept and the URI is added as a new line, or
replaces its `otpauth://` line, like `pass otp append` ("Append OTP secret
for ..." or "Replace OTP secret for ..."). `Esc`, or a click on the close
button, cancels at any step.

`s` shares the password or the OTP code of an entry with a phone, without
typing it: pass-gpd asks which (only the code for an OTP entry), then
serves it once over HTTP on the local
network (on the address of the first network interface that is up, or
`[share] address`) behind a random 128-bit link, shown with its QR code
and a one-time code of six digits. The phone scanning it gets a page
asking that code; with the right code it gets the secret (an OTP code is
made at that moment), masked until "Show password", with a "Copy to
clipboard" button. Three wrong codes block the share. Once served, the
link stops working, as it does after 60 seconds (`[share] ttl`). The
dialog shows the seconds left and whether the secret was served, the link
expired or the share was blocked; closing it (`Esc`) stops the server.
Anyone on the network who reads both the link and the code before the
phone can get the secret: share on a trusted network.

The store can be changed like with `pass`:

- `a` adds an entry: its name (folders are created as needed), then its
  password, typed twice, or nothing to generate one of 25 characters
  (`[generate]`, from the kernel's random generator, like
  `pass generate`); an existing entry is replaced only after asking;
- `e` edits the whole text of the entry (the password and its other
  lines); `Ctrl+S` saves it, `Esc` drops the changes;
- `m` renames or moves the entry, like `pass mv`: it is re-encrypted when
  the keys of its new folder differ (their `.gpg-id`), and an existing
  entry is replaced only after asking;
- `d` deletes the entry after asking, like `pass rm`.

Entries are written to a temporary file that replaces the old one only
once complete, and encrypted for the keys of the nearest `.gpg-id` (or
`$PASSWORD_STORE_KEY`).

Like `pass`, pass-gpd records every change of the store in its git
repository, with the commit messages of `pass`. When the store is not a git
repository, pass-gpd offers to make it one when it starts (`y` or `n`);
`[git] enabled = false` turns git off. pass-gpd makes the commits itself,
by the author of the git configuration (`user.name` and `user.email`, or
the `GIT_AUTHOR_*` and `GIT_COMMITTER_*` variables), and signs them when
the repository asks for it (`commit.gpgsign`, or `pass.signcommits` like
`pass`): with `user.signingkey`, else the key of the committer's e-mail,
its passphrase asked like for an entry. Only OpenPGP signatures are made:
another `gpg.format` is refused rather than committed unsigned.

pass-gpd asks the passphrase of the key itself, in a masked field that
names the key, and asks again after a wrong passphrase (three tries, like
the pinentry of GnuPG); `Esc` cancels. It does so through the loopback
pinentry of `gpg-agent`: when the agent refuses it
(`no-allow-loopback-pinentry`), pass-gpd says so once and lets the agent
ask with its own pinentry. With `[gpg] pinentry = "gpg"`, the agent always
asks with its own pinentry (for an entry or a signed commit), which gets
the terminal while it runs: the only time pass-gpd leaves the screen.

`c` copies the password of the open or selected entry to the clipboard,
without running any other program:

- through the terminal, with an OSC 52 sequence, locally or over ssh,
  when the terminal accepts it; in tmux, through its passthrough, which
  needs `set -g allow-passthrough on`: the password goes straight to the
  terminals and never into a tmux buffer, so `prefix ]` does not paste it
  (the terminal's paste does);
- under Wayland, to the clipboard of a compositor offering
  `ext-data-control-v1` or `wlr-data-control-unstable-v1`, and under X11
  to the `CLIPBOARD` selection; a pass-gpd process started in the
  background holds it.

Like `pass -c`, the clipboard is cleared after 45 seconds
(`[clipboard] timeout`): the Wayland or X11 clipboard even when pass-gpd
has quit, unless another program took it since; the terminal clipboard
after the timeout, or when pass-gpd quits before it. When nothing could
take the copy, pass-gpd says so.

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
| `c` | copy the password of the open or selected entry, or the OTP code of an OTP entry |
| `y`, `n` | answer a question; `Esc` answers no |
| `a` | add an entry |
| `e` | edit the open or selected entry |
| `m` | rename or move the open or selected entry |
| `d` | delete the open or selected entry |
| `o` | copy the OTP code of the open or selected entry |
| `A` | add an OTP entry, or an OTP secret to an entry |
| `s` | share the password or the OTP code with a phone |
| `Ctrl+S`, `Esc` | in the editor, save or drop the changes |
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
`reveal`, `copy`, `add`, `edit`, `rename`, `delete`, `save`, `otp`, `add_otp`, `share`) to a shortcut or to a list of up to four: a printable character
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

`[clipboard]` sets `timeout`, the seconds before a copied secret is
cleared (`0` never clears it, at most `86400`).

`[git]` sets `enabled` (`true` by default): `false` neither records the
changes in git nor offers to create the repository, nor makes one with
`--init`.

`[generate]` sets the generated passwords: `length` (`25` by default, `1`
to `1024`) and `symbols` (`true` by default; `false` keeps letters and
digits only, like `pass generate --no-symbols`).

`[share]` sets `ttl`, the seconds a shared secret waits for the phone
(`60` by default, `1` to `3600`), and `address`, the IPv4 address to listen
on (`""`, the default, picks the first network interface that is up, else
`127.0.0.1`). `[qr]` sets `graphics`, how QR codes are drawn: `"auto"` (the
default: pixels on terminals that support the Kitty or Sixel graphics,
else text), `"kitty"`, `"sixel"` or `"ascii"` (text).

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
`make uninstall` removes the files `make install` put there.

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
