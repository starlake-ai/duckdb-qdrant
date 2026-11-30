#pragma once

#include "duckdb.hpp"
#include "duckdb/main/extension.hpp"
#include "duckdb/main/extension/extension_loader.hpp"
#include "duckdb_static_extension.h"

namespace duckdb_qdrant {

//! The private static extension qdrant, linked into qod-node through QOD_EXTRA_EXTENSIONS.
class QdrantExtension : public duckdb::Extension {
public:
	void Load(duckdb::ExtensionLoader &loader) override;
	std::string Name() override {
		return "qdrant";
	}
	std::string Version() const override {
		return "0.2.0";
	}
};

} // namespace duckdb_qdrant

extern "C" int32_t duckdb_extension_qdrant_describe(duckdb_extension_descriptor *descriptor);
