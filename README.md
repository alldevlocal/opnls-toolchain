# opnls-toolchain

This repository contains utility scripts, source code and patches to build the toolchain for the OpnLS project. It has the prebuild SCC compiler and utilities for RTL DW51 target on Ubuntu 26.04

## Contents

- `src/` — source files for SDCC and the utility tools.
- `bin/` — generated binaries, build scripts and checksums. Do not edit these files by hand.
- `Makefile` — builds the files under `bin/` from `src/`.
- `.github/workflows/prebuilt-binaries.yml` — regenerates `bin/` on push to `main`.

## Build

Run `make` to build every tool:

```sh
make
```

The build checks `/etc/issue` and the checksums of the source files. It rebuilds only the tools whose source files changed. It also creates symlinks under `bin/utils` for the Python scripts in `src/utils`.

To build one tool, or to remove the generated files:

```sh
make build-tool TOOL=sdcc
make clean
```

## GitHub Actions

When a push to `main` changes files under `src/`, `Makefile` or a workflow, GitHub Actions runs `make` and commits the updated files under `bin/`.

A push or pull request that changes files under `bin/` directly is rejected. Only the workflow may write to `bin/`.
