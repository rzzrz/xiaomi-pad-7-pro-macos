# Kernel build notes

The current macOS 27.3 (26C5035r) build procedure is documented in
[`docs/BUILD.md`](docs/BUILD.md). The scripts under `scripts/macos/` drive the
kernel, payload, StageA and persistent-menu v4 image builds.

The repository's CI (`validate`) checks TOML/JSON syntax, the `patches/xnu-27`
series ↔ patch-directory consistency, shell/Python syntax for the macOS helper
scripts, and that no host home paths are committed.
