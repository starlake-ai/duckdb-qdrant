#include "extension.hpp"

#include "catalog/config.hpp"
#include "catalog/secret.hpp"
#include "catalog/storage.hpp"
#include "duckdb/main/config.hpp"
#include "errors.hpp"
#include "lower/search.hpp"
#include "settings.hpp"
#include "transport/transport.hpp"

#include <cstdlib>

namespace duckdb_qdrant {
using namespace duckdb;

void QdrantExtension::Load(ExtensionLoader &loader) {
	auto &config = DBConfig::GetConfig(loader.GetDatabaseInstance());
	RegisterSettings(config);
	RegisterSecretType(loader);
	auto allowlist = ParseAllowlist(std::getenv(kAllowlistEnv));
	if (allowlist.second > 0) {
		LogDetail("-", SearchCode::ConfigInvalid,
		          std::string(kAllowlistEnv) + ": " + std::to_string(allowlist.second) + " entries are not valid endpoints, ignored",
		          "");
	}
	if (allowlist.first.open) {
		// Reuses SearchCode::ConfigInvalid because LogDetail has no levels; this is a notice, not an error.
		LogDetail("-", SearchCode::ConfigInvalid, kOpenAllowlistWarning, "");
	}
	auto proxy = ProxyFromEnv();
	if (proxy.kind == ProxySetting::Kind::Invalid) {
		LogDetail("-", SearchCode::ConfigInvalid, proxy.reason + ": every Qdrant request is refused", "");
	}
	RegisterStorage(config, std::move(allowlist.first));
	RegisterSearchFunctions(loader);
}

} // namespace duckdb_qdrant

extern "C" int32_t duckdb_extension_qdrant_describe(duckdb_extension_descriptor *descriptor) {
	return duckdb::StaticExtensionDescriber<duckdb_qdrant::QdrantExtension>::Describe(descriptor);
}
