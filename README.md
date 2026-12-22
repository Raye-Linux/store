# Raye Store

Apps for Raye Linux in one place: Flatpak apps and system packages, with
screenshots, sizes, ratings and reviews, and a Library tab that keeps your
apps up to date. It also installs Windows programs that are known to work.

- `src/` the app (Qt 6, QML)
- `data/` the lists the Store ranks and curates with
- `windows/`, `runner/` Windows programs
- `tests/` the tests

## Build

    cmake -S . -B build -G Ninja -DBUILD_TESTING=ON
    cmake --build build

## Test

    ctest --test-dir build --output-on-failure

## Packages and help

Packages: `raye-store`, `raye-windows-ui`. The tag `raye-store/<version>` marks the commit a version was built from; older versions may have none.
Every published file is also in [package-files](https://github.com/Raye-Linux/package-files/releases).

- Where everything is: [the map of Raye's repositories](https://github.com/Raye-Linux)
- Send a change: [CONTRIBUTING.md](CONTRIBUTING.md)
- Ask a question: `#development` on [Discord](https://discord.gg/rayelinux)
- Report a bug: [an issue here](https://github.com/Raye-Linux/store/issues)

## License

GPL-3.0-or-later (`LICENSE`).

## Links

- Website: https://rayelinux.com
- Discord: https://discord.gg/rayelinux (questions, bug reports, news)
