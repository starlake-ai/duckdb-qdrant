// A DuckDB with the qdrant extension loaded on the standalone host, as a DuckDB user loads it: no row or
// column policies, so only filter_sql filters, and the one connection is the data's owner. Pair it with
// fake_transport.hpp to script Qdrant's answers and read the requests sent.
#pragma once

#include "duckdb.hpp"
#include "extension.hpp"
#include "portable.hpp"

#include <cstdlib>
#include <memory>
#include <string>

namespace duckdb_qdrant_test {

//! The rows of `sql` as `a|b,c|d`, or "ERROR: <message>".
inline std::string RunSql(duckdb::Connection &con, const std::string &sql) {
	auto result = con.Query(sql);
	if (result->HasError()) {
		return "ERROR: " + result->GetError();
	}
	std::string out;
	while (auto chunk = result->FetchRaw()) {
		for (duckdb::idx_t row = 0; row < chunk->size(); ++row) {
			std::string line;
			for (duckdb::idx_t col = 0; col < chunk->ColumnCount(); ++col) {
				auto v = chunk->GetValue(col, row);
				line += (col ? "|" : "") + (v.IsNull() ? std::string("NULL") : v.ToString());
			}
			out += (out.empty() ? "" : ",") + line;
		}
	}
	return out;
}

class Engine {
public:
	//! `allowlist` is DUCKDB_QDRANT_ALLOWED_ENDPOINTS as the extension reads it at load; empty leaves it open.
	explicit Engine(const std::string &allowlist = "https://qdrant.internal:6333") {
		if (allowlist.empty()) {
			unsetenv("DUCKDB_QDRANT_ALLOWED_ENDPOINTS");
		} else {
			setenv("DUCKDB_QDRANT_ALLOWED_ENDPOINTS", allowlist.c_str(), 1);
		}
		db = std::make_unique<duckdb::DuckDB>(nullptr);
		db->LoadStaticExtension<duckdb_qdrant::QdrantExtension>();
		con = std::make_unique<duckdb::Connection>(*db);
	}

	//! CREATE SECRET and ATTACH of a source named `alias`, as a user writes them. `options` replaces
	//! ", READ_ONLY" when set.
	std::string Attach(const std::string &alias, const std::string &config, const std::string &options = ", READ_ONLY",
	                   const std::string &path = "qdrant:fs-qdrant-1") {
		std::string doubled;
		for (auto c : config) {
			doubled += c == '\'' ? std::string("''") : std::string(1, c);
		}
		auto secret = RunSql(*con, "CREATE OR REPLACE SECRET qod_qdrant_" + alias + " (TYPE qdrant, API_KEY 'test-key')");
		if (secret.rfind("ERROR", 0) == 0) {
			return secret;
		}
		return RunSql(*con, "ATTACH '" + path + "' AS \"" + alias + "\" (TYPE qdrant, SECRET qod_qdrant_" + alias +
		                        ", CONFIG '" + doubled + "'" + options + ")");
	}

	std::unique_ptr<duckdb::DuckDB> db;
	std::unique_ptr<duckdb::Connection> con;
};

} // namespace duckdb_qdrant_test
