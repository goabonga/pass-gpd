# pass-gpd

[![ci](https://github.com/goabonga/pass-gpd/actions/workflows/ci.yml/badge.svg)](https://github.com/goabonga/pass-gpd/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/goabonga/pass-gpd)](https://github.com/goabonga/pass-gpd/releases)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A terminal password and OTP manager compatible with the pass password store.

## Build

```bash
make
./build/pass-gpd --version
```

`make install` installs the binary under `$(PREFIX)/bin` (default
`/usr/local`), honouring `DESTDIR`.

`make help` lists the targets and the build options.

## Tests

```bash
make test
```

The unit tests run with AddressSanitizer and UndefinedBehaviorSanitizer;
pass `SANITIZE=` to disable them on platforms that reject them.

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
