#pragma once

#include "protected_scan.hpp"

// The host interface: what the process that loads qdrant provides. host/standalone implements it for plain
// DuckDB. An embedding host (QoD's search node, for example) implements it with its own row policies: it
// hands every scan its policies and seals it.

namespace duckdb_qdrant {

//! True when the host hands every scan its row policies and seals it. False standalone, where a DuckDB user
//! owns their data and only filter_sql filters.
bool HostEnforcesPolicies();

//! True in the standalone host (lower/storage rules that differ there).
bool HostIsStandalone();

//! Standalone only: seals a scan the host has no row policy for. A host that enforces policies refuses the
//! call (it alone seals there), so no scan can seal itself.
void HostSealUnprotected(qod::ProtectedScan &scan);

} // namespace duckdb_qdrant
