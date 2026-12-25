# Contributing

Thanks for helping. One guide covers every Raye Linux repository:
[Contributing to Raye Linux](https://github.com/Raye-Linux/.github/blob/main/CONTRIBUTING.md).

In short:

1. Work on GitHub, in a branch made from `dev`, and open the pull request against `dev`.
2. Change one thing and run the tests; `README.md` says how.
3. Add a line to `debian/changelog`.
4. Never put a password, a key, or a private address in a commit, a log or a picture.

## Adding an app to the Store

- Say who makes it and where its source is. The package must be one that people can compare with that source.
- A program made by one person never updates by itself from GitHub: no `updates` line, and nothing in it that
  downloads new code of its maker when it runs. Give a fixed version and its SHA-256; each new version is a
  change here, so that somebody looks at it before it is installed as administrator.
- `updates` is for known projects with several maintainers; `tests/test_store_data.py` holds the list.

Questions: `#development` on [Discord](https://discord.gg/rayelinux). Security problems: by mail to
bonjour@rayelinux.com, never in a public issue.
