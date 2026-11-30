# Qdrant for DuckDB

**Search your Qdrant collections from DuckDB, with plain SQL.**

[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
![DuckDB 2.0.1](https://img.shields.io/badge/DuckDB-2.0.1-yellow.svg)
![Qdrant 1.20.2](https://img.shields.io/badge/Qdrant-1.20.2-red.svg)
[![Distribution](https://github.com/starlake-ai/duckdb-qdrant/actions/workflows/MainDistributionPipeline.yml/badge.svg?branch=main)](https://github.com/starlake-ai/duckdb-qdrant/actions/workflows/MainDistributionPipeline.yml)
[![Unit tests](https://github.com/starlake-ai/duckdb-qdrant/actions/workflows/UnitTests.yml/badge.svg?branch=main)](https://github.com/starlake-ai/duckdb-qdrant/actions/workflows/UnitTests.yml)
[![Integration](https://github.com/starlake-ai/duckdb-qdrant/actions/workflows/Integration.yml/badge.svg?branch=main)](https://github.com/starlake-ai/duckdb-qdrant/actions/workflows/Integration.yml)

You keep your documents and embeddings in Qdrant, and the rest of your data in Parquet files, CSV or a database. The `qdrant` extension lets one DuckDB query do both: find the most relevant documents, then join, filter and aggregate them like any other table. You don't need a separate search script or any glue code.

```sql
-- the five most relevant documents about refunds, with who owns each one
SELECT d.title, d._qdrant_score, o.team
FROM qdrant_search('kb.main.docs', query := qdrant_bm25('body_en', 'refund policy'), k := 5) AS d
JOIN read_parquet('owners.parquet') AS o USING (doc_id)
ORDER BY d._qdrant_score DESC;
```

**[Website and full documentation](https://starlake-ai.github.io/duckdb-qdrant/)** · [Reference](docs/REFERENCE.md) · [Releases](https://github.com/starlake-ai/duckdb-qdrant/releases) · [Changelog](CHANGELOG.md)

## What you can do

- Search by meaning, by keywords, or both: pass a query vector, a few words, or combine the two and let the extension fuse the rankings.
- Mix search with the rest of your data. Search results are rows, so you can join them with Parquet, CSV, Postgres or anything else DuckDB reads.
- Filter before you rank: `filter_sql := 'status = ''published'''` runs inside Qdrant, so the top 10 are the top 10 published documents.
- Search in your language. Keyword search can use the language your collection was indexed in, French as easily as English, and you can search both at once.
- Read a collection like a table: `SELECT status, count(*) FROM kb.main.docs GROUP BY status` works as you'd expect.
- Stay safe by default. It only reads from Qdrant, verifies TLS on every https endpoint, and keeps API keys in DuckDB secrets rather than in your configs.

## When to use it

- **Your vectors already live in Qdrant.** The extension brings Qdrant's search into SQL, so you can join, filter and aggregate results without exporting anything or writing a script around the Qdrant client.
- **Your vectors live in DuckDB.** Then you don't need a Qdrant at all: an in-process vector index for DuckDB, such as the `vss` extension, is simpler.
- **You need to load or update Qdrant.** The extension only reads. Indexing stays with the pipeline you already use to fill your collections.

## Get started

**1. Get the extension.** Download the file for your platform from the [latest release](https://github.com/starlake-ai/duckdb-qdrant/releases/latest). There are builds for Linux (x86_64, arm64), macOS (Apple silicon) and Windows (x86_64, arm64), all for DuckDB 2.0.1, with their checksums in `SHA256SUMS`. The binaries are not signed by DuckDB yet, so start DuckDB with `-unsigned` (or `SET allow_unsigned_extensions = true` in a client), then load the file:

```sh
duckdb -unsigned
```

```sql
LOAD '/path/to/qdrant-v0.2.0-duckdb-v2.0.1-osx_arm64.duckdb_extension';
```

On another DuckDB version or platform, [build it from source](#build-from-source).

**2. Tell DuckDB your Qdrant key.**

```sql
CREATE SECRET qdrant (TYPE qdrant, API_KEY 'your-qdrant-api-key');
```

**3. Attach a collection.** Describe which payload fields you want as columns, and the vectors you search with:

```sql
ATTACH 'qdrant:docs' AS kb (TYPE qdrant, SECRET qdrant, READ_ONLY, CONFIG '{
  "endpoint": "https://your-qdrant-host:6333",
  "apiKeySecret": "QDRANT_API_KEY",
  "guarantee": "filtered_retrieval",
  "collections": [{
    "schema": "main", "table": "docs", "collection": "my_documents",
    "generation": 1, "schemaVersion": 1,
    "fields": [
      {"name": "doc_id", "path": "doc_id", "type": "VARCHAR", "required": true},
      {"name": "title",  "path": "title",  "type": "VARCHAR", "required": false},
      {"name": "body",   "path": "body",   "type": "VARCHAR", "required": false},
      {"name": "status", "path": "status", "type": "VARCHAR", "required": true}
    ],
    "vectors": [],
    "sparseVectors": [{"name": "body_en", "model": "qdrant/bm25", "dependsOn": ["body"]}]
  }]
}');
```

A few keys in this config are easy to trip on:

- **Two secrets?** `SECRET qdrant` on the `ATTACH` names the DuckDB secret from step 2, and that is where the API key is read from. `apiKeySecret` is a separate, required name in the config, in upper case (`[A-Z][A-Z0-9_]*`). Plain DuckDB doesn't use it to find the key, so any valid name works. A literal key inside `CONFIG` is refused.
- **`guarantee`.** The default, `exact_isolated`, refuses keyword (BM25) searches and hybrid searches with a keyword branch. `filtered_retrieval` allows them. This example searches by keywords, so it sets `filtered_retrieval`.
- **`generation` and `schemaVersion`.** Required integers, 1 or more. Start both at 1.

Every key is described in the [config reference](docs/REFERENCE.md#config-reference).

**4. Search.**

```sql
SELECT title, _qdrant_score
FROM qdrant_search('kb.main.docs', query := qdrant_bm25('body_en', 'refund policy'), k := 10);
```

## Recipes

Search by meaning, with a query vector from your embedding model. This needs a dense vector in the config (`title_dense` below, see the [reference](docs/REFERENCE.md#config-reference)), and `$query_vector` is your embedding, bound as a prepared-statement parameter:

```sql
SELECT title FROM qdrant_search('kb.main.docs', query := qdrant_dense('title_dense', $query_vector::FLOAT[]), k := 5);
```

Search by keywords and by meaning at once, one ranking:

```sql
SELECT title FROM qdrant_search('kb.main.docs',
  query := qdrant_rrf([qdrant_bm25('body_en', 'refund policy'), qdrant_dense('title_dense', $query_vector::FLOAT[])]),
  k := 10);
```

Search French and English documents together:

```sql
-- declare body_fr with "options": {"language": "french"} next to body_en
SELECT title FROM qdrant_search('kb.main.docs',
  query := qdrant_rrf([qdrant_bm25('body_fr', 'politique de remboursement'), qdrant_bm25('body_en', 'refund policy')]),
  k := 10);
```

Count what's in a collection:

```sql
SELECT status, count(*) FROM kb.main.docs GROUP BY status;
```

Every config key, every function and the limits are in the [reference](docs/REFERENCE.md).

## Build from source

You need CMake, Ninja, a recent C++ compiler and OpenSSL 3:

```sh
git clone --recurse-submodules https://github.com/starlake-ai/duckdb-qdrant
cd duckdb-qdrant
GEN=ninja make release
./build/release/duckdb -unsigned
```

```sql
LOAD 'build/release/extension/qdrant/qdrant.duckdb_extension';
```

## Where it stands

The extension is a preview, and its SQL surface may still change before a stable release. It builds and passes its tests on Linux (x86_64 and arm64), macOS (Apple silicon) and Windows (x86_64 and arm64), and an integration suite checks it against Qdrant 1.20.2 on every push. Prebuilt binaries are on the [releases page](https://github.com/starlake-ai/duckdb-qdrant/releases). Still to come: `INSTALL qdrant FROM community`, so you can skip the download and the `-unsigned` flag.

## Who makes it

The extension is built by [Starlake](https://starlake.ai), and it is also the search engine inside [QoD (Quack on Demand)](https://github.com/starlake-ai/qod), where the same queries run under QoD's roles, row policies and audit. It is a community project, not affiliated with or endorsed by Qdrant.

## Contributing

Issues and pull requests are welcome. [CONTRIBUTING.md](CONTRIBUTING.md) explains how to build, run the tests and send a change. To report a vulnerability, please follow [SECURITY.md](SECURITY.md) rather than opening a public issue.

## License

MIT. Copyright (c) 2026 Starlake AI. Includes [cpp-httplib](https://github.com/yhirose/cpp-httplib) (MIT).
