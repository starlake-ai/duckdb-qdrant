# Changelog

All notable changes to qod_qdrant are listed here. The project follows [semantic versioning](https://semver.org/). While it is in preview (0.x), the SQL surface may change between minor versions, and each change of that kind is called out below.

## Unreleased

## 0.1.0 (2026-11-29)

First preview.

- `ATTACH 'qdrant:<id>' (TYPE qdrant, ...)` reads Qdrant collections as DuckDB tables, with declared payload fields as typed columns (VARCHAR, BIGINT, BOOLEAN, DOUBLE).
- `qod_search` returns the top k points of a collection, with `_qod_id` and `_qod_score`, from a structured query or a checked raw Qdrant request.
- Dense search with `qod_dense`, keyword search with Qdrant's server-side BM25 through `qod_bm25`, and hybrid search with reciprocal rank fusion through `qod_rrf`.
- Per-index BM25 options (language, stemmer, stopwords and others), so French and English collections can be searched together.
- `filter_sql` pushed down to Qdrant, so filtering happens before ranking.
- API keys kept in DuckDB secrets of type `qdrant`. A literal key in a config is refused.
- http and https endpoints with an optional base path, TLS verification on every https endpoint, `QOD_QDRANT_CA_FILE`, the `QOD_QDRANT_ALLOWED_ENDPOINTS` allowlist, and a forward proxy through `QOD_QDRANT_PROXY`.
- Budgets on k, request and response size, deadline, concurrency and prefetch depth, each a DuckDB setting.
- Prebuilt binaries for DuckDB 2.0.1 on linux_amd64, linux_arm64, osx_arm64, windows_amd64 and windows_arm64.
