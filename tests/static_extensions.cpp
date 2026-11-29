// Windows only: the tests link DuckDB's static library there (its DLL exports the public API only), whose
// extensions ship as separate archives that register only when the program asks. This registers, before
// main, the ones DuckDB's release shared library has linked in on Linux and macOS, so every platform's
// tests run against the same functions. Compiled into each test program: in an archive the linker would drop it.
#include "duckdb_static_extension.h"

#include <initializer_list>

extern "C" {
int32_t duckdb_extension_core_functions_describe(duckdb_extension_descriptor *descriptor);
int32_t duckdb_extension_parquet_describe(duckdb_extension_descriptor *descriptor);
int32_t duckdb_extension_json_describe(duckdb_extension_descriptor *descriptor);
int32_t duckdb_extension_icu_describe(duckdb_extension_descriptor *descriptor);
int32_t duckdb_extension_autocomplete_describe(duckdb_extension_descriptor *descriptor);
int32_t duckdb_extension_httplib_describe(duckdb_extension_descriptor *descriptor);
int32_t duckdb_extension_loadable_extensions_describe(duckdb_extension_descriptor *descriptor);
}

namespace {
struct RegisterStaticExtensions {
	RegisterStaticExtensions() {
		// A failed registration makes opening a database fail with the reason, so the result needs no check here.
		for (auto describe : {duckdb_extension_core_functions_describe, duckdb_extension_parquet_describe,
		                      duckdb_extension_json_describe, duckdb_extension_icu_describe,
		                      duckdb_extension_autocomplete_describe, duckdb_extension_httplib_describe,
		                      duckdb_extension_loadable_extensions_describe}) {
			duckdb_register_static_extension(describe);
		}
	}
};
const RegisterStaticExtensions register_static_extensions;
} // namespace
