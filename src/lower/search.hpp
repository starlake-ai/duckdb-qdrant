#pragma once

#include "catalog/config.hpp"
#include "duckdb.hpp"
#include "duckdb/function/table_function.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "lower/query.hpp"

namespace duckdb_qdrant {

//! qdrant_search(relation VARCHAR, query := <QueryType()>, filter_sql := VARCHAR, k := BIGINT): bounded.
duckdb::TableFunction SearchFunction();

//! Registers qdrant_dense, qdrant_bm25, qdrant_rrf and qdrant_search, qdrant_search as a bounded function, and (once per
//! process, before core freezes linked classes) their classes: qdrant_search table allowed, the three query
//! constructors scalar allowed.
void RegisterSearchFunctions(duckdb::ExtensionLoader &loader);

} // namespace duckdb_qdrant
