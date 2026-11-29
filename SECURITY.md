# Security policy

The qdrant DuckDB extension handles Qdrant API keys, opens TLS connections and sends requests built from SQL, so we take security reports seriously and would rather hear about a problem privately first.

## Reporting a vulnerability

Please **do not open a public issue** for a security problem. Instead, use GitHub's private reporting: on this repository, go to **Security**, then **Report a vulnerability**. Only the maintainers can see the report.

Please include:

- the extension version (or commit), the DuckDB version and your platform;
- the Qdrant version, if the problem involves a server;
- what you did, what happened, and what you expected, ideally with a minimal SQL script that reproduces it.

We aim to acknowledge a report within 5 working days and to agree on a fix and a disclosure date with you. We credit reporters in the release notes unless you prefer otherwise.

## What we consider in scope

- An API key that ends up somewhere it shouldn't: logs, error messages, query plans, a persisted config.
- TLS verification that can be skipped or weakened without an explicit setting.
- A request reaching an endpoint that `DUCKDB_QDRANT_ALLOWED_ENDPOINTS` does not list, or going around `DUCKDB_QDRANT_PROXY`.
- A raw `request` that gets keys past the request guard without `REQUEST_FIELDS` allowing them.
- A write to Qdrant. The extension is meant to only read.
- Memory safety problems (crashes, out-of-bounds reads) triggered by SQL or by a Qdrant response.

## Known limitations, not vulnerabilities

These are documented behaviours:

- `CREATE PERSISTENT SECRET` is stored unencrypted on disk by DuckDB. Prefer a temporary secret.
- A plain `http` endpoint sends the API key and the queries unencrypted. Use it only on a network you trust.
- With `DUCKDB_QDRANT_ALLOWED_ENDPOINTS` unset or blank, any valid endpoint is accepted. Set it wherever the people writing SQL should not choose which hosts DuckDB connects to.

## Supported versions

The extension is in preview. Security fixes go into the latest release only.
