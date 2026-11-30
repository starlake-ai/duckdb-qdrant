#pragma once

#include "catalog/config.hpp"
#include "duckdb.hpp"
#include "duckdb/storage/storage_extension.hpp"

#include <set>
#include <string>

namespace duckdb_qdrant {

//! The deployment allowlist, read once at extension load (DUCKDB_QDRANT_ALLOWED_ENDPOINTS): open, or exactly these endpoints.
struct QdrantStorageInfo : public duckdb::StorageExtensionInfo {
	EndpointAllowlist allowlist;
};

//! Registers storage type `qdrant`: ATTACH 'qdrant:<sourceId>' AS a (TYPE qdrant, SECRET s, CONFIG '<json>',
//! READ_ONLY) with exactly these options, the config re-validated with Plan 2's rules.
void RegisterStorage(duckdb::DBConfig &config, EndpointAllowlist allowlist);

//! [A-Za-z0-9_-]{1,128}, as Plan 2 bounds FederatedSource.id.
bool IsSourceId(const std::string &id);

} // namespace duckdb_qdrant
