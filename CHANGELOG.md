# Changelog

All notable changes to the `qdrant` DuckDB extension are listed here. The project follows [semantic versioning](https://semver.org/). While it is in preview (0.x), the SQL surface may change between minor versions, and each change of that kind is called out below.

## 0.2.0 (2026-11-30)

Breaking: the extension and its SQL surface drop the `qod_` prefix, so the names mean something to people who don't use QoD. Rename these in your scripts:

| 0.1.0 | Now |
| --- | --- |
| `LOAD qod_qdrant` | `LOAD qdrant` |
| `qod_search` | `qdrant_search` |
| `qod_dense`, `qod_bm25`, `qod_rrf` | `qdrant_dense`, `qdrant_bm25`, `qdrant_rrf` |
| `_qod_id`, `_qod_score` | `_qdrant_id`, `_qdrant_score` |
| `QOD_QDRANT_CA_FILE` | `DUCKDB_QDRANT_CA_FILE` |
| `QOD_QDRANT_ALLOWED_ENDPOINTS` | `DUCKDB_QDRANT_ALLOWED_ENDPOINTS` |
| `QOD_QDRANT_PROXY`, `QOD_QDRANT_PROXY_AUTH_FILE` | `DUCKDB_QDRANT_PROXY`, `DUCKDB_QDRANT_PROXY_AUTH_FILE` |

`ATTACH ... (TYPE qdrant)`, secrets of type `qdrant`, the config keys, the `search_*` settings and the error codes don't change.

The repository moved from starlake-ai/qod-qdrant to [starlake-ai/duckdb-qdrant](https://github.com/starlake-ai/duckdb-qdrant), and the website to https://starlake-ai.github.io/duckdb-qdrant/. GitHub redirects the old repository URLs; the old website URL no longer works.

## 0.1.0 (2026-11-29)

First preview, published as `qod_qdrant`.

- `ATTACH 'qdrant:<id>' (TYPE qdrant, ...)` reads Qdrant collections as DuckDB tables, with declared payload fields as typed columns (VARCHAR, BIGINT, BOOLEAN, DOUBLE).
- `qod_search` returns the top k points of a collection, with `_qod_id` and `_qod_score`, from a structured query or a checked raw Qdrant request.
- Dense search with `qod_dense`, keyword search with Qdrant's server-side BM25 through `qod_bm25`, and hybrid search with reciprocal rank fusion through `qod_rrf`.
- Per-index BM25 options (language, stemmer, stopwords and others), so French and English collections can be searched together.
- `filter_sql` pushed down to Qdrant, so filtering happens before ranking.
- API keys kept in DuckDB secrets of type `qdrant`. A literal key in a config is refused.
- http and https endpoints with an optional base path, TLS verification on every https endpoint, `QOD_QDRANT_CA_FILE`, the `QOD_QDRANT_ALLOWED_ENDPOINTS` allowlist, and a forward proxy through `QOD_QDRANT_PROXY`.
- Budgets on k, request and response size, deadline, concurrency and prefetch depth, each a DuckDB setting.
- Prebuilt binaries for DuckDB 2.0.1 on linux_amd64, linux_arm64, osx_arm64, windows_amd64 and windows_arm64.
