// The qdrant catalog and its plain scan on the standalone host: ATTACH validation, columns, virtual columns, the
// scan sealed by the extension at bind and rechecked at execution, no filter sent (WHERE applies locally), the
// projected fields in declared order, pagination, the scan budget, and every response or source error.
#include "arrow/payload.hpp"
#include "catalog/catalog.hpp"
#include "check.hpp"
#include "duckdb/catalog/catalog.hpp"
#include "duckdb/function/table_function.hpp"
#include "fake_transport.hpp"
#include "lower/filter_expr.hpp"
#include "lower/scan_data.hpp"
#include "lower/scroll_scan.hpp"
#include "standalone_engine.hpp"

using namespace duckdb_qdrant_test;

namespace {
const std::string kPoint1 =
    "{\"id\":1,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d1\",\"status\":\"active\",\"owner_id\":7}}";
const std::string kPoint2 =
    "{\"id\":2,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d2\",\"status\":\"draft\",\"owner_id\":3}}";

std::string Page(const std::string &points, const std::string &next = "null") {
	return "{\"result\":{\"points\":[" + points + "],\"next_page_offset\":" + next + "},\"status\":\"ok\",\"time\":0.001}";
}

std::string Body(size_t i) {
	std::lock_guard<std::mutex> lock(Backend().mutex);
	return i < Backend().calls.size() ? Backend().calls[i].body : "no call";
}
} // namespace

