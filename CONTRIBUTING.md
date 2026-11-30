# Contributing to the qdrant DuckDB extension

Thanks for taking the time. Bug reports, documentation fixes and pull requests are all welcome.

## Before you start

- **Found a bug?** Open an issue with the bug report form. The DuckDB version, the Qdrant version and a small SQL script that reproduces it save a lot of back and forth.
- **Want a feature?** Open an issue first, so we can agree on the SQL surface before you write code. The surface is still in preview, but every function and setting we add is one we have to keep.
- **Found a security problem?** Please follow [SECURITY.md](SECURITY.md) instead of opening an issue.

Issues labeled `good first issue` are a good place to begin.

## Build

You need CMake, Ninja, a recent C++ compiler and OpenSSL 3:

```sh
git clone --recurse-submodules https://github.com/starlake-ai/duckdb-qdrant
cd duckdb-qdrant
GEN=ninja make release
```

The extension lands in `build/release/extension/qdrant/qdrant.duckdb_extension`, and `./build/release/duckdb -unsigned` gives you a DuckDB that can load it.

## Test

There are three suites. The [reference](docs/REFERENCE.md#tests) has the details.

- **SQL tests**, in `test/sql`: `make test_release`.
- **Integration tests** against a real Qdrant, in `test/integration`. `scripts/qdrant-it.sh up` starts Qdrant 1.20.2 with a throwaway TLS CA and API key and seeds it. Then run `source .cache/qdrant-it/env && make test_release`, and `scripts/qdrant-it.sh down` when you're done.
- **C++ unit tests**, in `tests/`, built against a DuckDB release rather than a DuckDB source build:

  ```sh
  cmake -S . -B build/unit -G Ninja -DDUCKDB_HOME=<duckdb>
  cmake --build build/unit
  ctest --test-dir build/unit
  ```

  `DUCKDB_HOME` holds the release's shared library under `lib/` and the release tag's full `src/include` tree under `include/`.

A change in behaviour should come with a test: a sqllogictest for anything a user can see in SQL, and a unit test for request building, validation and transport.

## Pull requests

- Keep a pull request to one change. Small ones get reviewed faster.
- Describe what changes for someone writing SQL, if anything.
- Update [docs/REFERENCE.md](docs/REFERENCE.md) and the [website](docs/index.html) when you add or change a config key, a function, a setting or an environment variable.
- Add a line under "Unreleased" in [CHANGELOG.md](CHANGELOG.md).
- CI builds and tests on Linux, macOS and Windows, and runs the integration suite. A pull request is ready when it's green.

## Licensing of contributions

<!-- Maintainers: if contributions to this repository need the Starlake CLA, as QoD's do, replace this section with the CLA instructions and add the CLA check to CI. -->

The extension is MIT licensed. By sending a pull request, you agree that your contribution is licensed under the same [MIT License](LICENSE).