int main(int argc, char **argv) {
	std::string fixtures = std::string(argc > 1 ? argv[1] : "tests") + "/fixtures/";
	auto config = ReadFile(fixtures + "sample_canonical.json");
	InstallFakeTransport();
	Engine e;
	auto &user = *e.con;
	Expect("attach", e.Attach("search_docs", config), "");
	Expect("columns in declared order",
	       RunSql(user, "SELECT name || ':' || type FROM pragma_table_info('search_docs.main.contracts')"),
	       "tenant_id:VARCHAR,document_id:VARCHAR,title:VARCHAR,status:VARCHAR,owner_id:BIGINT,body:VARCHAR");
	Contains("not read-only", e.Attach("a1", config, ""), "search_config_invalid: ");
	Contains("read-write", e.Attach("a2", config, ", READ_ONLY false"), "search_config_invalid: ");
	Contains("extra option", e.Attach("a3", config, ", READ_ONLY, HIDDEN"), "search_config_invalid: ");
	Contains("bad source id", e.Attach("a4", config, ", READ_ONLY", "qdrant:bad id!"), "search_config_invalid: ");
	auto foreign = Patch(config, "https://qdrant.internal:6333", "https://other.internal:6333");
	Contains("endpoint outside the allowlist", e.Attach("a5", foreign),
	         "endpoint: is not in the deployment allowlist (DUCKDB_QDRANT_ALLOWED_ENDPOINTS)");
	Contains("config errors", e.Attach("a6", Patch(config, "\"generation\":1", "\"generation\":0")),
	         "collections[0].generation: must be an integer in 1..9223372036854775807");
	Contains("missing secret",
	         RunSql(user, "ATTACH 'qdrant:fs-x' AS \"a7\" (TYPE qdrant, SECRET nope, CONFIG '" + config + "', READ_ONLY)"),
	         "search_config_invalid: ");
	Contains("writes refused", RunSql(user, "INSERT INTO search_docs.main.contracts (tenant_id) VALUES ('x')"), "ERROR");

	// ATTACH takes exactly TYPE, SECRET, CONFIG and READ_ONLY on a qdrant:<source id> path.
	auto attach = [&](const std::string &alias, const std::string &path, const std::string &options) {
		return RunSql(user, "ATTACH '" + path + "' AS \"" + alias + "\" (" + options + ")");
	};
	auto with_config = "CONFIG '" + config + "'";
	Contains("TYPE required", attach("b1", "qdrant:fs-b", "SECRET qod_qdrant_search_docs, " + with_config + ", READ_ONLY"),
	         "search_config_invalid: ");
	Contains("SECRET required", attach("b2", "qdrant:fs-b", "TYPE qdrant, " + with_config + ", READ_ONLY"),
	         "search_config_invalid: ");
	Contains("CONFIG required", attach("b3", "qdrant:fs-b", "TYPE qdrant, SECRET qod_qdrant_search_docs, READ_ONLY"),
	         "search_config_invalid: ");
	Contains("path needs the qdrant: prefix",
	         attach("b4", "fs-b", "TYPE qdrant, SECRET qod_qdrant_search_docs, " + with_config + ", READ_ONLY"),
	         "search_config_invalid: ");
	Contains("another access mode spelling",
	         attach("b5", "qdrant:fs-b", "TYPE qdrant, SECRET qod_qdrant_search_docs, " + with_config + ", READONLY"),
	         "search_config_invalid: ");
	Contains("a non-string CONFIG", attach("b6", "qdrant:fs-b", "TYPE qdrant, SECRET qod_qdrant_search_docs, CONFIG 1, READ_ONLY"),
	         "search_config_invalid: ");
	Contains("UPDATE refused without an INTERNAL error", RunSql(user, "UPDATE search_docs.main.contracts SET status = 'x'"),
	         "search_query_unsupported: ", "INTERNAL");
	Contains("DELETE refused without an INTERNAL error", RunSql(user, "DELETE FROM search_docs.main.contracts"),
	         "search_query_unsupported: ", "INTERNAL");
	Contains("CREATE INDEX refused without an INTERNAL error",
	         RunSql(user, "CREATE INDEX i ON search_docs.main.contracts (status)"), "search_query_unsupported: ", "INTERNAL");
	Expect("read-only refusal names no backend", RunSql(user, "DELETE FROM search_docs.main.contracts"),
	       "ERROR: Invalid Input Error: search_query_unsupported: this catalog is read-only");
	auto plan = RunSql(user, "EXPLAIN SELECT document_id FROM search_docs.main.contracts");
	Contains("scan operator name", plan, "QDRANT_SCAN", "qdrant.internal");
	Contains("scan operator title", plan, "Qdrant Scan", "qdrant.internal");
	Expect("the path shown never holds the endpoint",
	       RunSql(user, "SELECT path, readonly FROM duckdb_databases() WHERE database_name = 'search_docs'"),
	       "qdrant:fs-qdrant-1|true");
	{
		// The allowlist is the snapshot taken at load: a database loaded with an empty one accepts any
		// endpoint (open mode), one loaded with only malformed entries refuses every endpoint, and the
		// first database keeps its own although the environment changed since.
		Engine open("");
		Expect("empty allowlist at load is open", open.Attach("search_docs", foreign), "");
		Engine closed("qdrant:6333");
		Contains("malformed allowlist at load refuses", closed.Attach("search_docs", config),
		         "endpoint: is not in the deployment allowlist (DUCKDB_QDRANT_ALLOWED_ENDPOINTS)");
		Expect("allowlist snapshot survives an env change", e.Attach("a8", config), "");
		Expect("detach", RunSql(user, "DETACH a8"), "");
	}
	Expect("no request at ATTACH or for any refusal", std::to_string(Backend().CallCount()), "0");

	{
		// The scan's global init checks the column ids once, before the seal and any I/O. Standalone, the
		// extension seals the scan at bind; init still rechecks what it sealed against the live table entry.
		user.BeginTransaction();
		auto &context = *user.context;
		auto entry = duckdb::Catalog::GetEntry<duckdb::TableCatalogEntry>(
		    context, duckdb::QualifiedName(duckdb::Identifier("search_docs"), duckdb::Identifier("main"),
		                                   duckdb::Identifier("contracts")),
		    duckdb::OnEntryNotFound::RETURN_NULL);
		auto table = entry ? dynamic_cast<duckdb_qdrant::QdrantTableEntry *>(entry.get()) : nullptr;
		ExpectTrue("the table entry is a qdrant table", table != nullptr);
		if (table) {
			auto bind = duckdb_qdrant::MakeScrollBindData(*table, context);
			auto function = duckdb_qdrant::ScrollFunction();
			duckdb::vector<duckdb::idx_t> no_projection;
			duckdb::TableFunctionInitInput bad(bind.get(), duckdb::vector<duckdb::column_t> {1, duckdb_qdrant::IdColumn(), 6},
			                                   no_projection, nullptr);
			Contains("unknown column id refused at init", ErrorOf([&] { function.init_global(context, bad); }),
			         "search_query_unsupported: ");
			ExpectTrue("the extension seals the scan at bind",
			           dynamic_cast<duckdb_qdrant::QdrantScanData &>(*bind).IsSealed());
			duckdb::TableFunctionInitInput good(bind.get(),
			                                    duckdb::vector<duckdb::column_t> {1, duckdb_qdrant::ScoreColumn()},
			                                    no_projection, nullptr);
			Expect("known column ids initialize (no I/O at init)", ErrorOf([&] { function.init_global(context, good); }),
			       "no error");

			// A bind data that is not ours fails closed with a coded error, never an INTERNAL one.
			duckdb::TableFunctionData foreign_data;
			duckdb::TableFunctionInitInput foreign_input(&foreign_data, duckdb::vector<duckdb::column_t> {1}, no_projection,
			                                             nullptr);
			Contains("foreign bind data refused at init", ErrorOf([&] { function.init_global(context, foreign_input); }),
			         "search_query_unsupported: ");

			// A bind data nothing sealed never runs.
			duckdb_qdrant::QdrantScanData unsealed(*table, false);
			duckdb::TableFunctionInitInput unsealed_input(&unsealed, duckdb::vector<duckdb::column_t> {1}, no_projection,
			                                              nullptr);
			Contains("unsealed scan refused at init", ErrorOf([&] { function.init_global(context, unsealed_input); }),
			         "qdrant: this scan was not sealed");

			// The execution recheck (search_policy_changed): what was sealed must be what was accepted, the seal
			// must still match the filter, and the live table entry must still have the sealed config digest,
			// generation and schema version. `reseal` recomputes the seal after the change.
			auto &spec = table->Spec();
			auto match = duckdb_qdrant::FilterExpr::Match(size_t(spec.FieldIndex("tenant_id")),
			                                           duckdb_qdrant::FieldValue {duckdb_qdrant::FieldType::Varchar, "acme"});
			auto init_with = [&](bool reseal, const std::function<void(duckdb_qdrant::QdrantScanData &)> &tamper) {
				auto made = duckdb_qdrant::MakeScrollBindData(*table, context);
				auto &data = dynamic_cast<duckdb_qdrant::QdrantScanData &>(*made);
				tamper(data);
				if (reseal) {
					data.seal = data.ComputeSeal();
				}
				duckdb::TableFunctionInitInput input(made.get(), duckdb::vector<duckdb::column_t> {1}, no_projection,
				                                     nullptr);
				return ErrorOf([&] { function.init_global(context, input); });
			};
			auto none = [](duckdb_qdrant::QdrantScanData &) {};
			Expect("an untouched seal initializes", init_with(false, none), "no error");
			Expect("a recomputed seal of the same scan initializes", init_with(true, none), "no error");
			Contains("filter changed after the seal",
			         init_with(false, [&](duckdb_qdrant::QdrantScanData &d) { d.remote_filter = match; }),
			         "search_policy_changed: ");
			Contains("the accepted digest is not the sealed one",
			         init_with(true, [](duckdb_qdrant::QdrantScanData &d) { d.accepted_digest = std::string(64, '0'); }),
			         "search_policy_changed: ");
			Contains("not accepted", init_with(false, [](duckdb_qdrant::QdrantScanData &d) { d.accepted = false; }),
			         "search_policy_changed: ");
			Contains("generation mismatch with the live entry",
			         init_with(true, [](duckdb_qdrant::QdrantScanData &d) { ++d.sealed_generation; }), "search_policy_changed: ");
			Contains("schema version mismatch with the live entry",
			         init_with(true, [](duckdb_qdrant::QdrantScanData &d) { ++d.sealed_schema_version; }),
			         "search_policy_changed: ");
			Contains("config digest mismatch with the live entry",
			         init_with(true, [](duckdb_qdrant::QdrantScanData &d) { d.sealed_config_digest = "other"; }),
			         "search_policy_changed: ");
			Contains("guarantee mismatch with the live entry",
			         init_with(true, [](duckdb_qdrant::QdrantScanData &d) { d.sealed_guarantee = "filtered_retrieval"; }),
			         "search_policy_changed: ");
			Contains("the seal covers the guarantee",
			         init_with(false, [](duckdb_qdrant::QdrantScanData &d) { d.sealed_guarantee = "filtered_retrieval"; }),
			         "search_policy_changed: ");
			Contains("the seal covers the corpus",
			         init_with(false, [&](duckdb_qdrant::QdrantScanData &d) { d.corpus_filter = match; }),
			         "search_policy_changed: ");
			Contains("the seal covers the query", init_with(false, [](duckdb_qdrant::QdrantScanData &d) {
				         d.query.mode = duckdb_qdrant::SearchQuery::Mode::Keyword;
			         }),
			         "search_policy_changed: ");
		}
		user.Rollback();
		Expect("no request from init", std::to_string(Backend().CallCount()), "0");
	}

	{
		// Bind and optimize do no remote I/O: a prepared or explained statement sends nothing.
		auto prepared = user.Prepare("SELECT document_id FROM search_docs.main.contracts");
		ExpectTrue("prepare", !prepared->HasError());
		RunSql(user, "EXPLAIN SELECT document_id FROM search_docs.main.contracts");
		Expect("no request before execution", std::to_string(Backend().CallCount()), "0");
	}
	Backend().Reset();
	Backend().replies = {Reply(200, Page(kPoint1 + "," + kPoint2))};
	Expect("scan rows and virtual columns",
	       RunSql(user, "SELECT document_id, _qdrant_id, _qdrant_score FROM search_docs.main.contracts ORDER BY document_id"),
	       "d1|1|NULL,d2|2|NULL");
	Expect("no filter, projected fields only", Body(0),
	       "{\"limit\":256,\"with_payload\":{\"include\":[\"document_id\"]},\"with_vector\":false}");
	Expect("api key from the secret", Backend().api_keys.at(0), "test-key");

	// The plain scan sends no filter: DuckDB applies WHERE above it, on every point fetched.
	Backend().Reset();
	Backend().replies = {Reply(200, Page(kPoint1 + "," + kPoint2))};
	Expect("WHERE applied locally", RunSql(user, "SELECT document_id FROM search_docs.main.contracts WHERE status = 'active'"),
	       "d1");
	Expect("WHERE sends no filter, its field decoded", Body(0),
	       "{\"limit\":256,\"with_payload\":{\"include\":[\"document_id\",\"status\"]},\"with_vector\":false}");
	Backend().Reset();
	Backend().replies = {Reply(200, Page(kPoint1 + "," + kPoint2))};
	Expect("an OR across fields applied locally",
	       RunSql(user, "SELECT document_id FROM search_docs.main.contracts WHERE status = 'active' OR owner_id < 5 ORDER BY 1"),
	       "d1,d2");
	Contains("an OR sends no filter", Body(0), "\"limit\":256,", "\"filter\"");

	// Column mapping: a projection in another order than the table's asks for its fields in declared order and
	// decodes each from its own payload key.
	const std::string kTitled =
	    "{\"id\":5,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d5\",\"title\":\"T5\",\"status\":\"active\","
	    "\"owner_id\":9}}";
	Backend().Reset();
	Backend().replies = {Reply(200, Page(kTitled))};
	Expect("projection out of table order", RunSql(user, "SELECT owner_id, status FROM search_docs.main.contracts"),
	       "9|active");
	Expect("projected fields in declared order", Body(0),
	       "{\"limit\":256,\"with_payload\":{\"include\":[\"status\",\"owner_id\"]},\"with_vector\":false}");
	Backend().Reset();
	Backend().replies = {Reply(200, Page(kTitled))};
	Expect("two same-type fields",
	       RunSql(user, "SELECT _qdrant_id, status, title, document_id FROM search_docs.main.contracts"), "5|active|T5|d5");
	Contains("decoded fields are the requested ones", Body(0), "\"include\":[\"document_id\",\"title\",\"status\"]");

	Backend().Reset();
	Backend().handler = [](const FakeCall &call) {
		if (call.body.find("\"offset\"") == std::string::npos) {
			return Reply(200, Page(kPoint1, "2"));
		}
		return Reply(200, Page(kPoint2));
	};
	Expect("pages", RunSql(user, "SELECT document_id FROM search_docs.main.contracts ORDER BY 1"), "d1,d2");
	Expect("two pages fetched", std::to_string(Backend().CallCount()), "2");
	Contains("second page from the offset", Body(1), "\"offset\":2");
	Backend().Reset();
	Backend().replies = {Reply(200, Page(kPoint1 + "," + kPoint2))};
	Expect("count", RunSql(user, "SELECT count(*) FROM search_docs.main.contracts"), "2");

	Expect("budget", RunSql(user, "SET GLOBAL search_scan_budget_points = 1"), "");
	Backend().Reset();
	Backend().replies = {Reply(200, Page(kPoint1 + "," + kPoint2))};
	Contains("budget exhausted errors, never truncates", RunSql(user, "SELECT document_id FROM search_docs.main.contracts"),
	         "search_budget_exceeded: ");
	Contains("page limit is budget + 1", Body(0), "\"limit\":2");
	Expect("budget 2", RunSql(user, "SET GLOBAL search_scan_budget_points = 2"), "");
	Backend().Reset();
	Backend().handler = [](const FakeCall &call) {
		if (call.body.find("\"offset\"") == std::string::npos) {
			return Reply(200, Page(kPoint1 + "," + kPoint2, "3"));
		}
		return Reply(200, Page("{\"id\":3,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d3\"}}"));
	};
	Contains("budget spent exactly, then one more point", RunSql(user, "SELECT document_id FROM search_docs.main.contracts"),
	         "search_budget_exceeded: ");
	Contains("the next page asks for one point only", Body(1), "\"limit\":1,");
	Expect("reset budget", RunSql(user, "RESET search_scan_budget_points"), "");

	Backend().Reset();
	Backend().replies = {Reply(200, Page("{\"id\":4,\"payload\":{\"tenant_id\":\"acme\"}}"))};
	Contains("missing required field", RunSql(user, "SELECT status FROM search_docs.main.contracts"),
	         "search_schema_mismatch: ");
	Backend().Reset();
	Backend().replies = {Reply(500, "{\"status\":{\"error\":\"contracts_v3 exploded\"}}")};
	Contains("source failure", RunSql(user, "SELECT document_id FROM search_docs.main.contracts"),
	         "search_source_unavailable: ", "contracts_v3");
	Backend().Reset();
	Backend().replies = {Reply(200, "{\"result\":{\"points\":[]},\"status\":\"ok\",\"surprise\":1}")};
	Contains("unknown response key", RunSql(user, "SELECT document_id FROM search_docs.main.contracts"),
	         "search_schema_mismatch: ");
	Backend().Reset();
	{
		// Over the parse budget (kResponseJsonLimits.max_nodes): search_budget_exceeded, the parser's detail
		// only in the privileged log.
		std::string many = "{\"result\":{\"points\":[0";
		for (int i = 0; i < 1048576; ++i) {
			many += ",0";
		}
		many += "],\"next_page_offset\":null},\"status\":\"ok\"}";
		Backend().replies = {Reply(200, many)};
	}
	auto over = RunSql(user, "SELECT document_id FROM search_docs.main.contracts");
	Contains("response over the parse budget", over, "search_budget_exceeded: ", "search_schema_mismatch");
	Contains("parse detail kept out of the user's text", over, "search_budget_exceeded: ", "offset");
	Backend().Reset();
	Backend().replies = {Reply(200, "{\"result\":{\"points\":[{\"id\":-1}],\"next_page_offset\":null},\"status\":\"ok\"}")};
	auto shape = RunSql(user, "SELECT document_id FROM search_docs.main.contracts");
	Contains("bad point id", shape, "search_schema_mismatch: ", "points[0]");
	Contains("no backend text in the user's text", shape, "Invalid Input Error: search_schema_mismatch: the search source",
	         "{");
	return Finish();
}
